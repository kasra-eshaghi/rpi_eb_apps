# my_evk_apps

C++ applications for a Prophesee GenX320 event camera on a Raspberry Pi 5, built on
[OpenEB](https://github.com/prophesee-ai/openeb) 5.1.1 (patched for the RPi with
`openeb-for-rpi.patch` from `rpi-sensor-drivers`).

## Requirements

- OpenEB 5.x installed (here: `/usr/local`, found by CMake via `/usr/local/share/cmake`)
- CMake >= 3.16 and a C++17 compiler (g++ 12 here)

## Build and test

```bash
source ~/repos/psee_env.sh            # camera setup + env vars, once per shell
cmake -B build                        # configure (finds OpenEB)
cmake --build build -j4               # compile
ctest --test-dir build --output-on-failure            # all tests
ctest --test-dir build --output-on-failure -LE hardware  # skip tests that need the camera
```

If OpenEB is installed somewhere else, add `-DCMAKE_PREFIX_PATH=/that/prefix` to the configure step.

## Layout

```
CMakeLists.txt     top level: compiler settings, finds OpenEB
apps/              one folder per application
tests/             sdk_smoke_test (no hardware) and camera_discovery_test (needs the camera)
```

## Linking to OpenEB

| CMake target                 | Provides                                        |
|------------------------------|-------------------------------------------------|
| `MetavisionSDK::base`        | event types (`EventCD`, ...)                    |
| `MetavisionSDK::core`        | algorithms: filters, frame generation, ...      |
| `MetavisionSDK::stream`      | `Metavision::Camera`, file readers and writers  |
| `MetavisionSDK::ui`          | windows and the event loop                      |
| `Metavision::HAL_discovery`  | low-level device access (biases, ROI, sync, ...)|
