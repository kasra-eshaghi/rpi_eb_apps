#pragma once

// Payloads of the GenX320 driver's compound V4L2 controls. Copied from the driver's
// rpi-sensor-drivers/drivers/drivers/api.h (read-only reference; the driver is not modified).
// SensorControls::set_compound() refuses to send them if the driver reports another size.

#include <cstdint>
#include <vector>

namespace eb {
namespace driver_abi {

constexpr int kMaxRoiWindows = 18;
constexpr int kGridWidth     = 320;
constexpr int kGridHeight    = 320;

// "roi_set": windows programmed through the sensor's ROI master. The driver rejects a window
// unless x + width < 320 and y + height < 320.
struct Roi {
    std::uint32_t x, y, width, height;
};
struct RoiSet {
    std::uint32_t n;
    Roi rois[kMaxRoiWindows];
};
static_assert(sizeof(RoiSet) == 292, "roi_set payload must match the driver's struct roi_set");

// "pxl_set": per-pixel enable mask. Bit (x % 32) of rows[y].vectors[x / 32] is 1 if pixel
// (x, y) is enabled.
struct Row {
    bool dirty;
    std::uint32_t vectors[10];
};
struct Grid {
    std::uint32_t width;
    std::uint32_t height;
    Row rows[kGridHeight];
};
static_assert(sizeof(Row) == 44, "row layout must match the driver's struct row");
static_assert(sizeof(Grid) == 14088, "pxl_set payload must match the driver's struct grid");

} // namespace driver_abi

/// An ROI window in sensor pixels: columns [x, x + width), rows [y, y + height).
struct RoiWindow {
    int x = 0, y = 0, width = 0, height = 0;
    bool operator==(const RoiWindow &o) const {
        return x == o.x && y == o.y && width == o.width && height == o.height;
    }
    bool contains(int px, int py) const {
        return px >= x && px < x + width && py >= y && py < y + height;
    }
};

/// Clips a window to what the driver accepts on a sensor of this size: inside the sensor and
/// x + width <= sensor_width - 1 (the driver requires x + width < 320). Returns a window with
/// width or height 0 if nothing is left.
RoiWindow clamp_window_for_driver(RoiWindow w, int sensor_width, int sensor_height);

/// Per-pixel enable mask (true = pixel enabled).
class PixelMask {
public:
    PixelMask(int width = driver_abi::kGridWidth, int height = driver_abi::kGridHeight);

    int width() const {
        return width_;
    }
    int height() const {
        return height_;
    }
    bool enabled(int x, int y) const {
        return enabled_[static_cast<std::size_t>(y) * width_ + x] != 0;
    }
    void set(int x, int y, bool enabled);
    void enable_all();
    std::size_t disabled_count() const;
    bool operator==(const PixelMask &o) const {
        return width_ == o.width_ && height_ == o.height_ && enabled_ == o.enabled_;
    }
    bool operator!=(const PixelMask &o) const {
        return !(*this == o);
    }

    /// Driver payload. Only for a 320 x 320 mask.
    driver_abi::Grid to_grid() const;
    static PixelMask from_grid(const driver_abi::Grid &grid);

    /// True if `grid` is the value the driver gives the pxl_set control at boot (only the first
    /// 10 bytes of each row set, a driver quirk), i.e. the mask was never set since boot. The
    /// pixels are then all enabled in the sensor, whatever the bits say.
    static bool is_driver_boot_value(const driver_abi::Grid &grid);

private:
    int width_, height_;
    std::vector<std::uint8_t> enabled_;
};

} // namespace eb
