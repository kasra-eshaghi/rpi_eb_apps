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

# --- Dependencies: UI (Dear ImGui + GLFW + OpenGL ES 3) ------------------------
# Only the UI app needs these; the engine library and its tests do not.
#   sudo apt install libimgui-dev libstb-dev libglfw3-dev libgles-dev
list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
find_package(ImGui 1.86 REQUIRED)
find_package(glfw3 3.3 REQUIRED)
find_library(GLESv2_LIBRARY NAMES GLESv2 REQUIRED)
find_path(GLES3_INCLUDE_DIR GLES3/gl3.h REQUIRED)
add_library(GLES::GLESv2 UNKNOWN IMPORTED)
set_target_properties(GLES::GLESv2 PROPERTIES
    IMPORTED_LOCATION "${GLESv2_LIBRARY}"
    INTERFACE_INCLUDE_DIRECTORIES "${GLES3_INCLUDE_DIR}")
find_package(Threads REQUIRED)

# Warning flags for our own code (not for third_party/). Add with:
#   target_link_libraries(<target> PRIVATE project_warnings)
add_library(project_warnings INTERFACE)
target_compile_options(project_warnings INTERFACE -Wall -Wextra -Wpedantic)

# --- Project parts -----------------------------------------------------------
add_subdirectory(third_party)
add_subdirectory(libs/eb_engine)
add_subdirectory(apps)

include(CTest)   # provides BUILD_TESTING (ON by default) and enable_testing()
if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
