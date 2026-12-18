#include "eb_engine/sensor_controls.h"

#include <fcntl.h>
#include <linux/videodev2.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstring>
#include <stdexcept>

namespace eb {
namespace {

int xioctl(int fd, unsigned long req, void *arg) {
    int r;
    do {
        r = ::ioctl(fd, req, arg);
    } while (r < 0 && errno == EINTR);
    return r;
}

std::string errno_text() {
    return std::strerror(errno);
}

/// "Test Pattern" -> "test_pattern", as v4l2-ctl shows control names.
std::string normalized_name(const char *raw) {
    std::string n;
    for (const char *c = raw; *c; ++c) {
        if (*c == ' ' || *c == '-') {
            n += '_';
        } else {
            n += static_cast<char>(std::tolower(static_cast<unsigned char>(*c)));
        }
    }
    return n;
}

} // namespace

const std::vector<std::string> &SensorControls::writable_controls() {
    static const std::vector<std::string> names = {"test_pattern", "roi_reset", "pxl_set"};
    return names;
}

SensorControls::SensorControls(const std::filesystem::path &subdev) : path_(subdev) {
    fd_ = ::open(subdev.c_str(), O_RDWR | O_CLOEXEC);
    if (fd_ < 0) {
        throw std::runtime_error("Cannot open " + subdev.string() + ": " + errno_text());
    }
    v4l2_query_ext_ctrl q{};
    q.id = V4L2_CTRL_FLAG_NEXT_CTRL | V4L2_CTRL_FLAG_NEXT_COMPOUND;
    while (xioctl(fd_, VIDIOC_QUERY_EXT_CTRL, &q) == 0) {
        if (!(q.flags & V4L2_CTRL_FLAG_DISABLED) && q.type != V4L2_CTRL_TYPE_CTRL_CLASS) {
            ControlInfo c;
            c.id            = q.id;
            c.type          = q.type;
            c.name          = normalized_name(q.name);
            c.minimum       = q.minimum;
            c.maximum       = q.maximum;
            c.step          = static_cast<std::int64_t>(q.step);
            c.default_value = q.default_value;
            c.flags         = q.flags;
            c.elem_size     = q.elem_size;
            if (q.type == V4L2_CTRL_TYPE_MENU || q.type == V4L2_CTRL_TYPE_INTEGER_MENU) {
                for (std::int64_t i = q.minimum; i <= q.maximum; ++i) {
                    v4l2_querymenu m{};
                    m.id    = q.id;
                    m.index = static_cast<__u32>(i);
                    if (xioctl(fd_, VIDIOC_QUERYMENU, &m) == 0) {
                        c.menu[i] = q.type == V4L2_CTRL_TYPE_MENU ? std::string(reinterpret_cast<const char *>(m.name))
                                                                  : std::to_string(m.value);
                    }
                }
            }
            controls_[c.name] = c;
        }
        q.id |= V4L2_CTRL_FLAG_NEXT_CTRL | V4L2_CTRL_FLAG_NEXT_COMPOUND;
    }
    if (controls_.empty()) {
        ::close(fd_);
        throw std::runtime_error("No V4L2 controls found on " + subdev.string());
    }
}

SensorControls::~SensorControls() {
    if (fd_ >= 0) {
        ::close(fd_);
    }
}

bool SensorControls::has(const std::string &name) const {
    return controls_.count(name) > 0;
}

const ControlInfo &SensorControls::info(const std::string &name) const {
    return controls_.at(name);
}

std::optional<std::int64_t> SensorControls::get(const std::string &name) const {
    auto it = controls_.find(name);
    if (it == controls_.end()) {
        return std::nullopt;
    }
    v4l2_ext_control c{};
    c.id = it->second.id;
    v4l2_ext_controls cs{};
    cs.which    = V4L2_CTRL_WHICH_CUR_VAL;
    cs.count    = 1;
    cs.controls = &c;
    if (xioctl(fd_, VIDIOC_G_EXT_CTRLS, &cs) != 0) {
        return std::nullopt;
    }
    return it->second.type == V4L2_CTRL_TYPE_INTEGER64 ? c.value64 : static_cast<std::int64_t>(c.value);
}

bool SensorControls::get_compound(const std::string &name, void *data, std::size_t size) const {
    auto it = controls_.find(name);
    if (it == controls_.end() || it->second.elem_size != size) {
        return false;
    }
    v4l2_ext_control c{};
    c.id   = it->second.id;
    c.size = static_cast<__u32>(size);
    c.ptr  = data;
    v4l2_ext_controls cs{};
    cs.which    = V4L2_CTRL_WHICH_CUR_VAL;
    cs.count    = 1;
    cs.controls = &c;
    return xioctl(fd_, VIDIOC_G_EXT_CTRLS, &cs) == 0;
}

std::optional<std::string> SensorControls::check_writable(const std::string &name, std::uint32_t expected_type) const {
    const auto &w = writable_controls();
    if (std::find(w.begin(), w.end(), name) == w.end()) {
        return "Control '" + name + "' is not writable from this app (use the OpenEB facility)";
    }
    auto it = controls_.find(name);
    if (it == controls_.end()) {
        return "The sensor has no control '" + name + "'";
    }
    if (expected_type != 0 && it->second.type != expected_type) {
        return "Control '" + name + "' has an unexpected type " + std::to_string(it->second.type);
    }
    if (it->second.flags & (V4L2_CTRL_FLAG_READ_ONLY | V4L2_CTRL_FLAG_DISABLED)) {
        return "Control '" + name + "' is read-only";
    }
    return std::nullopt;
}

std::optional<std::string> SensorControls::set_menu(const std::string &name, std::int64_t index) {
    if (auto err = check_writable(name, V4L2_CTRL_TYPE_MENU)) {
        return err;
    }
    const auto &ci = controls_.at(name);
    if (index < ci.minimum || index > ci.maximum || ci.menu.count(index) == 0) {
        return "Value " + std::to_string(index) + " is outside the range of '" + name + "'";
    }
    v4l2_control c{};
    c.id    = ci.id;
    c.value = static_cast<__s32>(index);
    if (xioctl(fd_, VIDIOC_S_CTRL, &c) != 0) {
        return "Setting '" + name + "' failed: " + errno_text();
    }
    return std::nullopt;
}

std::optional<std::string> SensorControls::press_button(const std::string &name) {
    if (auto err = check_writable(name, V4L2_CTRL_TYPE_BUTTON)) {
        return err;
    }
    v4l2_control c{};
    c.id = controls_.at(name).id;
    if (xioctl(fd_, VIDIOC_S_CTRL, &c) != 0) {
        return "Pressing '" + name + "' failed: " + errno_text();
    }
    return std::nullopt;
}

std::optional<std::string> SensorControls::set_compound(const std::string &name, const void *data, std::size_t size) {
    if (auto err = check_writable(name, 0)) {
        return err;
    }
    const auto &ci = controls_.at(name);
    if (!(ci.flags & V4L2_CTRL_FLAG_HAS_PAYLOAD) || ci.elem_size != size) {
        return "Payload size mismatch for '" + name + "': driver expects " + std::to_string(ci.elem_size) +
               " bytes, app has " + std::to_string(size);
    }
    v4l2_ext_control c{};
    c.id   = ci.id;
    c.size = static_cast<__u32>(size);
    c.ptr  = const_cast<void *>(data);
    v4l2_ext_controls cs{};
    cs.which    = V4L2_CTRL_WHICH_CUR_VAL;
    cs.count    = 1;
    cs.controls = &c;
    if (xioctl(fd_, VIDIOC_S_EXT_CTRLS, &cs) != 0) {
        return "Setting '" + name + "' failed: " + errno_text();
    }
    return std::nullopt;
}

} // namespace eb
