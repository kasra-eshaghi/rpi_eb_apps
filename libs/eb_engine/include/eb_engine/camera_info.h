#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace Metavision {
class Camera;
}

namespace eb {

/// What the info panel shows about an open camera (like metavision_hal_showcase).
struct CameraInfo {
    std::string sensor_name;         ///< e.g. "GenX320"
    std::string sensor_version;      ///< e.g. "320.0"
    std::string serial;              ///< for the v4l2 plugin: the sensor's kernel name
    std::string integrator;          ///< for the v4l2 plugin: the kernel driver name
    std::string connection;          ///< for the v4l2 plugin: the V4L2 bus info
    std::string event_format;        ///< current data encoding format, e.g. "EVT21"
    std::string plugin_name;
    int width = 0, height = 0;
    std::optional<std::int64_t> link_frequency_hz; ///< from the sensor subdevice, if found
    std::string sensor_subdev;                     ///< e.g. "/dev/v4l-subdev2", empty if not found
    /// Every HAL facility type checked, and whether the camera provides it.
    std::vector<std::pair<std::string, bool>> facilities;
};

/// Reads everything above from an open camera. Never throws: unavailable items stay empty.
CameraInfo read_camera_info(Metavision::Camera &camera);

} // namespace eb
