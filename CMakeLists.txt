cmake_minimum_required(VERSION 3.16)
project(my_evk_apps LANGUAGES CXX)

# --- Compiler settings -------------------------------------------------------
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Default to an optimized build with debug info if none was given.
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "Build type" FORCE)
endif()

# Write build/compile_commands.json so editors (VS Code, clangd) understand the code.
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# --- Dependencies: the installed OpenEB (Metavision SDK + HAL) ---------------
# Found in /usr/local/share/cmake. For a different install prefix, configure with
#   cmake -B build -DCMAKE_PREFIX_PATH=/path/to/prefix
# No version in find_package: OpenEB only accepts an exact version match there,
# so the version is checked below instead.
find_package(MetavisionSDK REQUIRED COMPONENTS base core stream ui)
find_package(MetavisionHAL REQUIRED)
if(MetavisionSDK_VERSION VERSION_LESS 5.0 OR NOT MetavisionSDK_VERSION VERSION_LESS 6.0)
    message(FATAL_ERROR "Need OpenEB 5.x, found ${MetavisionSDK_VERSION}")
endif()
message(STATUS "Using OpenEB ${MetavisionSDK_VERSION} from ${MetavisionSDK_DIR}")

# --- Project parts -----------------------------------------------------------
add_subdirectory(apps)

include(CTest)   # provides BUILD_TESTING (ON by default) and enable_testing()
if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
