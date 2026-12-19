#include "studio_ui.h"

#include "ui_common.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <exception>

#include <imgui.h>

namespace eb_pi_studio {
namespace {

constexpr float kSplitterThickness = 6.0f;
constexpr float kMinPanelSize      = 80.0f;
constexpr float kMinZoom           = 0.25f;
constexpr float kMaxZoom           = 32.0f;

constexpr long long kMinAccumulationUs = 100;
constexpr long long kMaxAccumulationUs = 1'000'000;
constexpr int kMinFps                  = 1;
constexpr int kMaxFps                  = 120;
/// Extra history kept beyond the accumulation time, so a frame never misses events that are
/// still being delivered.
constexpr long long kHistoryMarginUs = 100'000;

/// Draws a draggable splitter bar at the cursor and moves `size` by the drag amount.
/// `vertical` = the bar is vertical (between left and right parts). `sign` = +1 if dragging
/// right/down grows `size`, -1 if it shrinks it.
void splitter(const char *id, bool vertical, float length, float sign, float &size, float max_size) {
    const ImVec2 bar_size = vertical ? ImVec2(kSplitterThickness, length) : ImVec2(length, kSplitterThickness);
    ImGui::InvisibleButton(id, bar_size);
    const bool active  = ImGui::IsItemActive();
    const bool hovered = ImGui::IsItemHovered();
    if (active || hovered) {
        ImGui::SetMouseCursor(vertical ? ImGuiMouseCursor_ResizeEW : ImGuiMouseCursor_ResizeNS);
    }
    if (active) {
        const ImVec2 delta = ImGui::GetIO().MouseDelta;
        size += sign * (vertical ? delta.x : delta.y);
    }
    size = std::clamp(size, kMinPanelSize, std::max(kMinPanelSize, max_size));

    const ImU32 colour = ImGui::GetColorU32(active    ? ImGuiCol_SeparatorActive
                                            : hovered ? ImGuiCol_SeparatorHovered
                                                      : ImGuiCol_Separator);
    const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
    ImDrawList *dl = ImGui::GetWindowDrawList();
    if (vertical) {
        const float x = (a.x + b.x) * 0.5f;
        dl->AddLine(ImVec2(x, a.y), ImVec2(x, b.y), colour, 2.0f);
    } else {
        const float y = (a.y + b.y) * 0.5f;
        dl->AddLine(ImVec2(a.x, y), ImVec2(b.x, y), colour, 2.0f);
    }
}

void to_float3(const eb::Rgba &c, float out[3]) {
    out[0] = c.r / 255.0f;
    out[1] = c.g / 255.0f;
    out[2] = c.b / 255.0f;
}

eb::Rgba to_rgba(const float c[3]) {
    auto u8 = [](float v) { return static_cast<std::uint8_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); };
    return {u8(c[0]), u8(c[1]), u8(c[2]), 255};
}

/// Text centred in the remaining content region.
void centered_text_disabled(const char *text) {
    const ImVec2 size  = ImGui::CalcTextSize(text);
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const ImVec2 pos   = ImGui::GetCursorPos();
    ImGui::SetCursorPos(ImVec2(pos.x + std::max(0.0f, (avail.x - size.x) * 0.5f),
                               pos.y + std::max(0.0f, (avail.y - size.y) * 0.5f)));
    ImGui::TextDisabled("%s", text);
}

} // namespace

StudioUi::StudioUi() {
    set_ui_theme(true);
    set_palette(Palette::Dark);
    init_settings_paths();
    init_recordings_dir();
    camera_.set_slice_settings(slice_settings_);
    refresh_sources();
}

StudioUi::~StudioUi() {
    if (exporting()) {
        log("Export cancelled: the app is closing");
    }
    export_job_.reset();
    close_camera();
}

void StudioUi::log(std::string line) {
    std::printf("%s\n", line.c_str()); // also on the terminal, handy over SSH
    std::fflush(stdout);
    log_lines_.push_back(std::move(line));
    log_scroll_to_bottom_ = true;
}

// ---------------------------------------------------------------------------------------------
// Engine -> UI
// ---------------------------------------------------------------------------------------------

void StudioUi::show_frame(eb::EventWindow window) {
    shown_       = std::move(window);
    have_frame_  = true;
    frame_dirty_ = true;
    ++frames_shown_;
    shown_rate_.add(1, ImGui::GetTime());
}

void StudioUi::update() {
    const double now = ImGui::GetTime();

    for (const auto &e : camera_.take_errors()) {
        log("Camera error: " + e);
    }
    if (camera_.is_open()) {
        if (auto counts = camera_.take_pixel_count()) { // hot-pixel finder finished counting
            hot_counts_ = std::move(*counts);
            if (const auto *s = camera_.settings()) {
                hot_result_ = eb::find_hot_pixels(*hot_counts_, s->sensor_width(), s->sensor_height(), hot_k_sigma_);
            }
            overlay_dirty_ = true;
            log("Hot-pixel finder: " + std::to_string(hot_result_.pixels.size()) + " hot pixels");
        }
        if (now >= next_settings_refresh_) {
            refresh_settings();
        }
    }

    update_recording();
    update_export();

    if (player_) {
        update_playback();
    } else if (camera_.is_open() && frame_mode_ == FrameMode::Packets) {
        auto taken = camera_.take_latest();
        if (!paused_) {
            if (taken.slice) {
                show_frame(eb::EventWindow::from_slice(taken.slice));
            }
            frames_dropped_ += taken.skipped;
            dropped_rate_.add(taken.skipped, now);
        }
        // While paused, new slices are taken and thrown away: the image stays frozen.
    } else if (camera_.is_open() && frame_mode_ == FrameMode::Accumulation && !paused_) {
        const double period = 1.0 / accumulation_fps_;
        if (now >= next_frame_time_) {
            // Next frame one period later; if we fell behind (or just started), restart the clock.
            next_frame_time_ += period;
            if (next_frame_time_ < now) {
                next_frame_time_ = now + period;
            }
            auto w = camera_.recent_window(accumulation_us_);
            if (w.t_end > 0) {
                show_frame(std::move(w));
            }
        }
    }

    if (frame_dirty_) {
        rebuild_frame();
        frame_dirty_ = false;
    }
}

void StudioUi::rebuild_frame() {
    if (!have_frame_) {
        return;
    }
    if (is_3d(view_mode_)) {
        rebuild_scene();
        return;
    }
    const int width = source_width(), height = source_height();
    if (view_mode_ == ViewMode::TimeSurface) {
        if (width > 0 && (time_surface_.width() != width || time_surface_.height() != height)) {
            time_surface_.resize(width, height);
        }
        if (time_surface_.width() > 0) {
            time_surface_.update(shown_, surface_map_);
            texture_.upload(time_surface_.rgba().data(), time_surface_.width(), time_surface_.height());
        }
        return;
    }
    if (width > 0 && (frame_.width() != width || frame_.height() != height)) {
        frame_.resize(width, height);
    }
    if (frame_.width() == 0) {
        return;
    }
    frame_.clear(to_rgba(bg_rgb_));
    frame_.draw(shown_, to_rgba(on_rgb_), to_rgba(off_rgb_));
    texture_.upload(frame_.rgba().data(), frame_.width(), frame_.height());
}

// ---------------------------------------------------------------------------------------------
// Actions
// ---------------------------------------------------------------------------------------------

void StudioUi::open_first_camera() {
    if (sources_.empty()) {
        log("--open: no camera found");
        return;
    }
    selected_source_ = 0;
    open_camera(sources_[0].serial);
}

void StudioUi::refresh_sources() {
    try {
        sources_ = eb::LiveCamera::list_sources();
    } catch (const std::exception &e) {
        sources_.clear();
        log(std::string("Listing cameras failed: ") + e.what());
    }
    selected_source_ = std::clamp(selected_source_, 0, std::max(0, static_cast<int>(sources_.size()) - 1));
    log("Found " + std::to_string(sources_.size()) + " camera(s)");
}

void StudioUi::open_camera(const std::string &serial) {
    close_file();
    source_error_.clear();
    shown_      = eb::EventWindow();
    have_frame_ = false;
    time_surface_.reset();
    try {
        camera_.open(serial);
    } catch (const std::exception &e) {
        source_error_ = e.what();
        log(source_error_);
        return;
    }
    frames_shown_ = frames_dropped_ = 0;
    shown_rate_.reset();
    dropped_rate_.reset();
    have_frame_    = true; // an empty frame: the image area (and its tools) show before the first events
    frame_dirty_   = true;
    tool_          = ImageTool::None;
    dragging_      = false;
    overlay_dirty_ = true;
    hot_counts_.reset();
    hot_result_ = eb::HotPixelResult{};
    settings_error_.clear();
    refresh_settings();
    set_frame_mode(frame_mode_); // applies slicing / history to the new camera
    set_paused(false);
    const auto &info = camera_.info();
    log("Opened " + info.sensor_name + " '" + info.serial + "' (" + std::to_string(info.width) + "x" +
        std::to_string(info.height) + ", " + info.event_format + ")");
}

void StudioUi::close_camera() {
    if (!camera_.is_open()) {
        return;
    }
    stop_recording();
    const auto st = camera_.stats();
    camera_.close();
    shown_      = eb::EventWindow();
    have_frame_ = false;
    time_surface_.reset();
    paused_     = false;
    cam_        = SettingsCache{};
    tool_       = ImageTool::None;
    dragging_   = false;
    hot_counts_.reset();
    hot_result_ = eb::HotPixelResult{};
    settings_error_.clear();
    std::string summary = "Camera closed: " + format_count(st.events_total) + " events; " +
                          format_count(frames_shown_) + " frames shown";
    if (frame_mode_ == FrameMode::Packets) {
        summary += ", " + format_count(frames_dropped_) + " packets dropped";
    }
    log(summary);
}

void StudioUi::set_ui_theme(bool dark) {
    dark_theme_ = dark;
    if (dark) {
        ImGui::StyleColorsDark();
    } else {
        ImGui::StyleColorsLight();
    }
    // Follow the UI theme unless the user picked other event colours.
    if (palette_ == Palette::Dark || palette_ == Palette::Light) {
        set_palette(dark ? Palette::Dark : Palette::Light);
    }
}

void StudioUi::set_palette(Palette p) {
    palette_ = p;
    if (p == Palette::Custom) {
        return;
    }
    const eb::EventPalette ep = p == Palette::Light      ? eb::EventPalette::Light
                                : p == Palette::CoolWarm ? eb::EventPalette::CoolWarm
                                : p == Palette::Gray     ? eb::EventPalette::Gray
                                                         : eb::EventPalette::Dark;
    const auto c = eb::palette_colors(ep);
    to_float3(c.background, bg_rgb_);
    to_float3(c.on, on_rgb_);
    to_float3(c.off, off_rgb_);
    frame_dirty_ = true;
}

void StudioUi::set_paused(bool paused) {
    if (player_ && !paused) {
        if (player_->at_end()) {
            player_->restart();
        }
        play_started_ = ImGui::GetTime();
        played_us_.reset();
    }
    paused_ = paused;
    next_frame_time_ = 0.0; // on resume, show a fresh frame right away
}

void StudioUi::set_frame_mode(FrameMode mode) {
    frame_mode_ = mode;
    camera_.set_slicing_enabled(mode == FrameMode::Packets);
    apply_history_length();
    frames_dropped_  = 0;
    next_frame_time_ = 0.0;
    dropped_rate_.reset();
}

void StudioUi::apply_history_length() {
    camera_.set_history_us(frame_mode_ == FrameMode::Accumulation ? accumulation_us_ + kHistoryMarginUs : 0);
}

// ---------------------------------------------------------------------------------------------
// Layout
// ---------------------------------------------------------------------------------------------

void StudioUi::draw() {
    const ImGuiIO &io = ImGui::GetIO();
    if (source_open() && !io.WantTextInput && ImGui::IsKeyPressed(ImGui::GetKeyIndex(ImGuiKey_Space), false)) {
        set_paused(!paused_);
    }
    if (!io.WantTextInput && !dragging_ && ImGui::IsKeyPressed(ImGui::GetKeyIndex(ImGuiKey_Escape), false)) {
        tool_ = ImageTool::None; // leave the window / mask tool
    }

    draw_menu_bar();

    // One borderless host window fills everything below the menu bar.
    const ImGuiViewport *vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, 0.0f)); // first: popped last
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(4.0f, 4.0f));
    const ImGuiWindowFlags host_flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus;
    ImGui::Begin("##host", nullptr, host_flags);
    ImGui::PopStyleVar(3); // keep ItemSpacing = 0 for the panel layout below

    const ImVec2 avail          = ImGui::GetContentRegionAvail();
    const float status_height   = ImGui::GetFrameHeight();
    const float content_height  = std::max(0.0f, avail.y - status_height);
    bottom_panel_height_        = std::clamp(bottom_panel_height_, kMinPanelSize,
                                             std::max(kMinPanelSize, content_height - kSplitterThickness - kMinPanelSize));
    side_panel_width_           = std::clamp(side_panel_width_, kMinPanelSize,
                                             std::max(kMinPanelSize, avail.x - kSplitterThickness - kMinPanelSize));
    const float top_height      = std::max(kMinPanelSize, content_height - kSplitterThickness - bottom_panel_height_);
    const float main_view_width = std::max(kMinPanelSize, avail.x - kSplitterThickness - side_panel_width_);

    // Top row: main view | splitter | side panel.
    // A recording has its playback bar under the main view.
    const float bar_height = player_ ? std::min(playback_bar_height(), top_height * 0.5f) : 0.0f;
    ImGui::BeginGroup();
    draw_main_view(main_view_width, top_height - bar_height);
    if (player_) {
        draw_playback_bar(main_view_width, bar_height);
    }
    ImGui::EndGroup();
    ImGui::SameLine();
    splitter("##split_side", true, top_height, -1.0f, side_panel_width_, avail.x - kSplitterThickness - kMinPanelSize);
    ImGui::SameLine();
    draw_side_panel(side_panel_width_, top_height);

    // Splitter, then the bottom panel across the full width.
    splitter("##split_bottom", false, avail.x, -1.0f, bottom_panel_height_,
             content_height - kSplitterThickness - kMinPanelSize);
    draw_bottom_panel(avail.x, bottom_panel_height_);

    ImGui::PopStyleVar(); // ItemSpacing
    draw_status_bar();
    ImGui::End();

    if (show_imgui_demo_) {
        ImGui::ShowDemoWindow(&show_imgui_demo_);
    }
}

void StudioUi::draw_menu_bar() {
    if (!ImGui::BeginMainMenuBar()) {
        return;
    }
    if (ImGui::BeginMenu("File")) {
        if (ImGui::MenuItem("Quit", "Ctrl+Q")) { // the shortcut itself is handled in main.cpp
            quit_requested_ = true;
        }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("View")) {
        if (ImGui::MenuItem("Dark theme", nullptr, dark_theme_)) {
            set_ui_theme(true);
        }
        if (ImGui::MenuItem("Light theme", nullptr, !dark_theme_)) {
            set_ui_theme(false);
        }
        ImGui::Separator();
        ImGui::MenuItem("ImGui demo window", nullptr, &show_imgui_demo_);
        ImGui::EndMenu();
    }
    ImGui::EndMainMenuBar();
}

void StudioUi::draw_main_view(float width, float height) {
    hover_x_ = hover_y_ = -1;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(4.0f, 4.0f));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(bg_rgb_[0], bg_rgb_[1], bg_rgb_[2], 1.0f));
    // NoScrollWithMouse: the mouse wheel zooms instead of scrolling.
    ImGui::BeginChild("##main_view", ImVec2(width, height), true,
                      ImGuiWindowFlags_HorizontalScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleColor();

    if (!source_open()) {
        centered_text_disabled("No source open: pick a camera or a recording in the side panel");
    } else if (!have_frame_) {
        centered_text_disabled("Waiting for events...");
    } else if (is_3d(view_mode_)) {
        draw_3d_view();
    } else if (texture_.valid()) {
        draw_image_view();
    }
    if (source_open()) {
        draw_view_banners();
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();
}

void StudioUi::draw_image_view() {
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float w = static_cast<float>(texture_.width()), h = static_cast<float>(texture_.height());
    float z = zoom_fit_ ? std::max(0.01f, std::min(avail.x / w, avail.y / h)) : zoom_;
    shown_zoom_      = z;
    const ImVec2 disp(w * z, h * z);
    const ImVec2 pos = ImGui::GetCursorPos();
    ImGui::SetCursorPos(ImVec2(pos.x + std::max(0.0f, (avail.x - disp.x) * 0.5f),
                               pos.y + std::max(0.0f, (avail.y - disp.y) * 0.5f)));
    // An invisible button takes the mouse (both buttons) so the window and mask tools can drag.
    ImGui::InvisibleButton("##image", disp, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    const ImVec2 origin = ImGui::GetItemRectMin();
    ImDrawList *dl      = ImGui::GetWindowDrawList();
    dl->AddImage(texture_.imgui_id(), origin, ImVec2(origin.x + disp.x, origin.y + disp.y));

    if (ImGui::IsItemHovered() || dragging_) {
        const ImVec2 m = ImGui::GetIO().MousePos;
        hover_x_       = std::clamp(static_cast<int>((m.x - origin.x) / z), 0, texture_.width() - 1);
        hover_y_       = std::clamp(static_cast<int>((m.y - origin.y) / z), 0, texture_.height() - 1);
    }
    const float wheel = ImGui::GetIO().MouseWheel;
    if (ImGui::IsWindowHovered() && wheel != 0.0f) {
        zoom_fit_ = false;
        zoom_     = std::clamp(z * std::pow(1.2f, wheel), kMinZoom, kMaxZoom);
    }
    handle_image_tools(origin, z);
    draw_image_overlays(origin, z);
}

void StudioUi::draw_side_panel(float width, float height) {
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f, 8.0f));
    ImGui::BeginChild("##side_panel", ImVec2(width, height), true);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8.0f, 4.0f));

    // Scrolling sections, then a footer that stays visible (reset button, last error).
    const float footer_height = ImGui::GetFrameHeightWithSpacing() * (settings_error_.empty() ? 1.0f : 3.5f) + 8.0f;
    ImGui::BeginChild("##side_scroll", ImVec2(0, std::max(kMinPanelSize, ImGui::GetContentRegionAvail().y - footer_height)));
    const bool open = camera_.is_open() && camera_.settings() != nullptr;
    if (ImGui::CollapsingHeader("Source", ImGuiTreeNodeFlags_DefaultOpen)) {
        draw_source_section();
        if (open) {
            draw_stream_section();
        }
    }
    if (open && ImGui::CollapsingHeader("Record", ImGuiTreeNodeFlags_DefaultOpen)) {
        draw_record_section();
    }
    if (ImGui::CollapsingHeader("Recordings", player_ || !open ? ImGuiTreeNodeFlags_DefaultOpen : 0)) {
        draw_files_section();
    }
    if ((player_ || exporting()) && ImGui::CollapsingHeader("Export", ImGuiTreeNodeFlags_DefaultOpen)) {
        draw_export_section();
    }
    if (ImGui::CollapsingHeader("View mode", ImGuiTreeNodeFlags_DefaultOpen)) {
        draw_view_section();
    }
    if (ImGui::CollapsingHeader("Frames", ImGuiTreeNodeFlags_DefaultOpen)) {
        draw_frames_section();
    }
    if (ImGui::CollapsingHeader("Display", ImGuiTreeNodeFlags_DefaultOpen)) {
        draw_display_section();
    }
    if (open) {
        if (ImGui::CollapsingHeader("Biases")) {
            draw_biases_section();
        }
        if (ImGui::CollapsingHeader("ROI / RONI and pixel mask")) {
            draw_region_section();
        }
        if (ImGui::CollapsingHeader("Hot pixels")) {
            draw_hot_pixel_section();
        }
        if (ImGui::CollapsingHeader("Event rate control (ERC)")) {
            draw_erc_section();
        }
        if (ImGui::CollapsingHeader("Sync")) {
            draw_sync_section();
        }
        if (ImGui::CollapsingHeader("Camera state (JSON)")) {
            draw_camera_state_section();
        }
    }
    if (player_) {
        if (ImGui::CollapsingHeader("File info", ImGuiTreeNodeFlags_DefaultOpen)) {
            draw_file_info_section();
        }
    } else if (ImGui::CollapsingHeader("Camera info")) {
        draw_camera_info_section();
    }
    ImGui::EndChild();
    ImGui::Separator();
    ImGui::Spacing();
    draw_reset_footer();

    ImGui::PopStyleVar();
    ImGui::EndChild();
    ImGui::PopStyleVar();
}

void StudioUi::draw_source_section() {
    const bool open = camera_.is_open();

    ImGui::BeginDisabled(open);
    const std::string preview =
        sources_.empty() ? "(no camera found)"
                         : sources_[selected_source_].type + ": " + sources_[selected_source_].serial;
    ImGui::SetNextItemWidth(-ImGui::CalcTextSize("Refresh").x - ImGui::GetStyle().FramePadding.x * 2 - 8.0f);
    if (ImGui::BeginCombo("##camera", preview.c_str())) {
        for (int i = 0; i < static_cast<int>(sources_.size()); ++i) {
            const std::string label = sources_[i].type + ": " + sources_[i].serial;
            if (ImGui::Selectable(label.c_str(), i == selected_source_)) {
                selected_source_ = i;
            }
        }
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    if (ImGui::Button("Refresh")) {
        refresh_sources();
    }
    ImGui::EndDisabled();

    if (!open) {
        ImGui::BeginDisabled(sources_.empty());
        if (ImGui::Button("Open camera", ImVec2(-1, 0))) {
            open_camera(sources_[selected_source_].serial);
        }
        ImGui::EndDisabled();
    } else {
        if (ImGui::Button("Close camera", ImVec2(-1, 0))) {
            close_camera();
        }
    }

    if (!source_error_.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, kErrorColour);
        ImGui::TextWrapped("%s", source_error_.c_str());
        ImGui::PopStyleColor();
    } else if (open) {
        ImGui::PushStyleColor(ImGuiCol_Text, kOkColour);
        ImGui::TextWrapped("Streaming from %s", camera_.info().serial.c_str());
        ImGui::PopStyleColor();
    }
}

void StudioUi::draw_packet_settings() {
    using Mode = eb::SliceSettings::Mode;
    eb::SliceSettings s = slice_settings_;

    int mode = static_cast<int>(s.mode);
    ImGui::RadioButton("By time", &mode, static_cast<int>(Mode::ByTime));
    ImGui::SameLine();
    ImGui::RadioButton("By count", &mode, static_cast<int>(Mode::ByCount));
    ImGui::SameLine();
    ImGui::RadioButton("Mixed", &mode, static_cast<int>(Mode::Mixed));
    s.mode = static_cast<Mode>(mode);
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Mixed: a packet ends after the time OR the event count, whichever comes first.");
    }

    const float input_width = ImGui::GetContentRegionAvail().x * 0.55f;
    if (s.mode != Mode::ByCount) {
        long long us              = s.duration_us;
        const long long step      = 1000;
        const long long step_fast = 10000;
        ImGui::SetNextItemWidth(input_width);
        if (ImGui::InputScalar("time (us)", ImGuiDataType_S64, &us, &step, &step_fast)) {
            s.duration_us = us;
        }
        const std::pair<const char *, long long> presets[] = {
            {"1 ms", 1000}, {"10 ms", 10000}, {"33 ms", 33000}, {"100 ms", 100000}, {"1 s", 1000000}};
        for (const auto &[label, value] : presets) {
            if (ImGui::SmallButton(label)) {
                s.duration_us = value;
            }
            ImGui::SameLine();
        }
        ImGui::NewLine();
    }
    if (s.mode != Mode::ByTime) {
        unsigned long long n            = s.count;
        const unsigned long long step      = 1000;
        const unsigned long long step_fast = 10000;
        ImGui::SetNextItemWidth(input_width);
        if (ImGui::InputScalar(s.mode == Mode::Mixed ? "max events" : "events", ImGuiDataType_U64, &n, &step,
                               &step_fast)) {
            s.count = static_cast<std::size_t>(n);
        }
        const std::pair<const char *, unsigned long long> presets[] = {
            {"1k", 1000}, {"10k", 10000}, {"100k", 100000}, {"1M", 1000000}};
        for (const auto &[label, value] : presets) {
            if (ImGui::SmallButton(label)) {
                s.count = value;
            }
            ImGui::SameLine();
        }
        ImGui::NewLine();
    }

    s = s.clamped();
    if (s != slice_settings_) {
        slice_settings_ = s;
        camera_.set_slice_settings(s);
    }

}

void StudioUi::draw_accumulation_settings() {
    const float input_width = ImGui::GetContentRegionAvail().x * 0.55f;

    long long us              = accumulation_us_;
    const long long step      = 1000;
    const long long step_fast = 10000;
    ImGui::SetNextItemWidth(input_width);
    if (ImGui::InputScalar("accumulation (us)", ImGuiDataType_S64, &us, &step, &step_fast)) {
        accumulation_us_ = us;
    }
    const std::pair<const char *, long long> acc_presets[] = {
        {"1 ms", 1000}, {"10 ms", 10000}, {"20 ms", 20000}, {"50 ms", 50000}, {"100 ms", 100000}, {"1 s", 1000000}};
    for (const auto &[label, value] : acc_presets) {
        if (ImGui::SmallButton(label)) {
            accumulation_us_ = value;
        }
        ImGui::SameLine();
    }
    ImGui::NewLine();
    accumulation_us_ = std::clamp(accumulation_us_, kMinAccumulationUs, kMaxAccumulationUs);
    apply_history_length(); // cheap; keeps the history long enough for the current setting

    ImGui::SetNextItemWidth(input_width);
    ImGui::SliderInt("fps", &accumulation_fps_, kMinFps, kMaxFps, "%d", ImGuiSliderFlags_AlwaysClamp);
    const int fps_presets[] = {10, 25, 30, 60};
    for (int f : fps_presets) {
        char label[8];
        std::snprintf(label, sizeof(label), "%d", f);
        ImGui::PushID(f);
        if (ImGui::SmallButton(label)) {
            accumulation_fps_ = f;
        }
        ImGui::PopID();
        ImGui::SameLine();
    }
    ImGui::NewLine();

    // What the combination means.
    const double period_us = 1e6 / accumulation_fps_ * (player_ ? playback_speed_ : 1.0); // in event time
    const double ratio     = static_cast<double>(accumulation_us_) / period_us;
    if (ratio < 0.99) {
        ImGui::TextWrapped("Gaps: frames are %s apart, each shows %s, so about %.0f%% of events are shown.",
                           format_duration_us(static_cast<long long>(period_us)).c_str(),
                           format_duration_us(accumulation_us_).c_str(), ratio * 100.0);
    } else if (ratio > 1.01) {
        ImGui::TextWrapped("Overlap: frames are %s apart, each shows %s, so each event appears in about %.1f frames.",
                           format_duration_us(static_cast<long long>(period_us)).c_str(),
                           format_duration_us(accumulation_us_).c_str(), ratio);
    } else {
        ImGui::TextWrapped("Every event is shown in exactly one frame.");
    }
    const float ui_fps = ImGui::GetIO().Framerate;
    if (accumulation_fps_ > ui_fps * 1.05f) {
        ImGui::PushStyleColor(ImGuiCol_Text, kWarnColour);
        ImGui::TextWrapped("The display refreshes at %.0f fps, so at most that many frames are shown.", ui_fps);
        ImGui::PopStyleColor();
    }
}

void StudioUi::draw_frames_section() {
    int mode = static_cast<int>(frame_mode_);
    bool changed = ImGui::RadioButton("Packets", &mode, static_cast<int>(FrameMode::Packets));
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Cut the stream into consecutive packets; each packet is one frame.\n"
                          "Live: shown as soon as it is complete; packets that arrive faster than\n"
                          "the display refresh are dropped. Recordings: shown at the frame rate\n"
                          "set in the playback bar; none is dropped.");
    }
    ImGui::SameLine();
    changed |= ImGui::RadioButton("Accumulation + fps", &mode, static_cast<int>(FrameMode::Accumulation));
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Like Metavision Studio: at the chosen fps, show the events of the last\n"
                          "accumulation time. Shorter than 1/fps leaves gaps; longer overlaps (trails).");
    }
    if (changed) {
        set_frame_mode(static_cast<FrameMode>(mode));
    }
    ImGui::Separator();

    if (frame_mode_ == FrameMode::Packets) {
        ImGui::TextDisabled("Packet size (one packet = one frame):");
        draw_packet_settings();
    } else {
        draw_accumulation_settings();
    }

    if (have_frame_) {
        ImGui::TextDisabled("Shown frame: %s, %s events", format_duration_us(shown_.duration()).c_str(),
                            format_count(shown_.size()).c_str());
    }
}

void StudioUi::draw_display_section() {
    ImGui::BeginDisabled(!source_open());
    if (ImGui::Button(paused_ ? "Resume (Space)" : "Pause (Space)", ImVec2(-1, 0))) {
        set_paused(!paused_);
    }
    ImGui::EndDisabled();

    // Event colours.
    const char *palette_names[] = {"Dark", "Light", "Cool/warm", "Gray", "Custom"};
    int p                       = static_cast<int>(palette_);
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.55f);
    if (ImGui::Combo("colours", &p, palette_names, IM_ARRAYSIZE(palette_names))) {
        set_palette(static_cast<Palette>(p));
    }
    const ImGuiColorEditFlags flags = ImGuiColorEditFlags_NoInputs;
    bool edited                     = false;
    edited |= ImGui::ColorEdit3("ON", on_rgb_, flags);
    ImGui::SameLine();
    edited |= ImGui::ColorEdit3("OFF", off_rgb_, flags);
    ImGui::SameLine();
    edited |= ImGui::ColorEdit3("background", bg_rgb_, flags);
    if (edited) {
        palette_     = Palette::Custom;
        frame_dirty_ = true;
    }

    if (is_3d(view_mode_)) {
        return; // the rest is image zoom; the 3D views have their own controls
    }
    // Zoom.
    ImGui::Checkbox("Fit to view", &zoom_fit_);
    ImGui::SameLine();
    const std::pair<const char *, float> zoom_presets[] = {{"1x", 1.0f}, {"2x", 2.0f}, {"4x", 4.0f}};
    for (const auto &[label, z] : zoom_presets) {
        if (ImGui::SmallButton(label)) {
            zoom_fit_ = false;
            zoom_     = z;
        }
        ImGui::SameLine();
    }
    ImGui::NewLine();
    ImGui::BeginDisabled(zoom_fit_);
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.55f);
    ImGui::SliderFloat("zoom", &zoom_, kMinZoom, kMaxZoom, "%.2fx", ImGuiSliderFlags_Logarithmic);
    ImGui::EndDisabled();
    ImGui::TextDisabled("Mouse wheel over the image zooms.");
}

void StudioUi::draw_camera_info_section() {
    if (!camera_.is_open()) {
        ImGui::TextDisabled("Open a camera to see its details.");
        return;
    }
    const auto &info = camera_.info();
    if (ImGui::BeginTable("##info", 2, ImGuiTableFlags_SizingStretchProp)) {
        info_row("Sensor", info.sensor_name + (info.sensor_version.empty() ? "" : " (" + info.sensor_version + ")"));
        info_row("Serial", info.serial);
        info_row("Resolution", std::to_string(info.width) + " x " + std::to_string(info.height));
        info_row("Event format", info.event_format);
        char link[32] = "-";
        if (info.link_frequency_hz) {
            std::snprintf(link, sizeof(link), "%.0f MHz", static_cast<double>(*info.link_frequency_hz) / 1e6);
        }
        info_row("Link frequency", link);
        info_row("Driver", info.integrator);
        info_row("Bus", info.connection);
        info_row("Sensor subdev", info.sensor_subdev);
        info_row("Plugin", info.plugin_name);
        ImGui::EndTable();
    }
    ImGui::Spacing();
    ImGui::TextUnformatted("Facilities");
    if (ImGui::BeginTable("##facilities", 2, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg)) {
        for (const auto &[name, present] : info.facilities) {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::TextUnformatted(name.c_str());
            ImGui::TableSetColumnIndex(1);
            if (present) {
                ImGui::TextColored(kOkColour, "yes");
            } else {
                ImGui::TextDisabled("no");
            }
        }
        ImGui::EndTable();
    }
}

void StudioUi::draw_bottom_panel(float width, float height) {
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f, 8.0f));
    ImGui::BeginChild("##bottom_panel", ImVec2(width, height), true);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8.0f, 4.0f));
    if (ImGui::BeginTabBar("##bottom_tabs")) {
        if (ImGui::BeginTabItem("Log")) {
            ImGui::BeginChild("##log_scroll", ImVec2(0, 0), false, ImGuiWindowFlags_HorizontalScrollbar);
            for (const auto &line : log_lines_) {
                ImGui::TextUnformatted(line.c_str());
            }
            if (log_scroll_to_bottom_) {
                ImGui::SetScrollHereY(1.0f);
                log_scroll_to_bottom_ = false;
            }
            ImGui::EndChild();
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    ImGui::PopStyleVar();
    ImGui::EndChild();
    ImGui::PopStyleVar();
}

void StudioUi::draw_status_bar() {
    const double now = ImGui::GetTime();
    ImGui::AlignTextToFramePadding();
    ImGui::Text(" ");
    ImGui::SameLine();
    if (player_) {
        if (paused_) {
            ImGui::TextColored(kWarnColour, player_->at_end() ? "END" : "PAUSED");
        } else {
            ImGui::TextColored(kOkColour, "PLAYING");
        }
        ImGui::SameLine();
        const double span = static_cast<double>(shown_.duration()) / 1e6;
        ImGui::Text("  %s  |  event rate %s  |  shown %.1f fps", player_->info().path.filename().c_str(),
                    format_rate(span > 0.0 ? static_cast<double>(shown_.size()) / span : 0.0).c_str(),
                    shown_rate_.rate(now));
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Event rate of the frame on screen.");
        }
    } else if (!camera_.is_open()) {
        ImGui::TextDisabled("No source");
    } else {
        const auto st = camera_.stats();
        if (paused_) {
            ImGui::TextColored(kWarnColour, "PAUSED");
        } else {
            ImGui::TextColored(kOkColour, "LIVE");
        }
        ImGui::SameLine();
        ImGui::Text("  %s  |  event rate %s  |  shown %.1f fps", camera_.info().serial.c_str(),
                    format_rate(st.event_rate).c_str(), shown_rate_.rate(now));
        ImGui::SameLine();
        if (frame_mode_ == FrameMode::Packets) {
            ImGui::Text("  |  dropped packets %s (%.0f/s)", format_count(frames_dropped_).c_str(),
                        dropped_rate_.rate(now));
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("Packets that arrived but were never shown, because packets arrive\n"
                                  "faster than the display refresh (normal for short packets).\n"
                                  "Not counted while paused.");
            }
        } else {
            ImGui::Text("  |  last %s every %s", format_duration_us(accumulation_us_).c_str(),
                        format_duration_us(1'000'000 / accumulation_fps_).c_str());
        }
        if (camera_.is_recording()) {
            ImGui::SameLine();
            ImGui::TextColored(kErrorColour, "  |  REC %s", format_bytes(recording_.bytes).c_str());
        }
    }
    if (exporting()) {
        ImGui::SameLine();
        if (export_job_->progress() >= 0.0f) {
            ImGui::TextColored(kWarnColour, "  |  Exporting %.0f%%", export_job_->progress() * 100.0f);
        } else {
            ImGui::TextColored(kWarnColour, "  |  Exporting %s", format_bytes(export_job_->bytes()).c_str());
        }
    }
    ImGui::SameLine();
    ImGui::TextDisabled("  |  UI %.0f fps", ImGui::GetIO().Framerate);
    if (source_open() && texture_.valid() && !is_3d(view_mode_)) {
        ImGui::SameLine();
        ImGui::TextDisabled("  |  zoom %.2fx", shown_zoom_);
    }
    if (hover_x_ >= 0) {
        ImGui::SameLine();
        ImGui::TextDisabled("  |  pixel (%d, %d)", hover_x_, hover_y_);
    }
}

} // namespace eb_pi_studio
