// View modes: time surface, 3D point set and voxel grid (the event frame is in studio_ui.cpp).
#include "studio_ui.h"

#include <algorithm>
#include <cmath>
#include <tuple>
#include <utility>
#include <vector>

#include "ui_common.h"

namespace eb_pi_studio {
namespace {

constexpr int kMaxTextureSize        = 4096;
/// Most cubes drawn; enough for a busy scene, still smooth on the Pi's GPU.
constexpr std::size_t kMaxVoxelsDrawn = 60'000;

eb::Rgba to_rgba(const float c[3]) {
    const auto u8 = [](float v) { return static_cast<std::uint8_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); };
    return {u8(c[0]), u8(c[1]), u8(c[2]), 255};
}

} // namespace

// ---------------------------------------------------------------------------------------------
// Data
// ---------------------------------------------------------------------------------------------

void StudioUi::set_view_mode(ViewMode mode) {
    if (mode == view_mode_) {
        return;
    }
    view_mode_ = mode;
    tool_      = ImageTool::None; // the window and mask tools work on the image only
    dragging_ = rotating_ = panning_ = false;
    frame_dirty_                     = true;
}

void StudioUi::rebuild_scene() {
    const auto &info = camera_.info();
    if (view_mode_ == ViewMode::Points3D) {
        points_.build(shown_, info.width, info.height, static_cast<std::size_t>(max_points_k_) * 1000);
        scene_.set_points(points_.points, info.width, info.height);
        return;
    }
    voxels_.build(shown_, info.width, info.height, voxel_settings_, kMaxVoxelsDrawn);
    const eb::Rgba on = to_rgba(on_rgb_), off = to_rgba(off_rgb_);
    const auto &lut   = eb::colormap_lut(eb::Colormap::Turbo);
    // Log scale: a few very active cells would otherwise make all others look the same.
    const float scale = 255.0f / std::log1p(static_cast<float>(std::max(1u, voxels_.max_count())));
    std::vector<VoxelInstance> cubes;
    cubes.reserve(voxels_.voxels().size());
    for (const auto &v : voxels_.voxels()) {
        eb::Rgba c = v.on >= v.off ? on : off;
        if (voxel_by_count_) {
            c = lut[static_cast<std::size_t>(std::min(255.0f, std::log1p(static_cast<float>(v.count())) * scale))];
        }
        cubes.push_back({v.x, v.y, v.t, 0, c});
    }
    scene_.set_voxels(cubes, info.width, info.height, voxels_.settings().cell_px, voxels_.settings().time_bins);
}

// ---------------------------------------------------------------------------------------------
// Side panel
// ---------------------------------------------------------------------------------------------

void StudioUi::draw_view_section() {
    int mode = static_cast<int>(view_mode_);
    ImGui::RadioButton("Event frame", &mode, static_cast<int>(ViewMode::EventFrame));
    ImGui::SameLine();
    ImGui::RadioButton("Time surface", &mode, static_cast<int>(ViewMode::TimeSurface));
    ImGui::RadioButton("3D points", &mode, static_cast<int>(ViewMode::Points3D));
    ImGui::SameLine();
    ImGui::RadioButton("Voxel grid", &mode, static_cast<int>(ViewMode::Voxels));
    set_view_mode(static_cast<ViewMode>(mode));
    if (view_mode_ == ViewMode::EventFrame) {
        return;
    }
    const float input_width = ImGui::GetContentRegionAvail().x * 0.55f;

    ImGui::Separator();
    if (view_mode_ == ViewMode::TimeSurface) {
        const char *names[] = {"Jet", "Turbo", "Inferno", "Gray"};
        int map             = static_cast<int>(surface_map_);
        ImGui::SetNextItemWidth(input_width);
        if (ImGui::Combo("colour map", &map, names, IM_ARRAYSIZE(names))) {
            surface_map_ = static_cast<eb::Colormap>(map);
            frame_dirty_ = true;
        }
        ImGui::TextDisabled("Top colour: end of the frame.\nBottom: its start, or no event.");
        return;
    }

    if (view_mode_ == ViewMode::Points3D) {
        ImGui::SetNextItemWidth(input_width);
        ImGui::SliderFloat("point size", &point_size_, 1.0f, 8.0f, "%.0f px", ImGuiSliderFlags_AlwaysClamp);
        ImGui::SetNextItemWidth(input_width);
        if (ImGui::SliderInt("max points", &max_points_k_, 100, 2000, "%dk", ImGuiSliderFlags_AlwaysClamp)) {
            frame_dirty_ = true;
        }
        item_tooltip("With more events than this in the frame, an evenly spread sample is drawn.");
    } else {
        ImGui::SetNextItemWidth(input_width);
        bool changed = ImGui::SliderInt("pixel bin size", &voxel_settings_.cell_px, eb::VoxelSettings::kMinCell,
                                        eb::VoxelSettings::kMaxCell, "%d px", ImGuiSliderFlags_AlwaysClamp);
        item_tooltip("Binning in x and y: each cube covers this many pixels in width and in height.");
        // The slider shows the number of bins and the resulting size, e.g. "16 x 2.1 ms".
        std::string bins_format = "%d";
        if (have_frame_ && shown_.duration() > 0) {
            bins_format += " x " + format_duration_us(shown_.duration() / voxel_settings_.time_bins);
        }
        ImGui::SetNextItemWidth(input_width);
        changed |= ImGui::SliderInt("time bins", &voxel_settings_.time_bins, eb::VoxelSettings::kMinBins,
                                    eb::VoxelSettings::kMaxBins, bins_format.c_str(), ImGuiSliderFlags_AlwaysClamp);
        item_tooltip("Binning in time: the frame is split into this many equal steps.\n"
                     "Shown as number of bins x duration of each. Each cube covers one bin.");
        ImGui::SetNextItemWidth(input_width);
        changed |= ImGui::SliderInt("min events", &voxel_settings_.min_events, 1, 200, "%d",
                                    ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp);
        item_tooltip("Draw only cells with at least this many events. Raise it until the\n"
                     "background noise disappears and only moving objects remain.");
        int by_count = voxel_by_count_ ? 1 : 0;
        ImGui::TextUnformatted("Colour by");
        ImGui::SameLine();
        changed |= ImGui::RadioButton("polarity", &by_count, 0);
        item_tooltip("ON or OFF colour, whichever has more events in the cell.");
        ImGui::SameLine();
        changed |= ImGui::RadioButton("count", &by_count, 1);
        item_tooltip("Blue: few events. Red: as many as the fullest cell (log scale).");
        voxel_by_count_ = by_count == 1;
        frame_dirty_    = frame_dirty_ || changed;
    }

    using Preset = eb::OrbitCamera::Preset;
    for (const auto &[label, preset, tip] :
         {std::tuple<const char *, Preset, const char *>{"3/4", Preset::Default, "Three-quarter view"},
          {"Front", Preset::Front, "x and y, like the event frame"},
          {"Side", Preset::Side, "Time to the right, y up"},
          {"Top", Preset::Top, "x to the right, time downwards (newest at the bottom)"}}) {
        if (ImGui::Button(label)) {
            orbit_.set_preset(preset);
        }
        item_tooltip(tip);
        ImGui::SameLine();
    }
    ImGui::NewLine();
    ImGui::TextDisabled("Drag: rotate. Right-drag: pan. Wheel: zoom.\nDouble-click: reset the view.");
}

// ---------------------------------------------------------------------------------------------
// 3D view
// ---------------------------------------------------------------------------------------------

void StudioUi::draw_3d_view() {
    const ImGuiIO &io  = ImGui::GetIO();
    const ImVec2 size  = ImGui::GetContentRegionAvail();
    if (size.x < 8.0f || size.y < 8.0f) {
        return;
    }
    ImGui::InvisibleButton("##scene", size, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    const ImVec2 origin = ImGui::GetItemRectMin();

    // Mouse.
    if (ImGui::IsItemHovered()) {
        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
            orbit_.set_preset(eb::OrbitCamera::Preset::Default);
        }
        rotating_ = rotating_ || ImGui::IsMouseClicked(ImGuiMouseButton_Left);
        panning_  = panning_ || ImGui::IsMouseClicked(ImGuiMouseButton_Right);
        if (io.MouseWheel != 0.0f) {
            orbit_.zoom(io.MouseWheel);
        }
    }
    rotating_ = rotating_ && ImGui::IsMouseDown(ImGuiMouseButton_Left);
    panning_  = panning_ && ImGui::IsMouseDown(ImGuiMouseButton_Right);
    if (rotating_) {
        orbit_.orbit(io.MouseDelta.x / size.y, io.MouseDelta.y / size.y);
    } else if (panning_) {
        orbit_.pan(io.MouseDelta.x / size.y, io.MouseDelta.y / size.y);
    }

    // Scene.
    const float brightness = 0.3f * bg_rgb_[0] + 0.59f * bg_rgb_[1] + 0.11f * bg_rgb_[2];
    const auto line        = static_cast<std::uint8_t>(brightness > 0.5f ? 90 : 150);
    Scene3D::View view;
    view.width           = std::clamp(static_cast<int>(size.x * io.DisplayFramebufferScale.x), 1, kMaxTextureSize);
    view.height          = std::clamp(static_cast<int>(size.y * io.DisplayFramebufferScale.y), 1, kMaxTextureSize);
    view.view_projection = orbit_.view_projection(size.x / size.y);
    view.background      = to_rgba(bg_rgb_);
    view.on              = to_rgba(on_rgb_);
    view.off             = to_rgba(off_rgb_);
    view.outline         = {line, line, line, 255};
    view.point_size      = point_size_;
    ImDrawList *dl       = ImGui::GetWindowDrawList();
    if (!scene_.render(view)) {
        dl->AddText(ImVec2(origin.x + 8, origin.y + 60), ImGui::GetColorU32(kErrorColour), scene_.error().c_str());
        return;
    }
    const ImVec2 corner(origin.x + size.x, origin.y + size.y);
    dl->AddImage(scene_.imgui_id(), origin, corner, ImVec2(0, 1), ImVec2(1, 0)); // GL rows run bottom to top

    // Axis labels, at the bottom edges of the volume.
    const auto &info     = camera_.info();
    const eb::Vec3 h     = scene_.half_size();
    const ImU32 text     = brightness > 0.5f ? IM_COL32(40, 40, 40, 255) : IM_COL32(210, 210, 210, 255);
    const long long span = shown_.duration();
    const auto label     = [&](const eb::Vec3 &p, const std::string &s) {
        float x = 0.0f, y = 0.0f;
        if (eb::project(view.view_projection, p, x, y)) {
            const ImVec2 ts = ImGui::CalcTextSize(s.c_str());
            dl->AddText(ImVec2(origin.x + x * size.x - ts.x * 0.5f, origin.y + y * size.y - ts.y * 0.5f), text, s.c_str());
        }
    };
    constexpr float kGap = 0.07f;
    label({0, -h[1] - 2 * kGap, h[2]}, "x: 0.." + std::to_string(info.width - 1));
    // y: next to whichever upright edge is leftmost on screen, so it never covers the events.
    float left = 1e9f, left_y = 0.0f;
    for (const float ex : {-h[0], h[0]}) {
        for (const float ez : {-h[2], h[2]}) {
            float x = 0.0f, y = 0.0f;
            if (eb::project(view.view_projection, {ex, 0, ez}, x, y) && x < left) {
                left   = x;
                left_y = y;
            }
        }
    }
    if (left < 1.0f) {
        dl->AddText(ImVec2(origin.x + left * size.x - 16.0f, origin.y + left_y * size.y), text, "y");
    }
    label({-h[0] - kGap, -h[1] - kGap, -h[2]}, "-" + format_duration_us(span));
    label({-h[0] - kGap, -h[1] - kGap, h[2]}, "newest");

    // What is drawn, with a warning if it is not everything.
    std::string status, warning;
    if (view_mode_ == ViewMode::Points3D) {
        status = format_count(points_.total) + " events in " + format_duration_us(span);
        if (points_.stride > 1) {
            warning = "SUBSAMPLED: showing " + format_count(points_.points.size()) + " points, about 1 in " +
                      std::to_string(points_.stride);
        }
    } else {
        const auto &s = voxels_.settings();
        status        = format_count(voxels_.occupied()) + " cells, fullest " + format_count(voxels_.max_count()) +
                 " events; cell " + std::to_string(s.cell_px) + " x " + std::to_string(s.cell_px) + " px x " +
                 format_duration_us(span / s.time_bins);
        if (voxels_.voxels().size() < voxels_.occupied()) {
            warning = "Showing the " + format_count(voxels_.voxels().size()) + " fullest cells";
        }
        if (voxels_.stride() > 1) {
            warning += (warning.empty() ? "" : "; ") + std::string("SUBSAMPLED: counting about 1 event in ") +
                       std::to_string(voxels_.stride());
        }
    }
    const float row = ImGui::GetTextLineHeightWithSpacing();
    dl->AddText(ImVec2(origin.x + 8, corner.y - row), text, status.c_str());
    if (!warning.empty()) {
        dl->AddText(ImVec2(origin.x + 8, corner.y - 2 * row), ImGui::GetColorU32(kWarnColour), warning.c_str());
    }
}

} // namespace eb_pi_studio
