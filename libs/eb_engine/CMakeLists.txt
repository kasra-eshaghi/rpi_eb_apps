# eb_engine: everything eb_pi_studio does that is not drawing (event sources, slicing,
# recording, camera control, export). Must never include ImGui or OpenGL headers, so it
# can be unit-tested without a display.
add_library(eb_engine STATIC
    src/camera_info.cpp
    src/camera_settings.cpp
    src/colormap.cpp
    src/event_file.cpp
    src/event_frame.cpp
    src/event_slicer.cpp
    src/event_window.cpp
    src/export_job.cpp
    src/file_player.cpp
    src/hot_pixels.cpp
    src/live_camera.cpp
    src/orbit_camera.cpp
    src/point_set.cpp
    src/rate_meter.cpp
    src/recent_events.cpp
    src/recordings.cpp
    src/sensor_controls.cpp
    src/sensor_payloads.cpp
    src/sensor_subdev.cpp
    src/time_surface.cpp
    src/version.cpp
    src/voxel_grid.cpp)
target_include_directories(eb_engine PUBLIC include)
# nlohmann/json (header-only, vendored) for the camera-state files.
target_include_directories(eb_engine SYSTEM PRIVATE ${PROJECT_SOURCE_DIR}/third_party/nlohmann)
target_link_libraries(eb_engine
    PUBLIC MetavisionSDK::base MetavisionSDK::core MetavisionSDK::stream Metavision::HAL Threads::Threads
    PRIVATE project_warnings)
