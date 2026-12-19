# Vendored third-party code

| Folder            | What                                   | Version / source                                                                 | Changes |
|-------------------|----------------------------------------|----------------------------------------------------------------------------------|---------|
| `nlohmann/`       | nlohmann/json (single header), used by the engine for camera-state JSON | v3.11.3, https://github.com/nlohmann/json release `json.hpp`, sha256 `9bea4c8066ef4a1c206b2be5a36302f8926f7fdc6087af5d20b417d0cf103ea6` | none |
| `imgui_backends/` | Dear ImGui OpenGL3 renderer backend    | v1.86, https://github.com/ocornut/imgui, commit `512c54bbc062c41c74f8a8bd8ff1fd6bebd1e6d0` (identical to the copy in Debian's `libimgui-dev` 1.86) | none; built with `IMGUI_IMPL_OPENGL_ES3` |

Dear ImGui itself (core and the GLFW backend) comes from the Debian package `libimgui-dev` 1.86.
Its `libimgui.a` also contains an OpenGL3 backend, but built for desktop OpenGL; the app runs
on an OpenGL ES 3 context, hence the vendored copy above.

Licenses: MIT, see the `LICENSE*` file in each folder.
