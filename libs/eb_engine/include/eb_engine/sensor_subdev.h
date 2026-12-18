#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>

namespace eb {

/// Finds the V4L2 subdevice of the sensor: the /dev/v4l-subdevN whose
/// <sysfs_dir>/v4l-subdevN/name starts with `name_prefix`. The directories can be changed for tests.
std::optional<std::filesystem::path> find_sensor_subdev(const std::string &name_prefix = "genx320",
                                                        const std::filesystem::path &sysfs_dir = "/sys/class/video4linux",
                                                        const std::filesystem::path &dev_dir   = "/dev");

/// The sensor's name as the kernel reports it (e.g. "genx320 11-003c"), from sysfs.
std::optional<std::string> sensor_subdev_name(const std::string &name_prefix = "genx320",
                                              const std::filesystem::path &sysfs_dir = "/sys/class/video4linux");

/// Reads the MIPI link frequency (Hz) from the V4L2 LINK_FREQ control. Read-only ioctls
/// (VIDIOC_G_CTRL, VIDIOC_QUERYMENU) only; nothing is written to the device.
std::optional<std::int64_t> read_link_frequency(const std::filesystem::path &subdev);

} // namespace eb
