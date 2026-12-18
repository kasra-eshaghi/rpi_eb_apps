#include "eb_engine/live_camera.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <thread>
#include <utility>

#include <metavision/sdk/stream/camera.h>
#include <metavision/sdk/stream/camera_exception.h>

#include "eb_engine/recordings.h"
#include "eb_engine/sensor_subdev.h"

namespace eb {

namespace {

// The sensor must stay powered off >= kMinOffTime between streams (see set_streaming). Another
// process (the previous test, an earlier run of the app) may have stopped it moments ago, so the
// stop time is also kept in a small file. std::chrono::steady_clock is CLOCK_MONOTONIC on Linux,
// the same for every process, so its value can be compared across processes.
std::filesystem::path stop_time_file() {
    const char *dir = std::getenv("XDG_RUNTIME_DIR");
    return std::filesystem::path(dir && *dir ? dir : "/tmp") / "eb_engine_last_stream_stop";
}

void save_stop_time(std::chrono::steady_clock::time_point t) {
    std::ofstream out(stop_time_file(), std::ios::trunc);
    out << std::chrono::duration_cast<std::chrono::nanoseconds>(t.time_since_epoch()).count() << '\n';
}

std::chrono::steady_clock::time_point load_stop_time() {
    std::ifstream in(stop_time_file());
    long long ns = 0;
    if (!(in >> ns) || ns <= 0) {
        return {};
    }
    const std::chrono::steady_clock::time_point t{std::chrono::nanoseconds(ns)};
    // A value from before a reboot can lie in the future; ignore it.
    return t <= std::chrono::steady_clock::now() ? t : std::chrono::steady_clock::time_point{};
}

} // namespace


std::vector<SourceEntry> LiveCamera::list_sources() {
    std::vector<SourceEntry> out;
    for (const auto &[type, serials] : Metavision::Camera::list_online_sources()) {
        const char *type_name = type == Metavision::OnlineSourceType::EMBEDDED ? "embedded"
                                : type == Metavision::OnlineSourceType::USB    ? "usb"
                                                                               : "remote";
        for (const auto &serial : serials) {
            out.push_back({type_name, serial});
        }
    }
    return out;
}

LiveCamera::LiveCamera() = default;

LiveCamera::~LiveCamera() {
    close();
}

double LiveCamera::now_s() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

void LiveCamera::mark_stopped() {
    stopped_at_ = std::chrono::steady_clock::now();
    save_stop_time(stopped_at_);
}

std::chrono::steady_clock::time_point LiveCamera::last_stop() const {
    return std::max(stopped_at_, load_stop_time());
}

void LiveCamera::wait_min_off_time() const {
    const auto since_stop = std::chrono::steady_clock::now() - last_stop();
    if (since_stop < kMinOffTime) {
        std::this_thread::sleep_for(kMinOffTime - since_stop);
    }
}

void LiveCamera::open(const std::string &serial) {
    close();
    wait_min_off_time(); // also after another process stopped the camera (see set_streaming)
    std::unique_ptr<Metavision::Camera> cam;
    try {
        cam = std::make_unique<Metavision::Camera>(Metavision::Camera::from_serial(serial));
    } catch (const Metavision::CameraException &e) {
        throw std::runtime_error("Cannot open camera '" + serial + "': " + e.what());
    }

    slicer_ = std::make_unique<EventSlicer>(
        [this](std::shared_ptr<EventSlice> slice) {
            ++slices_total_;
            queue_.push(std::move(slice));
        },
        slice_settings_);
    queue_.clear();
    recent_.clear();
    slicer_needs_reset_ = false;
    dropped_seen_ = queue_.dropped();
    events_total_ = 0;
    slices_total_ = 0;
    {
        std::lock_guard<std::mutex> lock(rate_mutex_);
        event_rate_.reset();
    }

    // Runs on OpenEB's decoding thread.
    cam->cd().add_callback([this](const Metavision::EventCD *begin, const Metavision::EventCD *end) {
        const auto n = static_cast<std::uint64_t>(end - begin);
        events_total_ += n;
        {
            std::lock_guard<std::mutex> lock(rate_mutex_);
            event_rate_.add(n, now_s());
        }
        if (slicing_enabled_) {
            if (slicer_needs_reset_.exchange(false)) {
                slicer_->reset();
            }
            slicer_->process(begin, end);
        }
        recent_.push(begin, end); // no-op unless the history is on
        if (count_active_) {
            count_pixels(begin, end);
        }
    });
    cam->raw_data().add_callback([this](const std::uint8_t *, std::size_t n) {
        if (count_raw_bytes_) {
            raw_bytes_ += n;
        }
    });
    cam->add_runtime_error_callback([this](const Metavision::CameraException &e) {
        std::lock_guard<std::mutex> lock(errors_mutex_);
        errors_.emplace_back(e.what());
    });

    info_ = read_camera_info(*cam);

    // Settings: OpenEB facilities plus the sensor subdevice for what the plugin does not wrap.
    std::unique_ptr<SensorControls> controls;
    if (!info_.sensor_subdev.empty()) {
        try {
            controls = std::make_unique<SensorControls>(info_.sensor_subdev);
        } catch (const std::exception &e) {
            std::lock_guard<std::mutex> lock(errors_mutex_);
            errors_.push_back(std::string("Sensor controls unavailable: ") + e.what());
        }
    }

    bool started = false;
    try {
        started = cam->start();
    } catch (const std::exception &e) {
        throw std::runtime_error("Cannot start camera '" + serial + "': " + e.what());
    }
    if (!started) {
        throw std::runtime_error("Camera '" + serial + "' did not start streaming");
    }
    camera_    = std::move(cam);
    streaming_ = true;
    settings_  = std::make_unique<CameraSettings>(*camera_, std::move(controls));
}

void LiveCamera::close() {
    if (auto err = stop_recording()) {
        std::lock_guard<std::mutex> lock(errors_mutex_);
        errors_.push_back(*err);
    }
    if (camera_) {
        try {
            camera_->stop(); // joins OpenEB's threads: no more callbacks after this
        } catch (const std::exception &) {
        }
        mark_stopped();
        settings_.reset();
        camera_.reset();
    }
    streaming_ = false;
    {
        std::lock_guard<std::mutex> lock(count_mutex_);
        counting_ = count_done_ = false;
        count_active_           = false;
    }
    slicer_.reset();
    queue_.clear();
    recent_.clear();
    info_ = CameraInfo();
}

bool LiveCamera::is_open() const {
    return camera_ != nullptr;
}

void LiveCamera::set_slice_settings(const SliceSettings &settings) {
    slice_settings_ = settings.clamped();
    if (slicer_) {
        slicer_->set_settings(slice_settings_);
    }
}

SliceSettings LiveCamera::slice_settings() const {
    return slice_settings_;
}

Error LiveCamera::set_streaming(bool on) {
    if (!camera_) {
        return std::string("No camera open");
    }
    if (on == streaming_) {
        return std::nullopt;
    }
    if (on) {
        // Stopping powers the sensor off and starting powers it on. Restarting too soon can make
        // the sensor fail to boot, and the Pi's CSI driver (rp1_cfe) has crashed handling that
        // (kernel oops, 2026-12-18). So the stream stays off at least kMinOffTime.
        wait_min_off_time();
    } else if (auto err = stop_recording()) { // timestamps restart from 0 with the next start
        std::lock_guard<std::mutex> lock(errors_mutex_);
        errors_.push_back(*err);
    }
    try {
        const bool ok = on ? camera_->start() : camera_->stop();
        if (!ok) {
            return std::string(on ? "The camera did not start" : "The camera did not stop");
        }
    } catch (const std::exception &e) {
        // Includes std::system_error thrown by the v4l2 plugin (e.g. "VIDIOC_QBUF failed").
        if (!on) {
            mark_stopped();
        }
        return std::string(on ? "Starting" : "Stopping") + " the camera failed: " + e.what();
    }
    if (!on) {
        mark_stopped();
    }
    streaming_ = on;
    if (on) {
        slicer_needs_reset_ = true; // the sensor's timestamps restart from 0
        recent_.clear();
        if (settings_) {
            return settings_->reapply_after_restart(); // ERC rate and region are lost in the restart
        }
    }
    return std::nullopt;
}

Error LiveCamera::start_recording(const std::filesystem::path &raw_path) {
    namespace fs = std::filesystem;
    if (!camera_ || !settings_ || !streaming_) {
        return std::string("The camera is not streaming");
    }
    if (is_recording()) {
        return "Already recording to " + recording_path_.string();
    }
    if (raw_path.extension() != ".raw") {
        return std::string("The file name must end in .raw");
    }
    const auto paths = RecordingPaths::from_raw(raw_path);
    if (const auto existing = paths.existing(); !existing.empty()) {
        return existing.string() + " exists already"; // OpenEB would overwrite it
    }
    std::error_code ec;
    if (raw_path.has_parent_path()) {
        fs::create_directories(raw_path.parent_path(), ec);
        if (ec) {
            return "Cannot create " + raw_path.parent_path().string() + ": " + ec.message();
        }
    }
    if (free_space(raw_path.parent_path()) < kMinFreeBytes) {
        return std::string("Less than 500 MB free on the disk");
    }
    raw_bytes_       = 0;
    count_raw_bytes_ = true;
    try {
        if (!camera_->start_recording(raw_path)) { // also writes the .bias file
            count_raw_bytes_ = false;
            return "Cannot record to " + raw_path.string();
        }
    } catch (const std::exception &e) {
        count_raw_bytes_ = false;
        return "Cannot record to " + raw_path.string() + ": " + e.what();
    }
    recording_path_  = raw_path;
    recording_start_ = std::chrono::steady_clock::now();
    if (auto err = settings_->save_state(paths.state)) {
        std::lock_guard<std::mutex> lock(errors_mutex_); // the recording itself goes on
        errors_.push_back("Saving the camera settings of the recording: " + *err);
    }
    return std::nullopt;
}

Error LiveCamera::stop_recording() {
    if (!is_recording()) {
        return std::nullopt;
    }
    const auto path = std::exchange(recording_path_, {});
    Error error;
    const std::uint64_t bytes = raw_bytes_;
    try {
        camera_->stop_recording(path);
    } catch (const std::exception &e) {
        error = std::string("Stopping the recording failed: ") + e.what();
    }
    count_raw_bytes_ = false;
    // OpenEB doesn't report write errors (e.g. disk full), so compare the sizes. The counter and
    // the recording start and stop a few buffers apart, hence the margin. If OpenEB's thread was
    // using the file just now, that thread closes it a moment later, hence the wait.
    constexpr std::uint64_t kMargin = 2'000'000;
    std::error_code ec;
    std::uintmax_t written = 0;
    const auto give_up     = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (true) {
        written = std::filesystem::file_size(path, ec);
        if (ec || written + kMargin >= bytes || std::chrono::steady_clock::now() > give_up) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    if (!error && (ec || written + kMargin < bytes)) {
        error = "The recording " + path.string() + " is incomplete: " + std::to_string((ec ? 0 : written) / 1'000'000) +
                " of " + std::to_string(bytes / 1'000'000) + " MB written (disk full?)";
    }
    return error;
}

LiveCamera::RecordingStatus LiveCamera::recording_status() const {
    RecordingStatus s;
    if (!is_recording()) {
        return s;
    }
    s.path    = recording_path_;
    s.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - recording_start_).count();
    s.bytes   = raw_bytes_;
    s.free    = free_space(recording_path_.parent_path());
    std::error_code ec;
    const auto written = std::filesystem::file_size(recording_path_, ec);
    // OpenEB writes in blocks of 1 MB or more, so a few MB are always waiting.
    constexpr std::uint64_t kNormal = 8'000'000;
    const std::uint64_t waiting     = ec ? s.bytes : s.bytes - std::min<std::uint64_t>(s.bytes, written);
    s.unwritten                     = waiting > kNormal ? waiting : 0;
    return s;
}

Error LiveCamera::check_recording() {
    if (!is_recording()) {
        return std::nullopt;
    }
    const RecordingStatus s = recording_status();
    std::string why;
    if (s.free < kMinFreeBytes) {
        why = "Recording stopped: less than 500 MB free on the disk";
    } else if (s.unwritten > kMaxUnwrittenBytes) {
        why = "Recording stopped: the disk can't keep up with the event rate, or writing fails";
    } else {
        return std::nullopt;
    }
    if (auto err = stop_recording()) {
        why += ". " + *err;
    }
    return why;
}

double LiveCamera::seconds_until_start_allowed() const {
    const auto left = kMinOffTime - (std::chrono::steady_clock::now() - last_stop());
    return std::max(0.0, std::chrono::duration<double>(left).count());
}

Error LiveCamera::set_test_pattern(std::int64_t index) {
    if (!camera_ || !settings_) {
        return std::string("No camera open");
    }
    const bool was_streaming = streaming_;
    if (auto err = set_streaming(false)) {
        return err;
    }
    Error result = settings_->set_test_pattern_while_stopped(index);
    if (was_streaming) {
        if (auto err = set_streaming(true)) {
            return result ? *result + "; " + *err : err;
        }
    }
    return result;
}

void LiveCamera::start_pixel_count(Metavision::timestamp duration_us) {
    std::lock_guard<std::mutex> lock(count_mutex_);
    counts_.assign(static_cast<std::size_t>(std::max(0, info_.width)) * std::max(0, info_.height), 0);
    count_duration_ = duration_us;
    count_start_    = -1;
    counting_       = true;
    count_done_     = false;
    count_active_   = true;
}

bool LiveCamera::pixel_count_running() const {
    std::lock_guard<std::mutex> lock(count_mutex_);
    return counting_;
}

std::optional<std::vector<std::uint32_t>> LiveCamera::take_pixel_count() {
    std::lock_guard<std::mutex> lock(count_mutex_);
    if (!count_done_) {
        return std::nullopt;
    }
    count_done_ = false;
    return std::move(counts_);
}

void LiveCamera::count_pixels(const Metavision::EventCD *begin, const Metavision::EventCD *end) {
    std::lock_guard<std::mutex> lock(count_mutex_);
    if (!counting_) {
        return;
    }
    if (count_start_ < 0) {
        count_start_ = begin->t;
    }
    const Metavision::timestamp t_stop = count_start_ + count_duration_;
    const int w = info_.width, h = info_.height;
    for (auto *ev = begin; ev != end; ++ev) {
        if (ev->t >= t_stop) {
            counting_     = false;
            count_done_   = true;
            count_active_ = false;
            return;
        }
        if (ev->x < w && ev->y < h) {
            ++counts_[static_cast<std::size_t>(ev->y) * w + ev->x];
        }
    }
}

void LiveCamera::set_slicing_enabled(bool enabled) {
    if (enabled && !slicing_enabled_) {
        slicer_needs_reset_ = true; // drop the stale partial slice from before
    }
    slicing_enabled_ = enabled;
    if (!enabled) {
        queue_.clear();
    }
}

void LiveCamera::set_history_us(Metavision::timestamp keep_us) {
    recent_.set_keep_us(keep_us);
}

EventWindow LiveCamera::recent_window(Metavision::timestamp duration_us) const {
    return recent_.window(duration_us);
}

LiveCamera::Taken LiveCamera::take_latest() {
    Taken out;
    std::uint64_t popped = 0;
    while (auto s = queue_.try_pop()) {
        out.slice = std::move(*s);
        ++popped;
    }
    const std::uint64_t dropped = queue_.dropped();
    out.skipped                 = (popped > 0 ? popped - 1 : 0) + (dropped - dropped_seen_);
    dropped_seen_               = dropped;
    return out;
}

LiveCamera::Stats LiveCamera::stats() const {
    Stats s;
    s.events_total = events_total_;
    s.slices_total = slices_total_;
    std::lock_guard<std::mutex> lock(rate_mutex_);
    s.event_rate = event_rate_.rate(now_s());
    return s;
}

std::vector<std::string> LiveCamera::take_errors() {
    std::lock_guard<std::mutex> lock(errors_mutex_);
    std::vector<std::string> out;
    out.swap(errors_);
    return out;
}

} // namespace eb
