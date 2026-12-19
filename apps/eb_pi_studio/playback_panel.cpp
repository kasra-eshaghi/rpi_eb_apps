// Recording the camera, the recordings browser, and playback of a recording.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <exception>
#include <fstream>
#include <system_error>
#include <utility>

#include "studio_ui.h"
#include "ui_common.h"

namespace eb_pi_studio {
namespace {

namespace fs = std::filesystem;

constexpr int kMinPlaybackFps = 1, kMaxPlaybackFps = 120;
constexpr float kMinSpeed = 0.001f, kMaxSpeed = 10.0f;
/// Playing must go on this long before the measured speed is shown.
constexpr double kMeasureAfterS = 1.0;

/// Remembers the recordings folder between runs.
fs::path recordings_dir_file() {
    return app_dir() / "recordings_folder.txt";
}

} // namespace

// ---------------------------------------------------------------------------------------------
// Recording
// ---------------------------------------------------------------------------------------------

void StudioUi::start_recording() {
    std::string name = record_name_;
    if (name.empty()) {
        name = eb::recording_name(std::time(nullptr));
    }
    if (fs::path(name).extension() == ".raw") {
        name.resize(name.size() - 4);
    }
    const std::string bad_name = eb::check_recording_name(name);
    if (!bad_name.empty()) {
        report(bad_name, "Recording");
        return;
    }
    tool_          = ImageTool::None; // region changes are locked while recording
    dragging_      = false;
    overlay_dirty_ = true;
    const fs::path path = recordings_dir_ / (name + ".raw");
    if (report(camera_.start_recording(path), "Recording")) {
        return;
    }
    settings_error_.clear();
    next_recording_check_ = 0.0;
    log("Recording to " + path.string());
}

void StudioUi::stop_recording() {
    if (!camera_.is_recording()) {
        return;
    }
    const auto st = camera_.recording_status();
    if (!report(camera_.stop_recording(), "Recording")) {
        log("Recording finished: " + st.path.string() + ", " +
            format_time_us(static_cast<long long>(st.seconds * 1e6)) + ", " + format_bytes(st.bytes));
        selected_file_ = st.path;
    }
    record_name_[0] = '\0';
    refresh_files();
}

void StudioUi::update_recording() {
    const double now = ImGui::GetTime();
    if (now < next_recording_check_) {
        return;
    }
    next_recording_check_ = now + (camera_.is_recording() ? 0.2 : 2.0);
    if (auto why = camera_.check_recording()) {
        report(*why, "Recording");
        refresh_files();
    }
    recording_  = camera_.recording_status();
    free_bytes_ = camera_.is_recording() ? recording_.free : eb::free_space(recordings_dir_);
}

void StudioUi::draw_record_section() {
    if (!camera_.is_recording()) {
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##record_name", "name (empty: date and time)", record_name_, sizeof(record_name_));
        ImGui::BeginDisabled(!camera_.is_streaming() || exporting());
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.65f, 0.12f, 0.12f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.80f, 0.15f, 0.15f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1, 1, 1, 1));
        if (ImGui::Button("Record###record", ImVec2(-1, 0))) {
            start_recording();
        }
        ImGui::PopStyleColor(3);
        ImGui::EndDisabled();
        if (exporting()) { // both write to the disk; a recording must not fall behind
            ImGui::TextColored(kWarnColour, "Wait for the export to finish.");
        }
        ImGui::TextDisabled("RAW, in %s\n%s free", recordings_dir_.c_str(), format_bytes(free_bytes_).c_str());
        item_tooltip("The biases (.bias) and all camera settings (.json) are saved next to the recording.");
        return;
    }
    if (ImGui::Button("Stop recording###record", ImVec2(-1, 0))) {
        stop_recording();
        return;
    }
    ImGui::TextColored(kErrorColour, "REC");
    ImGui::SameLine();
    ImGui::Text("%s   %s", format_time_us(static_cast<long long>(recording_.seconds * 1e6)).c_str(),
                format_bytes(recording_.bytes).c_str());
    ImGui::TextWrapped("%s", recording_.path.filename().c_str());
    ImGui::TextDisabled("%s free", format_bytes(free_bytes_).c_str());
    if (recording_.unwritten > 0) {
        ImGui::TextColored(kWarnColour, "The disk is behind: %s waiting", format_bytes(recording_.unwritten).c_str());
    }
}

// ---------------------------------------------------------------------------------------------
// Recordings browser
// ---------------------------------------------------------------------------------------------

void StudioUi::init_recordings_dir() {
    std::string dir;
    std::ifstream in(recordings_dir_file());
    std::getline(in, dir);
    recordings_dir_ = dir.empty() ? eb::default_recordings_dir() : fs::path(dir);
    browse_dir_     = recordings_dir_;
    std::snprintf(recordings_dir_edit_, sizeof(recordings_dir_edit_), "%s", recordings_dir_.c_str());
    refresh_files();
}

void StudioUi::set_recordings_dir(const std::string &dir) {
    std::string d = dir;
    while (d.size() > 1 && d.back() == '/') {
        d.pop_back();
    }
    if (d == "~" || d.rfind("~/", 0) == 0) {
        const char *home = std::getenv("HOME");
        d                = (home ? home : ".") + d.substr(1);
    }
    if (d.empty()) {
        d = eb::default_recordings_dir().string();
    }
    std::snprintf(recordings_dir_edit_, sizeof(recordings_dir_edit_), "%s", d.c_str());
    if (d == recordings_dir_.string()) {
        return;
    }
    if (!fs::path(d).is_absolute()) {
        report(std::string("give the full path, e.g. /home/me/recordings"), "Recordings folder");
        std::snprintf(recordings_dir_edit_, sizeof(recordings_dir_edit_), "%s", recordings_dir_.c_str());
        return;
    }
    recordings_dir_       = d;
    browse_dir_           = recordings_dir_;
    next_recording_check_ = 0.0; // free space
    refresh_files();
    std::error_code ec;
    fs::create_directories(app_dir(), ec);
    std::ofstream out(recordings_dir_file(), std::ios::trunc);
    out << d << '\n';
    log("Recordings folder: " + d + (out ? "" : " (not remembered: cannot write " + recordings_dir_file().string() + ")"));
}

void StudioUi::refresh_files() {
    std::error_code ec;
    if (browse_dir_ == recordings_dir_ && !fs::exists(recordings_dir_, ec)) {
        files_.clear(); // made by the first recording
        files_error_.clear();
        return;
    }
    files_ = eb::list_recordings(browse_dir_, files_error_);
}

void StudioUi::draw_files_section() {
    const bool recording = camera_.is_recording();
    ImGui::BeginDisabled(recording);
    ImGui::SetNextItemWidth(-ImGui::CalcTextSize("Refresh").x - ImGui::GetStyle().FramePadding.x * 2 - 8.0f);
    ImGui::InputText("##recordings_dir", recordings_dir_edit_, sizeof(recordings_dir_edit_));
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        set_recordings_dir(recordings_dir_edit_);
    }
    item_tooltip("Recordings folder. Change it and press Enter; it is remembered.");
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Refresh##files")) {
        refresh_files();
    }

    fs::path to_open, to_browse;
    ImGui::BeginChild("##files", ImVec2(0, ImGui::GetTextLineHeightWithSpacing() * 7.5f), true);
    if (browse_dir_ != recordings_dir_) {
        if (ImGui::Selectable(".. (up)")) {
            to_browse = browse_dir_.parent_path();
        }
        ImGui::TextDisabled("%s/", browse_dir_.lexically_relative(recordings_dir_).c_str());
    }
    for (const auto &f : files_) {
        const std::string label = f.is_dir ? f.name + "/" : f.name;
        if (ImGui::Selectable(label.c_str(), f.path == selected_file_, ImGuiSelectableFlags_AllowDoubleClick)) {
            if (f.is_dir) {
                to_browse = f.path;
            } else {
                selected_file_ = f.path;
                if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                    to_open = f.path;
                }
            }
        }
        if (!f.is_dir && ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s\n%s", f.name.c_str(), format_bytes(f.bytes).c_str());
        }
    }
    if (files_.empty() && files_error_.empty()) {
        ImGui::TextDisabled("No recordings here yet.");
    }
    ImGui::EndChild();
    if (!files_error_.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, kErrorColour);
        ImGui::TextWrapped("%s", files_error_.c_str());
        ImGui::PopStyleColor();
    }

    const bool listed = std::any_of(files_.begin(), files_.end(),
                                    [&](const auto &f) { return !f.is_dir && f.path == selected_file_; });
    ImGui::BeginDisabled(recording || !listed);
    const float half = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
    if (ImGui::Button("Open file", ImVec2(half, 0))) {
        to_open = selected_file_;
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!player_);
    const bool close = ImGui::Button("Close file", ImVec2(-1, 0));
    ImGui::EndDisabled();
    if (recording) {
        ImGui::TextDisabled("Stop recording to open a file.");
    } else if (camera_.is_open()) {
        ImGui::TextDisabled("Opening a file closes the camera.");
    }

    // After the widgets: these change what they show.
    if (!to_browse.empty()) {
        browse_dir_ = to_browse;
        refresh_files();
    }
    if (close) {
        close_file();
    } else if (!to_open.empty() && !recording) {
        open_file(to_open);
    }
}

// ---------------------------------------------------------------------------------------------
// Playback
// ---------------------------------------------------------------------------------------------

eb::PlaybackSettings StudioUi::playback_settings() const {
    eb::PlaybackSettings s;
    s.mode = frame_mode_ == FrameMode::Packets ? eb::PlaybackSettings::Mode::Packets
                                               : eb::PlaybackSettings::Mode::Accumulation;
    s.slice           = slice_settings_;
    s.accumulation_us = accumulation_us_;
    s.advance_us      = 1e6 / accumulation_fps_ * static_cast<double>(playback_speed_);
    return s;
}

void StudioUi::open_file(const fs::path &path) {
    if (camera_.is_recording()) {
        report(std::string("stop the recording first"), "Opening a file");
        return;
    }
    std::unique_ptr<eb::FilePlayer> player;
    try {
        player = std::make_unique<eb::FilePlayer>(path, playback_settings());
    } catch (const std::exception &e) { // what was open stays open
        source_error_ = e.what();
        log(source_error_);
        return;
    }
    close_camera();
    close_file();
    source_error_.clear();
    settings_error_.clear();
    player_        = std::move(player);
    selected_file_ = path;
    frames_shown_ = frames_dropped_ = 0;
    shown_rate_.reset();
    measured_speed_ = 0.0;
    seek_dragging_  = false;
    set_paused(false);
    reset_export_choices();
    const auto &info = player_->info();
    log("Opened " + path.string() + " (" + info.container + (info.event_format.empty() ? "" : " " + info.event_format) +
        ", " + std::to_string(info.width) + "x" + std::to_string(info.height) + ", " + format_bytes(info.size_bytes) + ")");
}

void StudioUi::close_file() {
    if (!player_) {
        return;
    }
    log("Closed " + player_->info().path.filename().string());
    player_.reset();
    shown_      = eb::EventWindow();
    have_frame_ = false;
    paused_     = false;
    time_surface_.reset();
}

void StudioUi::update_playback() {
    const double now = ImGui::GetTime();
    if (auto err = player_->take_error()) {
        source_error_ = "Reading " + player_->info().path.filename().string() + " failed: " + *err;
        log(source_error_);
    }
    player_->set_settings(playback_settings(), paused_); // does nothing if they are the same

    auto frame = player_->take(false); // after a seek, restart or settings change; also while paused
    if (!frame && !paused_ && !seek_dragging_ && now >= next_frame_time_) {
        frame = player_->take(true);
        if (frame) {
            // Catch up after a late frame, but not after a long stall.
            const double period = 1.0 / (frame_mode_ == FrameMode::Packets ? playback_fps_ : accumulation_fps_);
            next_frame_time_    = next_frame_time_ > 0.0 ? std::max(next_frame_time_ + period, now - period)
                                                         : now + period; // 0: just started
        } else if (player_->at_end()) {
            paused_ = true;
        }
    }
    if (frame) {
        if (frame->jump) {
            time_surface_.reset(); // time may go backwards
            played_us_.reset();
            play_started_ = now;
        } else {
            played_us_.add(static_cast<std::uint64_t>(std::llround(frame->advance_us)), now);
        }
        show_frame(std::move(frame->window));
    }
    if (seek_dragging_) {
        played_us_.reset(); // the wait doesn't count
        play_started_ = now;
    }
    if (!paused_ && now - play_started_ > kMeasureAfterS) {
        measured_speed_ = played_us_.rate(now) / 1e6;
    }
}

float StudioUi::playback_bar_height() const {
    return ImGui::GetFrameHeight() * 2.0f + 8.0f + 12.0f; // two rows, spacing, padding
}

void StudioUi::draw_playback_bar(float width, float height) {
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f, 6.0f));
    ImGui::BeginChild("##playback", ImVec2(width, height), true, ImGuiWindowFlags_NoScrollbar);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8.0f, 4.0f));

    // Row 1: buttons, seek bar.
    if (ImGui::Button("|<")) {
        player_->restart();
    }
    item_tooltip("Back to the beginning");
    ImGui::SameLine();
    if (ImGui::Button(paused_ ? "Play###play" : "Pause###play", ImVec2(ImGui::CalcTextSize("Pause").x + 16.0f, 0))) {
        set_paused(!paused_);
    }
    item_tooltip("Space");
    ImGui::SameLine();
    if (ImGui::Button("Step >")) {
        if (!paused_) {
            set_paused(true);
        }
        if (auto frame = player_->take(true)) {
            show_frame(std::move(frame->window));
        }
    }
    item_tooltip("One frame forward (pauses)");
    ImGui::SameLine();

    const long long start = player_->start_time(), end = player_->end_time();
    const std::string length = end >= 0 ? format_time_us(end - start) : "...";
    ImGui::SetNextItemWidth(-ImGui::CalcTextSize(length.c_str()).x - 12.0f);
    const bool building = player_->seek_state() == eb::EventFile::SeekState::Building;
    long long position  = std::max<long long>(start, player_->position());
    if (building || end <= start) {
        ImGui::BeginDisabled();
        float none = 0.0f;
        ImGui::SliderFloat("##seek", &none, 0.0f, 1.0f, building ? "Building the seek index..." : "");
        ImGui::EndDisabled();
        seek_dragging_ = false;
    } else {
        // Times are shown from the start of the recording.
        const long long lo = 0, hi = end - start;
        position           = std::min(position - start, hi);
        const std::string text = format_time_us(position);
        if (ImGui::SliderScalar("##seek", ImGuiDataType_S64, &position, &lo, &hi, text.c_str(),
                                ImGuiSliderFlags_NoInput | ImGuiSliderFlags_AlwaysClamp)) {
            player_->seek(start + position);
        }
        seek_dragging_ = ImGui::IsItemActive();
        draw_cut_range(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
    }
    ImGui::SameLine();
    ImGui::TextUnformatted(length.c_str());

    // Row 2: frame rate or speed factor, and the resulting speed.
    const float slider_width = std::max(80.0f, ImGui::GetContentRegionAvail().x * 0.28f);
    const bool packets       = frame_mode_ == FrameMode::Packets;
    const bool by_time       = slice_settings_.mode == eb::SliceSettings::Mode::ByTime;
    ImGui::SetNextItemWidth(slider_width);
    std::string speed;
    char buf[128];
    if (packets) {
        ImGui::SliderInt("frames/s", &playback_fps_, kMinPlaybackFps, kMaxPlaybackFps, "%d",
                         ImGuiSliderFlags_AlwaysClamp);
        item_tooltip("Packets shown per second of real time.");
    } else {
        ImGui::SliderFloat("speed", &playback_speed_, kMinSpeed, kMaxSpeed, "%.3gx",
                           ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp);
        item_tooltip("1x is real time. Each frame moves 1/fps x speed forward in the recording\n"
                     "(fps and accumulation are set under \"Frames\").");
        for (const auto &[label, value] :
             {std::pair<const char *, float>{"0.1x", 0.1f}, {"0.5x", 0.5f}, {"1x", 1.0f}, {"2x", 2.0f}}) {
            ImGui::SameLine();
            if (ImGui::SmallButton(label)) {
                playback_speed_ = value;
            }
        }
    }
    ImGui::SameLine();
    double nominal = playback_speed_;
    if (packets && by_time) {
        nominal = static_cast<double>(slice_settings_.duration_us) * playback_fps_ / 1e6;
        std::snprintf(buf, sizeof(buf), "  speed %.3gx  (%s x %d/s)", nominal,
                      format_duration_us(slice_settings_.duration_us).c_str(), playback_fps_);
    } else if (packets) {
        if (measured_speed_ > 0.0) {
            std::snprintf(buf, sizeof(buf), "  speed ~%.2gx (measured)", measured_speed_);
        } else {
            std::snprintf(buf, sizeof(buf), "  speed: measured while playing");
        }
        nominal = 0.0;
    } else {
        buf[0] = '\0';
    }
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(buf);
    if (nominal > 0.0 && !paused_ && measured_speed_ > 0.0 && measured_speed_ < 0.85 * nominal &&
        ImGui::GetTime() - play_started_ > 1.5) {
        ImGui::SameLine();
        ImGui::TextColored(kWarnColour, "reaching %.2gx", measured_speed_);
        item_tooltip("Every frame is shown, so playback slows down when the display refresh,\n"
                     "drawing or reading the file can't keep up.");
    }

    ImGui::PopStyleVar();
    ImGui::EndChild();
    ImGui::PopStyleVar();
}

void StudioUi::draw_file_info_section() {
    const auto &info = player_->info();
    const auto scan  = player_->scan();
    const std::string pending = "reading the file... " + std::to_string(static_cast<int>(scan.progress * 100.0f)) + "%";
    if (ImGui::BeginTable("##file_info", 2, ImGuiTableFlags_SizingStretchProp)) {
        info_row("File", info.path.filename().string());
        info_row("Size", format_bytes(info.size_bytes));
        info_row("Format", info.container + (info.event_format.empty() ? "" : " (" + info.event_format + ")"));
        info_row("Sensor", info.sensor_name);
        info_row("Resolution", std::to_string(info.width) + " x " + std::to_string(info.height));
        info_row("Serial", info.serial);
        info_row("Integrator", info.integrator);
        info_row("Plugin", info.plugin_name);
        info_row("Recorded", info.date);
        if (!scan.done) {
            info_row("Duration", pending);
            info_row("Events", pending);
        } else {
            info_row("Duration", scan.events ? format_time_us(scan.last_t) : "-");
            info_row("Events", format_count(scan.events));
            if (scan.events > 0) {
                char on[32];
                std::snprintf(on, sizeof(on), "%.1f%%", 100.0 * static_cast<double>(scan.on_events) /
                                                            static_cast<double>(scan.events));
                info_row("ON events", on);
                info_row("First / last", std::to_string(scan.first_t) + " / " + std::to_string(scan.last_t) + " us");
                info_row("Average rate", format_rate(static_cast<double>(scan.events) * 1e6 /
                                                     static_cast<double>(std::max<long long>(1, scan.last_t))));
            }
        }
        ImGui::EndTable();
    }
    if (!scan.error.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, kErrorColour);
        ImGui::TextWrapped("The file could not be read to its end: %s", scan.error.c_str());
        ImGui::PopStyleColor();
    }
}

} // namespace eb_pi_studio
