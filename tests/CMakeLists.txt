# Checks that the SDK is found, its headers compile and its libraries link and load.
add_executable(sdk_smoke_test sdk_smoke_test.cpp)
target_link_libraries(sdk_smoke_test PRIVATE
    MetavisionSDK::base MetavisionSDK::core MetavisionSDK::stream MetavisionSDK::ui
    Metavision::HAL_discovery)
add_test(NAME sdk_smoke_test COMMAND sdk_smoke_test)

# Needs the camera connected and `source ~/repos/psee_env.sh` done first.
# Skip it with:  ctest -LE hardware
add_executable(camera_discovery_test camera_discovery_test.cpp)
target_link_libraries(camera_discovery_test PRIVATE MetavisionSDK::stream)
add_test(NAME camera_discovery_test COMMAND camera_discovery_test)
set_tests_properties(camera_discovery_test PROPERTIES LABELS hardware)

# --- eb_engine unit tests (no camera, no display) -------------------------------
foreach(test_name engine_bounded_queue_test engine_export_test engine_pipeline_test engine_playback_test engine_settings_test
        engine_views_test)
    add_executable(${test_name} ${test_name}.cpp)
    target_link_libraries(${test_name} PRIVATE eb_engine project_warnings)
    add_test(NAME ${test_name} COMMAND ${test_name})
    set_tests_properties(${test_name} PROPERTIES LABELS engine TIMEOUT 30)
endforeach()

# --- eb_engine hardware tests (camera needed) -------------------------------------
add_executable(live_camera_test live_camera_test.cpp)
target_link_libraries(live_camera_test PRIVATE eb_engine project_warnings)
add_test(NAME live_camera_test COMMAND live_camera_test)
set_tests_properties(live_camera_test PROPERTIES LABELS hardware TIMEOUT 60)

# Changes every camera setting and measures the effect; resets everything at the end.
add_executable(camera_settings_test camera_settings_test.cpp)
target_link_libraries(camera_settings_test PRIVATE eb_engine project_warnings)
add_test(NAME camera_settings_test COMMAND camera_settings_test)
set_tests_properties(camera_settings_test PROPERTIES LABELS hardware TIMEOUT 120)

# Records about 2 s and reads the file back.
add_executable(recording_test recording_test.cpp)
target_link_libraries(recording_test PRIVATE eb_engine project_warnings)
add_test(NAME recording_test COMMAND recording_test)
set_tests_properties(recording_test PROPERTIES LABELS hardware TIMEOUT 60)
