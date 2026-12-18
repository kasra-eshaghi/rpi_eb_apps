#include "eb_engine/sensor_subdev.h"

#include <fcntl.h>
#include <linux/v4l2-controls.h>
#include <linux/videodev2.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <fstream>
#include <system_error>

namespace eb {
namespace {

std::optional<std::pair<std::string, std::string>> find_entry(const std::string &prefix,
                                                               const std::filesystem::path &sysfs_dir) {
    std::error_code ec;
    for (const auto &entry : std::filesystem::directory_iterator(sysfs_dir, ec)) {
        const std::string dir_name = entry.path().filename().string();
        if (dir_name.rfind("v4l-subdev", 0) != 0) {
            continue;
        }
        std::ifstream f(entry.path() / "name");
        std::string name;
        if (std::getline(f, name) && name.rfind(prefix, 0) == 0) {
            return std::make_pair(dir_name, name);
        }
    }
    return std::nullopt;
}

} // namespace

std::optional<std::filesystem::path> find_sensor_subdev(const std::string &name_prefix,
                                                        const std::filesystem::path &sysfs_dir,
                                                        const std::filesystem::path &dev_dir) {
    if (auto e = find_entry(name_prefix, sysfs_dir)) {
        return dev_dir / e->first;
    }
    return std::nullopt;
}

std::optional<std::string> sensor_subdev_name(const std::string &name_prefix, const std::filesystem::path &sysfs_dir) {
    if (auto e = find_entry(name_prefix, sysfs_dir)) {
        return e->second;
    }
    return std::nullopt;
}

std::optional<std::int64_t> read_link_frequency(const std::filesystem::path &subdev) {
    const int fd = ::open(subdev.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return std::nullopt;
    }
    std::optional<std::int64_t> result;
    v4l2_control ctrl{};
    ctrl.id = V4L2_CID_LINK_FREQ;
    if (::ioctl(fd, VIDIOC_G_CTRL, &ctrl) == 0) {
        v4l2_querymenu menu{};
        menu.id    = V4L2_CID_LINK_FREQ;
        menu.index = static_cast<__u32>(ctrl.value);
        if (::ioctl(fd, VIDIOC_QUERYMENU, &menu) == 0) {
            result = static_cast<std::int64_t>(menu.value);
        }
    }
    ::close(fd);
    return result;
}

} // namespace eb
