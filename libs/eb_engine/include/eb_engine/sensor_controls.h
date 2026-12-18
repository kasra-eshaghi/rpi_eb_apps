#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace eb {

/// One V4L2 control of the sensor subdevice, as the driver describes it.
struct ControlInfo {
    std::uint32_t id   = 0;
    std::uint32_t type = 0; ///< V4L2_CTRL_TYPE_*
    std::string name; ///< as v4l2-ctl shows it: lowercase, '_' for spaces ("test_pattern")
    std::int64_t minimum = 0, maximum = 0, step = 0, default_value = 0;
    std::uint32_t flags     = 0;
    std::uint32_t elem_size = 0; ///< bytes, for compound controls
    std::map<std::int64_t, std::string> menu; ///< menu items (index -> name), or int-menu values as text
};

/// Direct access to the sensor subdevice's V4L2 controls, for what OpenEB's v4l2 plugin does
/// not wrap. Reads any control. Writes ONLY the controls in writable_controls() (test_pattern,
/// roi_reset, pxl_set), after checking the value against the range or payload size the driver
/// reports. Everything else (biases, ERC, ROI windows, sync) goes through OpenEB facilities.
class SensorControls {
public:
    /// Opens the subdevice. Throws std::runtime_error if it cannot be opened or queried.
    explicit SensorControls(const std::filesystem::path &subdev);
    ~SensorControls();
    SensorControls(const SensorControls &)            = delete;
    SensorControls &operator=(const SensorControls &) = delete;

    static const std::vector<std::string> &writable_controls();

    const std::filesystem::path &path() const {
        return path_;
    }
    bool has(const std::string &name) const;
    /// Throws std::out_of_range if the control does not exist.
    const ControlInfo &info(const std::string &name) const;
    const std::map<std::string, ControlInfo> &all() const {
        return controls_;
    }

    /// Current value of an integer, boolean, menu or int64 control.
    std::optional<std::int64_t> get(const std::string &name) const;
    /// Current payload of a compound control; `size` must equal the driver's elem_size.
    bool get_compound(const std::string &name, void *data, std::size_t size) const;

    /// Writes. Each returns an error message, or nothing on success.
    std::optional<std::string> set_menu(const std::string &name, std::int64_t index);
    std::optional<std::string> press_button(const std::string &name);
    std::optional<std::string> set_compound(const std::string &name, const void *data, std::size_t size);

private:
    std::optional<std::string> check_writable(const std::string &name, std::uint32_t expected_type) const;

    std::filesystem::path path_;
    int fd_ = -1;
    std::map<std::string, ControlInfo> controls_;
};

} // namespace eb
