# eb_pi_studio: Metavision Studio-style viewer for the GenX320 on the Raspberry Pi 5.
# Thin Dear ImGui front end; all non-UI work lives in libs/eb_engine.
add_executable(eb_pi_studio
    export_panel.cpp
    gl_texture.cpp
    main.cpp
    playback_panel.cpp
    scene3d.cpp
    settings_panel.cpp
    studio_ui.cpp
    view_modes.cpp)
# imgui_backend_gles3 must come before ImGui::ImGui (see third_party/CMakeLists.txt).
target_link_libraries(eb_pi_studio PRIVATE
    eb_engine
    imgui_backend_gles3
    ImGui::ImGui
    glfw
    GLES::GLESv2
    project_warnings)
