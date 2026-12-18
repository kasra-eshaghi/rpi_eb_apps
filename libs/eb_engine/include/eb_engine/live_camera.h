#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "eb_engine/bounded_queue.h"
#include "eb_engine/camera_info.h"
#include "eb_engine/camera_settings.h"
#include "eb_engine/event_slicer.h"
#include "eb_engine/rate_meter.h"
#include "eb_engine/recent_events.h"

namespace Metavision {
class Camera;
}

namespace eb {

/// A camera found by OpenEB.
struct SourceEntry {
    std::string type;   ///< "embedded", "usb" or "remote"
    std::string serial; ///< what to pass to LiveCamera::open()
};

/// A live camera, delivering events to the UI in two ways (either or both can be on):
///  - packets: events are sliced (EventSlicer) and pushed into a small drop-oldest queue; the
///    UI calls take_latest() once per displayed frame;
///  - history: the most recent events are kept (RecentEvents); the UI calls recent_window()
///    for "the last N µs" at its own frame rate.
/// Both run on OpenEB's decoding thread and never wait for the UI.
///
/// All methods are for the UI thread, except where noted.
class LiveCamera {
public:
    /// Lists cameras that can be opened (Metavision::Camera::list_online_sources).
    static std::vector<SourceEntry> list_sources();

    LiveCamera();
    ~LiveCamera();
    LiveCamera(const LiveCamera &)            = delete;
    LiveCamera &operator=(const LiveCamera &) = delete;

    /// Opens the camera with this serial and starts streaming. Closes any open camera first.
    /// Waits first if the stream stopped less than 1 s ago, in this or another process.
    /// Throws std::runtime_error with OpenEB's message if it fails.
    void open(const std::string &serial);
    void close();
    bool is_open() const;

    /// Packet size; takes effect at the next event buffer.
    void set_slice_settings(const SliceSettings &settings);
    SliceSettings slice_settings() const;

    struct Taken {
        std::shared_ptr<const EventSlice> slice; ///< newest slice, null if none arrived
        std::uint64_t skipped = 0;               ///< slices that arrived since the last call but were not returned
    };
    /// Takes the newest slice and discards older ones.
    Taken take_latest();

    /// Turns packet slicing on or off (default on). Turning it back on starts a fresh slice.
    void set_slicing_enabled(bool enabled);
    bool slicing_enabled() const {
        return slicing_enabled_;
    }

    /// How much recent history to keep, µs; 0 (default) turns the history off.
    void set_history_us(Metavision::timestamp keep_us);
    /// The last `duration_us` of events, ending at the newest event received.
    EventWindow recent_window(Metavision::timestamp duration_us) const;

    struct Stats {
        double event_rate         = 0.0; ///< events/s over the last second (wall clock)
        std::uint64_t events_total = 0;
        std::uint64_t slices_total = 0;
    };
    Stats stats() const;

    /// Valid while open.
    const CameraInfo &info() const {
        return info_;
    }

    /// Errors reported by OpenEB's threads since the last call (e.g. the camera was unplugged).
    std::vector<std::string> take_errors();

    /// The OpenEB camera. Null when closed.
    Metavision::Camera *camera() {
        return camera_.get();
    }

    /// Camera settings (biases, ROI, ...). Null when closed.
    CameraSettings *settings() {
        return settings_.get();
    }

    /// Event stream on/off (Camera::stop / start). Settings are kept: the driver re-applies them
    /// when the stream starts again. Starting waits until the stream has been off for at least
    /// 1 s (the sensor is power-cycled; restarting faster has crashed the Pi's CSI driver).
    Error set_streaming(bool on);
    bool is_streaming() const {
        return streaming_;
    }
    /// Seconds until set_streaming(true) can start without waiting (0 if now).
    double seconds_until_start_allowed() const;

    /// Starts recording the event stream to a new RAW file, with the camera settings next to it
    /// (same name, .bias and .json). Refuses if any of these files exists, the stream is stopped
    /// or the disk is nearly full. Creates the folder if needed.
    Error start_recording(const std::filesystem::path &raw_path);
    /// Finishes the file and checks that all of it was written. Also called when the stream is
    /// stopped or the camera closed (timestamps restart with the stream); see take_errors().
    Error stop_recording();
    bool is_recording() const {
        return !recording_path_.empty();
    }
    struct RecordingStatus {
        std::filesystem::path path;
        double seconds          = 0.0; ///< since the start, wall clock
        std::uint64_t bytes     = 0;   ///< received from the camera
        std::uint64_t unwritten = 0;   ///< of these, not in the file yet (0 for less than a few MB)
        std::uintmax_t free     = 0;   ///< free disk space
    };
    RecordingStatus recording_status() const;
    /// Call regularly while recording (a few times per second): stops the recording and returns
    /// why if the disk is nearly full or can't keep up.
    Error check_recording();

    /// Recording stops, or doesn't start, with less free space than this.
    static constexpr std::uintmax_t kMinFreeBytes = 500'000'000;
    /// Recording stops when this much data waits in memory to be written.
    static constexpr std::uint64_t kMaxUnwrittenBytes = 1'000'000'000;

    /// Changes the sensor's test pattern; the driver only allows it while stopped, so this
    /// stops the stream, sets it, and restarts it if it was running.
    Error set_test_pattern(std::int64_t index);

    /// Counts events per pixel over the next `duration_us` of camera time (hot-pixel finder).
    void start_pixel_count(Metavision::timestamp duration_us);
    bool pixel_count_running() const;
    /// Counts (row-major, width * height) once the count is finished; nothing before.
    std::optional<std::vector<std::uint32_t>> take_pixel_count();

private:
    static double now_s();
    /// Records that the stream stopped now (also for other processes, see live_camera.cpp).
    void mark_stopped();
    /// Latest stream stop known, by this or another process.
    std::chrono::steady_clock::time_point last_stop() const;
    /// Sleeps until the sensor has been off for kMinOffTime.
    void wait_min_off_time() const;
    void count_pixels(const Metavision::EventCD *begin, const Metavision::EventCD *end);

    std::unique_ptr<Metavision::Camera> camera_;
    std::unique_ptr<CameraSettings> settings_;
    CameraInfo info_;
    bool streaming_ = false;
    /// Minimum time the stream stays off before it is started again (sensor power cycle).
    static constexpr std::chrono::milliseconds kMinOffTime{1000};
    std::chrono::steady_clock::time_point stopped_at_{}; ///< last time this object stopped the stream

    std::filesystem::path recording_path_; ///< empty when not recording
    std::chrono::steady_clock::time_point recording_start_{};
    std::atomic<bool> count_raw_bytes_{false};
    std::atomic<std::uint64_t> raw_bytes_{0}; ///< RAW data received since recording started

    // Used on the camera thread.
    std::unique_ptr<EventSlicer> slicer_;
    BoundedQueue<std::shared_ptr<const EventSlice>> queue_{4};
    RecentEvents recent_;
    std::atomic<bool> slicing_enabled_{true};
    std::atomic<bool> slicer_needs_reset_{false};
    std::atomic<std::uint64_t> events_total_{0};
    std::atomic<std::uint64_t> slices_total_{0};
    mutable std::mutex rate_mutex_;
    mutable RateMeter event_rate_; ///< guarded by rate_mutex_

    SliceSettings slice_settings_;
    std::uint64_t dropped_seen_ = 0; ///< queue_.dropped() at the last take_latest()

    // Pixel counting (camera thread writes, UI thread reads), guarded by count_mutex_.
    mutable std::mutex count_mutex_;
    bool counting_                       = false;
    bool count_done_                     = false;
    Metavision::timestamp count_duration_ = 0;
    Metavision::timestamp count_start_    = -1;
    std::vector<std::uint32_t> counts_;
    std::atomic<bool> count_active_{false}; ///< fast check in the callback

    std::mutex errors_mutex_;
    std::vector<std::string> errors_;
};

} // namespace eb
