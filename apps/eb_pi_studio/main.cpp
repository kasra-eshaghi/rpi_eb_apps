// eb_pi_studio: window, OpenGL ES 3 context and the frame loop. Layout lives in studio_ui.cpp.
#include <csignal>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>

#define GLFW_INCLUDE_ES3
#include <GLFW/glfw3.h>

#include <imgui.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_opengl3.h>
#include <implot.h>

#include "eb_engine/version.h"
#include "studio_ui.h"

namespace {

volatile std::sig_atomic_t g_stop_requested = 0; // set by Ctrl+C / SIGTERM

void on_stop_signal(int) {
    g_stop_requested = 1;
}

void glfw_error_callback(int error, const char *description) {
    std::fprintf(stderr, "GLFW error %d: %s\n", error, description);
}

std::string gl_string(GLenum name) {
    const auto *s = reinterpret_cast<const char *>(glGetString(name));
    return s ? s : "?";
}

} // namespace

int main(int argc, char **argv) {
    bool open_first       = false;
    const char *play_file = nullptr;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--open") == 0) {
            open_first = true;
        } else if (std::strcmp(argv[i], "--play") == 0 && i + 1 < argc) {
            play_file = argv[++i];
        } else {
            std::printf("Usage: %s [--open | --play FILE]\n"
                        "  --open        open the first camera found at startup\n"
                        "  --play FILE   play a recording (RAW, HDF5 or DAT)\n",
                        argv[0]);
            return std::strcmp(argv[i], "--help") == 0 || std::strcmp(argv[i], "-h") == 0 ? 0 : 1;
        }
    }

    // Ctrl+C in the terminal quits cleanly (camera stopped, window closed).
    std::signal(SIGINT, on_stop_signal);
    std::signal(SIGTERM, on_stop_signal);
    glfwSetErrorCallback(glfw_error_callback);
    if (!glfwInit()) {
        std::fprintf(stderr,
                     "eb_pi_studio: cannot open a window (no display?).\n"
                     "Over SSH, run `source ~/repos/psee_env.sh` first: it points windows at the Pi's monitor.\n");
        return 1;
    }

    // OpenGL ES 3.0 context (supported by the Pi 5's V3D GPU through Mesa).
    glfwWindowHint(GLFW_CLIENT_API, GLFW_OPENGL_ES_API);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 0);
    GLFWwindow *window = glfwCreateWindow(1400, 900, "eb_pi_studio", nullptr, nullptr);
    if (!window) {
        std::fprintf(stderr, "eb_pi_studio: could not create an OpenGL ES 3.0 window.\n");
        glfwTerminate();
        return 1;
    }
    glfwMakeContextCurrent(window);
    glfwSwapInterval(1); // vsync

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImPlot::CreateContext();
    ImGuiIO &io    = ImGui::GetIO();
    io.IniFilename = nullptr; // don't write imgui.ini into the working directory

    // Scale fonts and sizes for high-DPI monitors.
    float xscale = 1.0f, yscale = 1.0f;
    glfwGetWindowContentScale(window, &xscale, &yscale);
    const float scale = xscale > 0.0f ? xscale : 1.0f;
    ImFontConfig font_cfg;
    font_cfg.SizePixels = 15.0f * scale;
    io.Fonts->AddFontDefault(&font_cfg);

    // Owns GL textures and the camera: destroyed before the GL context (see the end of main).
    auto ui = std::make_unique<eb_pi_studio::StudioUi>(); // sets the theme, so scale sizes afterwards
    ImGui::GetStyle().ScaleAllSizes(scale);

    ImGui_ImplGlfw_InitForOpenGL(window, true);
    ImGui_ImplOpenGL3_Init("#version 300 es");

    // Startup info (log() also prints to the terminal).
    for (const std::string &line :
         {"eb_pi_studio, engine " + eb::engine_version() + ", OpenEB " + eb::openeb_version(),
          std::string("Dear ImGui ") + IMGUI_VERSION + ", ImPlot " + IMPLOT_VERSION + ", GLFW " +
              glfwGetVersionString(),
          "GL: " + gl_string(GL_VERSION) + " | " + gl_string(GL_RENDERER)}) {
        ui->log(line);
    }
    if (play_file) {
        ui->open_file(play_file);
    } else if (open_first) {
        ui->open_first_camera();
    }

    while (!glfwWindowShouldClose(window) && !ui->quit_requested() && !g_stop_requested) {
        glfwPollEvents();

        const bool ctrl = glfwGetKey(window, GLFW_KEY_LEFT_CONTROL) == GLFW_PRESS ||
                          glfwGetKey(window, GLFW_KEY_RIGHT_CONTROL) == GLFW_PRESS;
        if (ctrl && glfwGetKey(window, GLFW_KEY_Q) == GLFW_PRESS) {
            break;
        }

        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplGlfw_NewFrame();
        ImGui::NewFrame();
        ui->update();
        ui->draw();
        ImGui::Render();

        int fb_width = 0, fb_height = 0;
        glfwGetFramebufferSize(window, &fb_width, &fb_height);
        glViewport(0, 0, fb_width, fb_height);
        const ImVec4 bg = ImGui::GetStyle().Colors[ImGuiCol_WindowBg];
        glClearColor(bg.x, bg.y, bg.z, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        glfwSwapBuffers(window);
    }

    ui.reset(); // closes the camera, frees GL textures while the context still exists
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImPlot::DestroyContext();
    ImGui::DestroyContext();
    glfwDestroyWindow(window);
    glfwTerminate();
    return 0;
}
