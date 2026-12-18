# eb_engine: everything eb_pi_studio does that is not drawing (event sources, slicing,
# recording, camera control, export). Must never include ImGui or OpenGL headers, so it
# can be unit-tested without a display.
add_library(eb_engine STATIC
    src/version.cpp)
target_include_directories(eb_engine PUBLIC include)
target_link_libraries(eb_engine
    PUBLIC MetavisionSDK::base MetavisionSDK::core MetavisionSDK::stream Threads::Threads
    PRIVATE project_warnings)
