# my_evk_apps

C++ applications for a Prophesee GenX320 event camera on a Raspberry Pi 5, built on
[OpenEB](https://github.com/prophesee-ai/openeb) 5.1.1 (patched for the RPi with
`openeb-for-rpi.patch` from `rpi-sensor-drivers`).

## Requirements

- OpenEB 5.x installed (here: `/usr/local`, found by CMake via `/usr/local/share/cmake`)
- CMake >= 3.16 and a C++17 compiler (g++ 12 here)
- For the UI app: Dear ImGui 1.86, GLFW 3.3 and OpenGL ES 3 headers:
  `sudo apt install libimgui-dev libstb-dev libglfw3-dev libgles-dev`
  (an OpenGL ES 3 build of ImGui's OpenGL3 backend is vendored in `third_party/`)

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
CMakeLists.txt        top level: compiler settings, finds OpenEB and the UI libraries
cmake/                FindImGui.cmake (Debian's libimgui-dev)
apps/eb_pi_studio/    Metavision Studio-style viewer (Dear ImGui + GLFW + OpenGL ES 3)
libs/eb_engine/       engine library used by the app; no UI code, unit-testable headless
third_party/          vendored ImGui OpenGL3 backend, nlohmann/json (see its README)
tests/                sdk_smoke_test, engine unit tests (no hardware, label `engine`),
                      camera_discovery_test, live_camera_test, recording_test and
                      camera_settings_test (need the camera, label `hardware`;
                      camera_settings_test takes ~1 min)
```

## Run eb_pi_studio

```bash
source ~/repos/psee_env.sh        # over SSH this also points windows at the Pi's monitor
./build/apps/eb_pi_studio/eb_pi_studio          # pick a camera in the side panel
./build/apps/eb_pi_studio/eb_pi_studio --open   # or open the first camera at startup
./build/apps/eb_pi_studio/eb_pi_studio --play FILE   # or play a recording
```

Space pauses/resumes the live view or playback; the mouse wheel over the image zooms; Esc leaves the
window/mask tool; Ctrl+Q or Ctrl+C quits.

### View modes

Chosen under "View mode" in the side panel. All of them draw the same frame, as set under "Frames"
(packets, or accumulation + fps); the mode only changes how it is drawn. For longer trails, use
accumulation + fps with a long accumulation, e.g. 200 ms at 30 fps.

- **Event frame:** the latest event of each pixel, ON or OFF colour.
- **Time surface:** how recently within the frame each pixel had an event, as a colour map.
- **3D points:** events as points in (x, y, time). Above "max points" (default 1 million) an
  evenly spread sample is drawn, and the view says so.
- **Voxel grid:** events counted in cells of "pixel bin size" squared (x, y) by one time bin, drawn as cubes coloured by polarity or
  count. Raise "min events" to hide background noise. At most 60,000 cubes are drawn (the fullest cells).

In the 3D views, drag rotates, right-drag pans, the wheel zooms and a double-click resets. The ROI
and mask tools work on the event frame and time surface only.

The event history behind accumulation mode is capped at 20 million events (320 MB), so in a very
long burst a frame can be shorter than asked; "Shown frame" gives the actual length.

### Recording and playback

**Record** (with the camera open) writes the event stream to a RAW file in the recordings folder,
`~/recordings` by default (change it under "Recordings"; the app remembers it in
`~/eb_pi_studio/recordings_folder.txt`). The biases (`.bias`) and all camera settings (`.json`) at
the start are saved next to it. Existing files are never overwritten.

- A recording ends when the event stream stops or the camera is closed, because timestamps restart
  with the stream. It also ends by itself with less than 500 MB free, or if the disk falls 1 GB behind.
- ROI/RONI, the pixel mask, loading a camera state and "Reset camera to defaults" are locked while
  recording: a long pixel-mask write has occasionally crashed OpenEB.
- About 8 bytes per event for a normal scene: 1 Mev/s is roughly 8 MB/s.

**Play** RAW, HDF5 and DAT files from the recordings browser. The frame settings and view modes are
the same as for the camera. Every frame is shown, none is dropped:

| Frames              | Playback speed                                                             |
|---------------------|----------------------------------------------------------------------------|
| Packets by time     | packet time x frames/s, e.g. 33 ms x 30/s = 0.99x                            |
| Packets by count, mixed | varies with the event rate; the measured speed is shown                |
| Accumulation + fps  | set directly ("speed"); each frame moves 1/fps x speed forward              |

- Seeking in a RAW file needs an index, `<file>.raw.tmp_index`, which OpenEB builds next to the file
  the first time it is opened. The seek bar says so until it is ready; playing works meanwhile.
- DAT files have no index: seeking reads the file up to the position, which is slower in long files.
- "File info" reads the whole file once in the background for the event count and duration.
- A frame holds at most 20 million events; a longer packet or accumulation shows only its newest ones.

### Export

With a recording open, "Export" converts it or cuts a part out of it. It runs OpenEB's installed
`metavision_file_*` tools in the background, so playback goes on meanwhile. The result is saved next
to the recording; existing files are never overwritten, and a failed or cancelled export leaves
nothing behind.

| Export to      | From           | Notes                                                                |
|----------------|----------------|----------------------------------------------------------------------|
| HDF5           | RAW, DAT       | less than half the size of RAW in our test                           |
| DAT            | RAW, HDF5      | 8 bytes per event                                                    |
| CSV            | RAW, HDF5, DAT | lines of `x,y,polarity,time (us)`; about 17 bytes per event          |
| Video (AVI)    | RAW, HDF5, DAT | always 30 frames/s; choose slow motion and accumulation time         |
| Cut            | RAW, HDF5      | right-drag on the seek bar to choose the range; keeps the format     |

- A cut starts again at time 0. HDF5 is cut exactly; RAW is cut between data buffers, so its ends can
  be off by a fraction of a millisecond or more when there are few events.
- There is no percentage for HDF5 input, because its library doesn't report a position.
- An export stops with less than 500 MB free. Recording is locked while an export runs.

### Camera settings

The side panel (once a camera is open) has sections for biases, ROI/RONI windows and the pixel
mask, a hot-pixel finder, the event rate controller (ERC), sync and
camera-state JSON; "Reset camera to defaults" stays at the bottom. Every value shown is read back
from the camera. Only controls the GenX320 driver already exposes are used, within its ranges.

Things the GenX320 and its driver impose:

- **Windows and pixel mask share the sensor's per-pixel switches.** With no masked pixels the
  windows go to the sensor's ROI unit; as soon as one pixel is masked, windows and mask are
  combined into one per-pixel mask (the first switch takes ~1.3 s; later brush strokes ~5 ms).
- **The ROI unit cannot reach the last column/row (319)**; per-pixel mode is exact.
- **Several ROI windows do not create "ghost" regions** where their rows and columns cross
  (measured: only the windows produce events).
- **Stopping the stream powers the sensor off.** It must stay off >= 1 s (faster restarts have
  crashed the Pi's CSI driver); the app enforces it, and re-applies the ERC rate and the
  region on start (the driver loses them).
- Default files: `~/eb_pi_studio/biases.bias` and `~/eb_pi_studio/camera_state.json`. The JSON
  loads in `metavision_viewer -j` (biases, ERC, sync, ROI windows); masked pixels are stored
  under the extra key `"eb_pi_studio"` and only this app uses them.

## Linking to OpenEB

| CMake target                 | Provides                                        |
|------------------------------|-------------------------------------------------|
| `MetavisionSDK::base`        | event types (`EventCD`, ...)                    |
| `MetavisionSDK::core`        | algorithms: filters, frame generation, ...      |
| `MetavisionSDK::stream`      | `Metavision::Camera`, file readers and writers  |
| `MetavisionSDK::ui`          | windows and the event loop                      |
| `Metavision::HAL_discovery`  | low-level device access (biases, ROI, sync, ...)|
