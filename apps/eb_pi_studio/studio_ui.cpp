#include "studio_ui.h"

#include <algorithm>

#include <imgui.h>
#include <implot.h>

namespace eb_pi_studio {
namespace {

constexpr float kSplitterThickness = 6.0f;
constexpr float kMinPanelSize      = 80.0f;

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

} // namespace

StudioUi::StudioUi() {
    ImGui::StyleColorsDark();
    ImPlot::StyleColorsDark();
}

void StudioUi::log(std::string line) {
    log_lines_.push_back(std::move(line));
    log_scroll_to_bottom_ = true;
}

void StudioUi::draw() {
    draw_menu_bar();

    // One borderless host window fills everything below the menu bar.
    const ImGuiViewport *vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(4.0f, 4.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, 0.0f));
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
    draw_main_view(main_view_width, top_height);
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
    if (show_implot_demo_) {
        ImPlot::ShowDemoWindow(&show_implot_demo_);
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
            dark_theme_ = true;
            ImGui::StyleColorsDark();
            ImPlot::StyleColorsDark();
        }
        if (ImGui::MenuItem("Light theme", nullptr, !dark_theme_)) {
            dark_theme_ = false;
            ImGui::StyleColorsLight();
            ImPlot::StyleColorsLight();
        }
        ImGui::Separator();
        ImGui::MenuItem("ImGui demo window", nullptr, &show_imgui_demo_);
        ImGui::MenuItem("ImPlot demo window", nullptr, &show_implot_demo_);
        ImGui::EndMenu();
    }
    ImGui::EndMainMenuBar();
}

void StudioUi::draw_main_view(float width, float height) {
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f, 8.0f));
    ImGui::BeginChild("##main_view", ImVec2(width, height), true, ImGuiWindowFlags_NoScrollbar);
    const char *text   = "No source open";
    const ImVec2 size  = ImGui::CalcTextSize(text);
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    ImGui::SetCursorPos(ImVec2(std::max(0.0f, (avail.x - size.x) * 0.5f), std::max(0.0f, (avail.y - size.y) * 0.5f)));
    ImGui::TextDisabled("%s", text);
    ImGui::EndChild();
    ImGui::PopStyleVar();
}

void StudioUi::draw_side_panel(float width, float height) {
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f, 8.0f));
    ImGui::BeginChild("##side_panel", ImVec2(width, height), true);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8.0f, 4.0f));
    if (ImGui::CollapsingHeader("Source", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::TextDisabled("Camera picker comes in phase 1.");
    }
    if (ImGui::CollapsingHeader("Camera info")) {
        ImGui::TextDisabled("Comes in phase 1.");
    }
    ImGui::PopStyleVar();
    ImGui::EndChild();
    ImGui::PopStyleVar();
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
    const ImGuiIO &io = ImGui::GetIO();
    ImGui::AlignTextToFramePadding();
    ImGui::Text(" No source  |  UI %.0f fps", io.Framerate);
}

} // namespace eb_pi_studio
