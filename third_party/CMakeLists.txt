# Third-party code vendored into this repo. Compiled without our warning flags.

# --- Dear ImGui OpenGL3 backend, built for OpenGL ES 3 -------------------------
# Debian's libimgui.a contains this backend built for desktop OpenGL (with its own GL
# loader). We need it for an OpenGL ES 3 context, so the unmodified v1.86 source is
# compiled here with IMGUI_IMPL_OPENGL_ES3. Link this target BEFORE ImGui::ImGui so its
# symbols are used instead of the archive's copy.
add_library(imgui_backend_gles3 STATIC imgui_backends/imgui_impl_opengl3.cpp)
target_include_directories(imgui_backend_gles3 SYSTEM BEFORE PUBLIC imgui_backends)
target_compile_definitions(imgui_backend_gles3 PUBLIC IMGUI_IMPL_OPENGL_ES3)
target_link_libraries(imgui_backend_gles3 PUBLIC ImGui::ImGui GLES::GLESv2)

# --- ImPlot v0.14 --------------------------------------------------------------
add_library(implot STATIC
    implot/implot.cpp
    implot/implot_items.cpp
    implot/implot_demo.cpp)
target_include_directories(implot SYSTEM PUBLIC implot)
target_link_libraries(implot PUBLIC ImGui::ImGui)
