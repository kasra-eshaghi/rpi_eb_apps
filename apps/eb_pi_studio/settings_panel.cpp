// Camera settings (Phase 2): side-panel sections, the image tools for ROI windows and the pixel
// mask, overlays and banners on the image. Every value shown is read back from the camera
// (refresh_settings), not the last value sent.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>

#include "studio_ui.h"
#include "ui_common.h"

namespace eb_pi_studio {
namespace {

/// How often settings are read back from the camera when nothing changed them.
constexpr double kSettingsRefreshS = 1.0;
/// Changes slower than this are reported in the log with their duration.
constexpr double kSlowChangeMs = 300.0;

double elapsed_ms(std::chrono::steady_clock::time_point since) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - since).count();
}

const char *sync_name(eb::SyncMode m) {
    switch (m) {
    case eb::SyncMode::Master:
        return "Master";
    case eb::SyncMode::Slave:
        return "Slave";
    case eb::SyncMode::Standalone:
        break;
    }
    return "Standalone";
}

void copy_path(char *dst, std::size_t size, const std::filesystem::path &p) {
    std::snprintf(dst, size, "%s", p.string().c_str());
}

/// Creates the folder of `path` if needed; returns an error message or "".
std::string ensure_parent(const std::filesystem::path &path) {
    std::error_code ec;
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), ec);
    }
    return ec ? "Cannot create " + path.parent_path().string() + ": " + ec.message() : std::string();
}

ImVec2 operator+(const ImVec2 &a, const ImVec2 &b) {
    return ImVec2(a.x + b.x, a.y + b.y);
}

} // namespace

// ---------------------------------------------------------------------------------------------
// Settings plumbing
// ---------------------------------------------------------------------------------------------

void StudioUi::init_settings_paths() {
    copy_path(bias_path_, sizeof(bias_path_), app_dir() / "biases.bias");
    copy_path(state_path_, sizeof(state_path_), app_dir() / "camera_state.json");
}

void StudioUi::refresh_settings() {
    next_settings_refresh_ = ImGui::GetTime() + kSettingsRefreshS;
    eb::CameraSettings *s  = camera_.settings();
    if (!s) {
        cam_ = SettingsCache{};
        return;
    }
    SettingsCache c;
    try {
        if (s->has_biases()) {
            c.biases = s->biases();
        }
        if (s->has_erc()) {
            c.erc = s->erc();
        }
        if (s->has_sync()) {
            c.sync = s->sync_mode();
        }
        if (s->has_test_pattern()) {
            c.test_pattern = s->test_pattern();
        }
        c.region_method  = s->region_method();
        c.region_in_sync = s->region_in_sync();
        c.valid          = true;
    } catch (const std::exception &e) {
        if (cam_.valid) { // log once, not every second
            log(std::string("Reading the camera settings failed: ") + e.what());
        }
    }
    cam_ = std::move(c);
}

bool StudioUi::report(const eb::Error &err, const std::string &what) {
    if (!err) {
        return false;
    }
    settings_error_ = what + ": " + *err;
    log(settings_error_);
    return true;
}

void StudioUi::apply_region(const eb::RegionConfig &region, const char *what) {
    eb::CameraSettings *s = camera_.settings();
    if (!s) {
        return;
    }
    if (camera_.is_recording()) { // user decision 2026-12-18: a long mask write has crashed OpenEB
        report(std::string("not possible while recording"), what);
        return;
    }
    const auto t0       = std::chrono::steady_clock::now();
    const auto before   = s->region_method();
    const bool failed   = report(s->set_region(region), what);
    const double ms     = elapsed_ms(t0);
    if (!failed && (ms > kSlowChangeMs || s->region_method() != before)) {
        const char *how = s->region_method() == eb::RegionMethod::PixelMask    ? "per-pixel mask"
                          : s->region_method() == eb::RegionMethod::RoiWindows ? "ROI windows"
                                                                                : "whole sensor";
        char buf[160];
        std::snprintf(buf, sizeof(buf), "%s: now programmed as %s (%.0f ms)", what, how, ms);
        log(buf);
    }
    overlay_dirty_ = true;
    refresh_settings();
}

void StudioUi::reset_camera_to_defaults() {
    eb::CameraSettings *s = camera_.settings();
    if (!s || camera_.is_recording()) {
        return;
    }
    settings_error_.clear();
    tool_     = ImageTool::None;
    dragging_ = false;
    hot_counts_.reset();
    hot_result_ = eb::HotPixelResult{};
    const auto t0 = std::chrono::steady_clock::now();
    bool failed   = report(s->reset_to_defaults(), "Reset to defaults");
    if (cam_.test_pattern && *cam_.test_pattern != 0) {
        failed |= report(camera_.set_test_pattern(0), "Test pattern back to Pixel Array");
    }
    if (!camera_.is_streaming()) {
        failed |= report(camera_.set_streaming(true), "Starting the event stream");
    }
    time_surface_.reset(); // timestamps restart from 0 if the stream was restarted
    overlay_dirty_ = true;
    refresh_settings();
    char buf[96];
    std::snprintf(buf, sizeof(buf), "Camera reset to defaults%s (%.0f ms)", failed ? ", with errors" : "",
                  elapsed_ms(t0));
    log(buf);
}

// ---------------------------------------------------------------------------------------------
// Side-panel sections
// ---------------------------------------------------------------------------------------------

void StudioUi::draw_stream_section() {
    const bool streaming = camera_.is_streaming();
    if (streaming) {
        if (ImGui::Button("Stop event stream###stream", ImVec2(-1, 0))) {
            stop_recording();
            report(camera_.set_streaming(false), "Stopping the event stream");
            refresh_settings();
        }
    } else {
        const double wait = camera_.seconds_until_start_allowed();
        char label[64];
        if (wait > 0.0) {
            std::snprintf(label, sizeof(label), "Start event stream (in %.1f s)###stream", wait);
        } else {
            std::snprintf(label, sizeof(label), "Start event stream###stream");
        }
        ImGui::BeginDisabled(wait > 0.0);
        if (ImGui::Button(label, ImVec2(-1, 0))) {
            const auto t0 = std::chrono::steady_clock::now();
            time_surface_.reset(); // timestamps restart from 0
            if (!report(camera_.set_streaming(true), "Starting the event stream")) {
                char buf[96];
                std::snprintf(buf, sizeof(buf), "Event stream started (%.0f ms, settings re-applied)", elapsed_ms(t0));
                log(buf);
            }
            refresh_settings();
        }
        ImGui::EndDisabled();
        item_tooltip("The sensor is powered off while the stream is stopped; it must stay off\n"
                     "for at least 1 s before it starts again.");
    }
    ImGui::TextDisabled("Event format:");
    ImGui::SameLine();
    ImGui::TextUnformatted(camera_.info().event_format.empty() ? "-" : camera_.info().event_format.c_str());
    ImGui::SameLine();
    ImGui::TextDisabled("(read-only)");
}

void StudioUi::draw_biases_section() {
    eb::CameraSettings *s = camera_.settings();
    if (!s->has_biases()) {
        ImGui::TextDisabled("This camera has no bias control.");
        return;
    }
    const float slider_width = ImGui::GetContentRegionAvail().x * 0.45f;
    bool changed             = false;
    for (const auto &b : cam_.biases) {
        ImGui::PushID(b.name.c_str());
        int v = b.value;
        ImGui::SetNextItemWidth(slider_width);
        if (ImGui::SliderInt(b.name.c_str(), &v, b.min, b.max, "%d", ImGuiSliderFlags_AlwaysClamp) && v != b.value) {
            report(s->set_bias(b.name, v), "Setting " + b.name);
            changed = true;
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s: %d (read back from the camera)\nDriver range [%d, %d], default %d\n"
                              "Ctrl+click to type a value.",
                              b.name.c_str(), b.value, b.min, b.max, b.default_value);
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(b.value == b.default_value);
        if (ImGui::SmallButton("default")) {
            report(s->reset_bias(b.name), "Resetting " + b.name);
            changed = true;
        }
        ImGui::EndDisabled();
        ImGui::PopID();
    }
    if (ImGui::Button("All biases to default")) {
        report(s->reset_all_biases(), "Resetting the biases");
        changed = true;
    }

    ImGui::Spacing();
    ImGui::TextDisabled(".bias file (same format as metavision_viewer -b):");
    ImGui::SetNextItemWidth(-1);
    ImGui::InputText("##bias_path", bias_path_, sizeof(bias_path_));
    if (ImGui::Button("Load##bias")) {
        if (!report(s->load_bias_file(bias_path_), std::string("Loading ") + bias_path_)) {
            log(std::string("Biases loaded from ") + bias_path_);
        }
        changed = true;
    }
    ImGui::SameLine();
    if (ImGui::Button("Save##bias")) {
        const std::string dir_err = ensure_parent(bias_path_);
        if (!dir_err.empty()) {
            report(dir_err, "Saving biases");
        } else if (!report(s->save_bias_file(bias_path_), std::string("Saving ") + bias_path_)) {
            log(std::string("Biases saved to ") + bias_path_);
        }
    }
    if (changed) {
        refresh_settings();
    }
}

void StudioUi::draw_region_section() {
    eb::CameraSettings *s = camera_.settings();
    if (!s->has_roi() && !s->has_pixel_mask()) {
        ImGui::TextDisabled("This camera has no ROI or pixel mask.");
        return;
    }
    const eb::RegionConfig &r = s->region();
    const int max_windows     = eb::driver_abi::kMaxRoiWindows;
    draw_locked_note();
    ImGui::BeginDisabled(camera_.is_recording());

    // Mouse tool on the image.
    int tool = static_cast<int>(tool_);
    ImGui::TextDisabled("Mouse on the image:");
    const bool image_view = !is_3d(view_mode_);
    ImGui::BeginDisabled(!image_view);
    ImGui::RadioButton("View", &tool, static_cast<int>(ImageTool::None));
    ImGui::SameLine();
    ImGui::RadioButton("Draw windows", &tool, static_cast<int>(ImageTool::DrawWindow));
    ImGui::SameLine();
    ImGui::RadioButton("Mask brush", &tool, static_cast<int>(ImageTool::MaskBrush));
    ImGui::EndDisabled();
    if (!image_view) {
        ImGui::TextDisabled("(not available in the 3D views)");
    }
    if (tool != static_cast<int>(tool_)) {
        tool_     = static_cast<ImageTool>(tool);
        dragging_ = false;
        overlay_dirty_ = true;
    }
    ImGui::Checkbox("Show windows and mask on the image", &show_overlays_);

    // --- Windows ---
    section_title("Windows");
    if (tool_ == ImageTool::DrawWindow) {
        ImGui::TextWrapped("Drag on the image to add a window. Right-click inside a window to remove it.");
    }
    eb::RegionConfig next = r;
    bool region_changed   = false;
    const char *what      = "";
    int mode              = static_cast<int>(r.mode);
    if (ImGui::RadioButton("ROI (events only inside)", &mode, static_cast<int>(eb::RoiMode::ROI)) ||
        ImGui::RadioButton("RONI (no events inside)", &mode, static_cast<int>(eb::RoiMode::RONI))) {
        next.mode      = static_cast<eb::RoiMode>(mode);
        region_changed = next.mode != r.mode;
        what           = "Changing ROI/RONI";
    }
    bool enabled = r.windows_enabled;
    if (ImGui::Checkbox("Windows enabled", &enabled)) {
        next.windows_enabled = enabled;
        region_changed       = true;
        what                 = enabled ? "Enabling the windows" : "Disabling the windows";
    }
    item_tooltip("Off: the windows are kept but not applied (whole sensor, apart from masked pixels).");
    ImGui::SameLine();
    ImGui::TextDisabled("%d / %d windows", static_cast<int>(r.windows.size()), max_windows);

    int remove = -1;
    for (int i = 0; i < static_cast<int>(r.windows.size()); ++i) {
        const auto &w = r.windows[i];
        ImGui::PushID(i);
        if (ImGui::SmallButton("x")) {
            remove = i;
        }
        item_tooltip("Remove this window");
        ImGui::SameLine();
        ImGui::Text("%2d: x %d..%d, y %d..%d  (%d x %d)", i + 1, w.x, w.x + w.width - 1, w.y, w.y + w.height - 1,
                    w.width, w.height);
        ImGui::PopID();
    }
    if (remove >= 0) {
        next.windows.erase(next.windows.begin() + remove);
        region_changed = true;
        what           = "Removing a window";
    }
    ImGui::BeginDisabled(r.windows.empty());
    if (ImGui::Button("Clear windows")) {
        next.windows.clear();
        region_changed = true;
        what           = "Clearing the windows";
    }
    ImGui::EndDisabled();

    // --- Pixel mask ---
    section_title("Pixel mask");
    if (!s->has_pixel_mask()) {
        ImGui::TextDisabled("No per-pixel mask on this camera.");
    } else {
        ImGui::Text("%s pixels masked", format_count(r.user_mask.disabled_count()).c_str());
        if (tool_ == ImageTool::MaskBrush) {
            ImGui::TextWrapped("Left-drag on the image masks pixels (turns them off); right-drag unmasks them. "
                               "Applied when you release the button.");
        }
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.45f);
        ImGui::SliderInt("brush size", &brush_size_, 1, 31, "%d px", ImGuiSliderFlags_AlwaysClamp);
        ImGui::BeginDisabled(r.user_mask.disabled_count() == 0);
        if (ImGui::Button("Clear mask")) {
            next.user_mask.enable_all();
            region_changed = true;
            what           = "Clearing the pixel mask";
        }
        ImGui::EndDisabled();
    }
    if (region_changed) {
        apply_region(next, what);
    }

    // --- How it is programmed, and whether the camera holds it ---
    section_title("In the camera");
    const char *how = cam_.region_method == eb::RegionMethod::PixelMask    ? "per-pixel mask (windows + mask combined)"
                      : cam_.region_method == eb::RegionMethod::RoiWindows ? "sensor ROI unit (windows)"
                                                                            : "whole sensor active";
    ImGui::TextDisabled("Programmed as:");
    ImGui::SameLine();
    ImGui::TextWrapped("%s", how);
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Windows and the pixel mask use the same switches in the sensor, so:\n"
                          " - no masked pixels: windows go to the sensor's ROI unit (fast);\n"
                          " - any masked pixel: windows and mask are combined into one per-pixel mask.\n"
                          "Switching to the per-pixel mask takes about 1-2 s.");
    }
    if (cam_.region_in_sync) {
        ImGui::TextColored(kOkColour, "Camera matches (read back)");
    } else {
        ImGui::TextColored(kErrorColour, "Camera does not match");
        ImGui::SameLine();
        if (ImGui::SmallButton("Re-apply")) {
            const auto t0 = std::chrono::steady_clock::now();
            if (!report(s->reapply_region(), "Re-applying the region")) {
                char buf[64];
                std::snprintf(buf, sizeof(buf), "Region re-applied (%.0f ms)", elapsed_ms(t0));
                log(buf);
            }
            refresh_settings();
        }
    }
    if (cam_.region_method == eb::RegionMethod::RoiWindows) {
        const int W = s->sensor_width(), H = s->sensor_height();
        const bool at_edge = std::any_of(r.windows.begin(), r.windows.end(), [&](const eb::RoiWindow &w) {
            return w.x + w.width >= W || w.y + w.height >= H;
        });
        if (at_edge) {
            ImGui::PushStyleColor(ImGuiCol_Text, kWarnColour);
            ImGui::TextWrapped("The sensor's ROI unit cannot reach the last column/row (%d/%d): it is left out "
                               "of windows that touch it. Masking any pixel switches to the exact per-pixel mode.",
                               W - 1, H - 1);
            ImGui::PopStyleColor();
        }
    }
    ImGui::EndDisabled();
}

void StudioUi::draw_hot_pixel_section() {
    eb::CameraSettings *s = camera_.settings();
    if (!s->has_pixel_mask()) {
        ImGui::TextDisabled("Needs a per-pixel mask; this camera has none.");
        return;
    }
    ImGui::TextWrapped("Point the camera at a static scene (or cover it), count events per pixel, "
                       "and mask the pixels far busier than the rest.");
    const float w = ImGui::GetContentRegionAvail().x * 0.45f;
    ImGui::SetNextItemWidth(w);
    ImGui::SliderFloat("counting time", &hot_count_s_, 0.2f, 10.0f, "%.1f s", ImGuiSliderFlags_AlwaysClamp);
    ImGui::SetNextItemWidth(w);
    if (ImGui::SliderFloat("threshold (k sigma)", &hot_k_sigma_, 2.0f, 30.0f, "%.1f", ImGuiSliderFlags_AlwaysClamp) &&
        hot_counts_) {
        hot_result_ = eb::find_hot_pixels(*hot_counts_, s->sensor_width(), s->sensor_height(), hot_k_sigma_);
        overlay_dirty_ = true;
    }
    item_tooltip("A pixel is hot if its count is above mean + k * standard deviation.");

    const bool running = camera_.pixel_count_running();
    ImGui::BeginDisabled(running || !camera_.is_streaming());
    if (ImGui::Button(running ? "Counting..." : "Find hot pixels")) {
        hot_counts_.reset();
        hot_result_ = eb::HotPixelResult{};
        camera_.start_pixel_count(static_cast<Metavision::timestamp>(hot_count_s_ * 1e6));
        overlay_dirty_ = true;
        log("Counting events per pixel for " + format_duration_us(static_cast<long long>(hot_count_s_ * 1e6)));
    }
    ImGui::EndDisabled();
    if (!camera_.is_streaming()) {
        ImGui::SameLine();
        ImGui::TextDisabled("(start the event stream)");
    }
    if (!hot_counts_) {
        return;
    }

    ImGui::Text("Mean %.2f, sigma %.2f events/pixel; threshold %.1f", hot_result_.mean, hot_result_.stddev,
                hot_result_.threshold);
    const auto &px = hot_result_.pixels;
    if (px.empty()) {
        ImGui::TextColored(kOkColour, "No hot pixels found.");
    } else {
        ImGui::TextColored(kWarnColour, "%s hot pixels (yellow on the image)", format_count(px.size()).c_str());
        const int W = s->sensor_width();
        std::string top;
        for (std::size_t i = 0; i < std::min<std::size_t>(px.size(), 5); ++i) {
            const auto [x, y] = px[i];
            top += (i ? ", " : "") + std::string("(") + std::to_string(x) + "," + std::to_string(y) + "): " +
                   std::to_string((*hot_counts_)[static_cast<std::size_t>(y) * W + x]);
        }
        ImGui::TextDisabled("Busiest: %s%s", top.c_str(), px.size() > 5 ? ", ..." : "");
        char label[64];
        std::snprintf(label, sizeof(label), "Mask these %zu pixels", px.size());
        draw_locked_note();
        ImGui::BeginDisabled(camera_.is_recording());
        if (ImGui::Button(label)) {
            eb::RegionConfig next = s->region();
            for (const auto &[x, y] : px) {
                next.user_mask.set(x, y, false);
            }
            apply_region(next, "Masking hot pixels");
            hot_counts_.reset();
            hot_result_ = eb::HotPixelResult{};
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
    }
    if (ImGui::Button("Discard")) {
        hot_counts_.reset();
        hot_result_    = eb::HotPixelResult{};
        overlay_dirty_ = true;
    }
}

void StudioUi::draw_erc_section() {
    eb::CameraSettings *s = camera_.settings();
    if (!s->has_erc()) {
        ImGui::TextDisabled("This camera has no event rate controller.");
        return;
    }
    const eb::ErcState &e = cam_.erc;
    bool changed          = false;
    bool en               = e.enabled;
    if (ImGui::Checkbox("Limit the event rate (ERC)", &en)) {
        report(s->set_erc(en, e.rate), en ? "Enabling the ERC" : "Disabling the ERC");
        changed = true;
    }
    item_tooltip("The sensor's Event Rate Controller drops events when the rate goes above the limit.");

    if (!erc_rate_editing_) {
        erc_rate_edit_ = e.rate;
    }
    const std::uint32_t step = 100'000, step_fast = 1'000'000;
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.45f);
    ImGui::InputScalar("max ev/s", ImGuiDataType_U32, &erc_rate_edit_, &step, &step_fast);
    erc_rate_editing_ = ImGui::IsItemActive();
    item_tooltip("Press Enter or leave the field to apply.");
    std::optional<std::uint32_t> new_rate;
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        new_rate = erc_rate_edit_;
    }
    const std::pair<const char *, std::uint32_t> presets[] = {
        {"100k", 100'000}, {"1M", 1'000'000}, {"5M", 5'000'000}, {"10M", 10'000'000}, {"20M", 20'000'000}};
    for (const auto &[label, value] : presets) {
        if (ImGui::SmallButton(label)) {
            new_rate = value;
        }
        ImGui::SameLine();
    }
    ImGui::NewLine();
    if (new_rate) {
        const std::uint32_t rate = std::clamp(*new_rate, e.min_rate, e.max_rate);
        report(s->set_erc(e.enabled, rate), "Setting the ERC rate");
        changed = true;
    }
    ImGui::TextDisabled("Camera: %s, limit %s (range %s .. %s)", e.enabled ? "on" : "off", format_rate(e.rate).c_str(),
                        format_rate(e.min_rate).c_str(), format_rate(e.max_rate).c_str());
    if (camera_.is_streaming()) {
        ImGui::TextDisabled("Event rate now: %s", format_rate(camera_.stats().event_rate).c_str());
    }
    if (changed) {
        refresh_settings();
    }
}

void StudioUi::draw_sync_section() {
    eb::CameraSettings *s = camera_.settings();
    if (!s->has_sync()) {
        ImGui::TextDisabled("This camera has no synchronisation control.");
        return;
    }
    const bool second_camera = sources_.size() > 1;
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.45f);
    if (ImGui::BeginCombo("mode", sync_name(cam_.sync))) {
        for (auto m : {eb::SyncMode::Standalone, eb::SyncMode::Master, eb::SyncMode::Slave}) {
            const bool allowed = m == eb::SyncMode::Standalone || second_camera;
            ImGui::BeginDisabled(!allowed);
            if (ImGui::Selectable(sync_name(m), m == cam_.sync) && m != cam_.sync) {
                report(s->set_sync_mode(m), std::string("Setting sync mode ") + sync_name(m));
                refresh_settings();
            }
            ImGui::EndDisabled();
        }
        ImGui::EndCombo();
    }
    if (!second_camera) {
        ImGui::TextDisabled("Master/Slave need a second camera; only one was found.\n"
                            "(A lone camera in Slave mode sends no events.)");
    }
}

void StudioUi::draw_camera_state_section() {
    eb::CameraSettings *s = camera_.settings();
    ImGui::TextWrapped("All settings in OpenEB's JSON format (loads in metavision_viewer -j: biases, ERC, sync, "
                       "ROI windows). Masked pixels are stored under \"eb_pi_studio\"; only this app uses them.");
    ImGui::SetNextItemWidth(-1);
    ImGui::InputText("##state_path", state_path_, sizeof(state_path_));
    draw_locked_note();
    ImGui::BeginDisabled(camera_.is_recording());
    const bool load = ImGui::Button("Load##state");
    ImGui::EndDisabled();
    if (load) {
        const auto t0 = std::chrono::steady_clock::now();
        if (!report(s->load_state(state_path_), std::string("Loading ") + state_path_)) {
            char buf[64];
            std::snprintf(buf, sizeof(buf), " (%.0f ms)", elapsed_ms(t0));
            log(std::string("Camera state loaded from ") + state_path_ + buf);
        }
        overlay_dirty_ = true;
        refresh_settings();
    }
    ImGui::SameLine();
    if (ImGui::Button("Save##state")) {
        const std::string dir_err = ensure_parent(state_path_);
        if (!dir_err.empty()) {
            report(dir_err, "Saving the camera state");
        } else if (!report(s->save_state(state_path_), std::string("Saving ") + state_path_)) {
            log(std::string("Camera state saved to ") + state_path_);
        }
    }
}

void StudioUi::draw_locked_note() {
    if (camera_.is_recording()) {
        ImGui::TextColored(kWarnColour, "Locked while recording.");
    }
}

void StudioUi::draw_reset_footer() {
    ImGui::BeginDisabled(!camera_.is_open() || camera_.is_recording());
    if (ImGui::Button("Reset camera to defaults", ImVec2(-1, 0))) {
        reset_camera_to_defaults();
    }
    ImGui::EndDisabled();
    item_tooltip("Biases, windows, pixel mask, ERC, sync and test pattern back to the driver defaults;\n"
                 "starts the event stream if it is stopped.");
    if (!settings_error_.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, kErrorColour);
        ImGui::TextWrapped("%s", settings_error_.c_str());
        ImGui::PopStyleColor();
        if (ImGui::SmallButton("Dismiss")) {
            settings_error_.clear();
        }
    }
}

// ---------------------------------------------------------------------------------------------
// Image tools, overlays, banners
// ---------------------------------------------------------------------------------------------

void StudioUi::handle_image_tools(const ImVec2 &origin, float zoom) {
    eb::CameraSettings *s = camera_.settings();
    if (!s || tool_ == ImageTool::None) {
        dragging_ = false;
        return;
    }
    const int W = s->sensor_width(), H = s->sensor_height();
    const ImGuiIO &io = ImGui::GetIO();
    const int px = std::clamp(static_cast<int>(std::floor((io.MousePos.x - origin.x) / zoom)), 0, W - 1);
    const int py = std::clamp(static_cast<int>(std::floor((io.MousePos.y - origin.y) / zoom)), 0, H - 1);
    const bool hovered = ImGui::IsItemHovered();

    auto paint = [&](int cx, int cy) {
        const int lo = -(brush_size_ / 2);
        for (int dy = lo; dy < lo + brush_size_; ++dy) {
            for (int dx = lo; dx < lo + brush_size_; ++dx) {
                const int x = cx + dx, y = cy + dy;
                if (x >= 0 && y >= 0 && x < W && y < H) {
                    brush_mask_.set(x, y, !drag_masks_);
                }
            }
        }
    };
    auto paint_line = [&](int x0, int y0, int x1, int y1) {
        const int n = std::max(std::abs(x1 - x0), std::abs(y1 - y0));
        for (int i = 0; i <= n; ++i) {
            const double t = n ? static_cast<double>(i) / n : 0.0;
            paint(static_cast<int>(std::lround(x0 + t * (x1 - x0))), static_cast<int>(std::lround(y0 + t * (y1 - y0))));
        }
        overlay_dirty_ = true;
    };

    if (!dragging_ && hovered) {
        const bool left = ImGui::IsMouseClicked(ImGuiMouseButton_Left);
        const bool right = ImGui::IsMouseClicked(ImGuiMouseButton_Right);
        if (left || (right && tool_ == ImageTool::MaskBrush)) {
            dragging_   = true;
            drag_masks_ = left;
            drag_x0_ = drag_x1_ = px;
            drag_y0_ = drag_y1_ = py;
            if (tool_ == ImageTool::MaskBrush) {
                brush_mask_ = s->region().user_mask;
                paint_line(px, py, px, py);
            }
        } else if (right && tool_ == ImageTool::DrawWindow) {
            // Remove the last-drawn window under the mouse.
            eb::RegionConfig next = s->region();
            for (int i = static_cast<int>(next.windows.size()) - 1; i >= 0; --i) {
                if (next.windows[i].contains(px, py)) {
                    next.windows.erase(next.windows.begin() + i);
                    apply_region(next, "Removing a window");
                    break;
                }
            }
        }
    }
    if (!dragging_) {
        return;
    }
    if (ImGui::IsKeyPressed(ImGui::GetKeyIndex(ImGuiKey_Escape))) { // cancel
        dragging_      = false;
        overlay_dirty_ = true;
        return;
    }
    if (tool_ == ImageTool::MaskBrush && (px != drag_x1_ || py != drag_y1_)) {
        paint_line(drag_x1_, drag_y1_, px, py);
    }
    drag_x1_ = px;
    drag_y1_ = py;

    const ImGuiMouseButton button =
        tool_ == ImageTool::MaskBrush && !drag_masks_ ? ImGuiMouseButton_Right : ImGuiMouseButton_Left;
    if (ImGui::IsMouseDown(button)) {
        return;
    }
    dragging_             = false;
    eb::RegionConfig next = s->region();
    if (tool_ == ImageTool::DrawWindow) {
        if (static_cast<int>(next.windows.size()) >= eb::driver_abi::kMaxRoiWindows) {
            report(std::string("at most ") + std::to_string(eb::driver_abi::kMaxRoiWindows) + " windows",
                   "Adding a window");
            return;
        }
        const int x = std::min(drag_x0_, drag_x1_), y = std::min(drag_y0_, drag_y1_);
        next.windows.push_back({x, y, std::abs(drag_x1_ - drag_x0_) + 1, std::abs(drag_y1_ - drag_y0_) + 1});
        next.windows_enabled = true;
        apply_region(next, "Adding a window");
    } else {
        next.user_mask = brush_mask_;
        if (next.user_mask != s->region().user_mask) {
            apply_region(next, drag_masks_ ? "Masking pixels" : "Unmasking pixels");
        }
        overlay_dirty_ = true;
    }
}

void StudioUi::rebuild_overlay() {
    overlay_dirty_        = false;
    eb::CameraSettings *s = camera_.settings();
    if (!s) {
        return;
    }
    const int W = s->sensor_width(), H = s->sensor_height();
    const eb::RegionConfig &r  = s->region();
    const eb::PixelMask &mask  = dragging_ && tool_ == ImageTool::MaskBrush ? brush_mask_ : r.user_mask;
    overlay_rgba_.assign(static_cast<std::size_t>(W) * H * 4, 0);
    auto put = [&](int x, int y, std::uint8_t cr, std::uint8_t cg, std::uint8_t cb, std::uint8_t ca) {
        std::uint8_t *p = &overlay_rgba_[(static_cast<std::size_t>(y) * W + x) * 4];
        p[0] = cr;
        p[1] = cg;
        p[2] = cb;
        p[3] = ca;
    };
    // Shade what the windows switch off.
    if (r.windows_active()) {
        eb::RegionConfig windows_only = r;
        windows_only.user_mask        = eb::PixelMask(W, H);
        const eb::PixelMask on        = eb::combined_mask(windows_only, W, H);
        for (int y = 0; y < H; ++y) {
            for (int x = 0; x < W; ++x) {
                if (!on.enabled(x, y)) {
                    put(x, y, 90, 90, 90, 70);
                }
            }
        }
    }
    // Masked pixels in red.
    if (mask.width() == W && mask.height() == H && mask.disabled_count() > 0) {
        for (int y = 0; y < H; ++y) {
            for (int x = 0; x < W; ++x) {
                if (!mask.enabled(x, y)) {
                    put(x, y, 255, 40, 40, 210);
                }
            }
        }
    }
    // Hot-pixel candidates in yellow.
    for (const auto &[x, y] : hot_result_.pixels) {
        put(x, y, 255, 220, 0, 255);
    }
    overlay_.upload(overlay_rgba_.data(), W, H);
}

void StudioUi::draw_image_overlays(const ImVec2 &origin, float zoom) {
    eb::CameraSettings *s = camera_.settings();
    if (!s) {
        return;
    }
    ImDrawList *dl = ImGui::GetWindowDrawList();
    const int W = s->sensor_width(), H = s->sensor_height();
    auto at = [&](float x, float y) { return ImVec2(origin.x + x * zoom, origin.y + y * zoom); };

    if (show_overlays_ || tool_ != ImageTool::None) {
        if (overlay_dirty_) {
            rebuild_overlay();
        }
        if (overlay_.valid()) {
            dl->AddImage(overlay_.imgui_id(), origin, at(static_cast<float>(W), static_cast<float>(H)));
        }
        const eb::RegionConfig &r = s->region();
        const ImU32 colour        = !r.windows_enabled          ? IM_COL32(160, 160, 160, 255)
                                    : r.mode == eb::RoiMode::ROI ? IM_COL32(60, 220, 90, 255)
                                                                 : IM_COL32(240, 70, 70, 255);
        for (std::size_t i = 0; i < r.windows.size(); ++i) {
            const auto &w = r.windows[i];
            dl->AddRect(at(static_cast<float>(w.x), static_cast<float>(w.y)),
                        at(static_cast<float>(w.x + w.width), static_cast<float>(w.y + w.height)), colour, 0.0f, 0, 2.0f);
            const std::string label = std::to_string(i + 1);
            dl->AddText(at(static_cast<float>(w.x), static_cast<float>(w.y)) + ImVec2(3, 1), colour, label.c_str());
        }
    }
    if (dragging_ && tool_ == ImageTool::DrawWindow) {
        const float x0 = static_cast<float>(std::min(drag_x0_, drag_x1_));
        const float y0 = static_cast<float>(std::min(drag_y0_, drag_y1_));
        const float x1 = static_cast<float>(std::max(drag_x0_, drag_x1_) + 1);
        const float y1 = static_cast<float>(std::max(drag_y0_, drag_y1_) + 1);
        dl->AddRect(at(x0, y0), at(x1, y1), IM_COL32(255, 220, 0, 255), 0.0f, 0, 2.0f);
        char label[32];
        std::snprintf(label, sizeof(label), "%.0f x %.0f", x1 - x0, y1 - y0);
        dl->AddText(at(x0, y1) + ImVec2(2, 2), IM_COL32(255, 220, 0, 255), label);
    }
    if (tool_ == ImageTool::MaskBrush && hover_x_ >= 0) {
        const float lo = static_cast<float>(-(brush_size_ / 2));
        const float n  = static_cast<float>(brush_size_);
        dl->AddRect(at(hover_x_ + lo, hover_y_ + lo), at(hover_x_ + lo + n, hover_y_ + lo + n),
                    IM_COL32(255, 255, 255, 220), 0.0f, 0, 1.5f);
    }
}

void StudioUi::draw_view_banners() {
    struct Banner {
        std::string text;
        ImU32 colour;
    };
    std::vector<Banner> banners;
    if (cam_.test_pattern && *cam_.test_pattern != 0) {
        // The app never turns a pattern on, but the sensor keeps one set by another tool.
        banners.push_back({"SENSOR TEST PATTERN ON, not live events (use Reset camera to defaults)",
                           IM_COL32(190, 30, 170, 235)});
    }
    if (camera_.is_recording()) {
        banners.push_back({"REC  " + format_time_us(static_cast<long long>(recording_.seconds * 1e6)) + "  " +
                               format_bytes(recording_.bytes),
                           IM_COL32(200, 20, 20, 235)});
    }
    if (camera_.is_open() && !camera_.is_streaming()) {
        banners.push_back({"EVENT STREAM STOPPED", IM_COL32(170, 40, 40, 235)});
    }
    if (player_ && paused_ && player_->at_end()) {
        banners.push_back({"END OF FILE  (Space to play again)", IM_COL32(200, 120, 0, 230)});
    } else if (paused_) {
        banners.push_back({"PAUSED  (Space to resume)", IM_COL32(200, 120, 0, 230)});
    }
    if (tool_ == ImageTool::DrawWindow) {
        banners.push_back({"DRAW WINDOWS: drag to add, right-click to remove", IM_COL32(40, 110, 60, 230)});
    } else if (tool_ == ImageTool::MaskBrush) {
        banners.push_back({"MASK BRUSH: left-drag masks, right-drag unmasks", IM_COL32(150, 40, 40, 230)});
    }
    ImDrawList *dl = ImGui::GetWindowDrawList();
    ImVec2 a       = ImGui::GetWindowPos() + ImVec2(8, 8);
    for (const auto &b : banners) {
        const ImVec2 ts = ImGui::CalcTextSize(b.text.c_str());
        const ImVec2 e  = a + ImVec2(ts.x + 16, ts.y + 8);
        dl->AddRectFilled(a, e, b.colour, 4.0f);
        dl->AddText(a + ImVec2(8, 4), IM_COL32(255, 255, 255, 255), b.text.c_str());
        a.y = e.y + 4;
    }
}

} // namespace eb_pi_studio
