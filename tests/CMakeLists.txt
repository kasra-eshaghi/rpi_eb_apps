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
add_executable(engine_bounded_queue_test engine_bounded_queue_test.cpp)
target_link_libraries(engine_bounded_queue_test PRIVATE eb_engine project_warnings)
add_test(NAME engine_bounded_queue_test COMMAND engine_bounded_queue_test)
set_tests_properties(engine_bounded_queue_test PROPERTIES LABELS engine TIMEOUT 30)
