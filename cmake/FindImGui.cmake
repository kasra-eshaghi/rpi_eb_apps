# Finds Dear ImGui as packaged by Debian (libimgui-dev): headers in <prefix>/include/imgui,
# a static libimgui.a that already contains the core and several backends (GLFW, OpenGL3, ...).
# Debian builds ImGui against the system stb (libstb-dev) instead of its bundled copy, so
# libstb is linked too.
#
# Defines the imported target ImGui::ImGui and ImGui_VERSION.
# The include directories are <prefix>/include/imgui and <prefix>/include/imgui/backends.

find_path(ImGui_INCLUDE_DIR imgui.h PATH_SUFFIXES imgui)
find_library(ImGui_LIBRARY NAMES imgui)
find_library(ImGui_STB_LIBRARY NAMES stb)

if(ImGui_INCLUDE_DIR AND EXISTS "${ImGui_INCLUDE_DIR}/imgui.h")
    file(STRINGS "${ImGui_INCLUDE_DIR}/imgui.h" _imgui_version_line REGEX "^#define IMGUI_VERSION +\"")
    string(REGEX REPLACE "^#define IMGUI_VERSION +\"([^\"]*)\".*" "\\1" ImGui_VERSION "${_imgui_version_line}")
    unset(_imgui_version_line)
endif()

include(FindPackageHandleStandardArgs)
find_package_handle_standard_args(ImGui
    REQUIRED_VARS ImGui_LIBRARY ImGui_STB_LIBRARY ImGui_INCLUDE_DIR
    VERSION_VAR ImGui_VERSION)

if(ImGui_FOUND AND NOT TARGET ImGui::ImGui)
    add_library(ImGui::ImGui UNKNOWN IMPORTED)
    set_target_properties(ImGui::ImGui PROPERTIES
        IMPORTED_LOCATION "${ImGui_LIBRARY}"
        INTERFACE_INCLUDE_DIRECTORIES "${ImGui_INCLUDE_DIR};${ImGui_INCLUDE_DIR}/backends"
        INTERFACE_LINK_LIBRARIES "${ImGui_STB_LIBRARY}")
endif()

mark_as_advanced(ImGui_INCLUDE_DIR ImGui_LIBRARY ImGui_STB_LIBRARY)
