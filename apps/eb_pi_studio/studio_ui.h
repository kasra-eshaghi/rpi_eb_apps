#pragma once

#include <string>
#include <vector>

namespace eb_pi_studio {

/// Window layout and panels. Owns no OpenGL or GLFW state; call draw() once per frame
/// between ImGui::NewFrame() and ImGui::Render().
class StudioUi {
public:
    StudioUi();

    void draw();

    /// Adds a line to the log panel.
    void log(std::string line);

    /// True once the user picked File > Quit.
    bool quit_requested() const {
        return quit_requested_;
    }

private:
    void draw_menu_bar();
    void draw_main_view(float width, float height);
    void draw_side_panel(float width, float height);
    void draw_bottom_panel(float width, float height);
    void draw_status_bar();

    // Panel sizes in pixels, changed by dragging the splitters.
    float side_panel_width_    = 340.0f;
    float bottom_panel_height_ = 200.0f;

    bool dark_theme_       = true;
    bool show_imgui_demo_  = false;
    bool show_implot_demo_ = false;
    bool quit_requested_   = false;

    std::vector<std::string> log_lines_;
    bool log_scroll_to_bottom_ = false;
};

} // namespace eb_pi_studio
