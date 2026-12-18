#include "eb_engine/sensor_payloads.h"

#include <algorithm>
#include <cstring>
#include <stdexcept>

namespace eb {

RoiWindow clamp_window_for_driver(RoiWindow w, int sensor_width, int sensor_height) {
    const int x0 = std::clamp(w.x, 0, sensor_width - 1);
    const int y0 = std::clamp(w.y, 0, sensor_height - 1);
    const int x1 = std::clamp(w.x + w.width, x0, sensor_width - 1);
    const int y1 = std::clamp(w.y + w.height, y0, sensor_height - 1);
    return {x0, y0, x1 - x0, y1 - y0};
}

PixelMask::PixelMask(int width, int height) :
    width_(width), height_(height), enabled_(static_cast<std::size_t>(width) * height, 1) {}

void PixelMask::set(int x, int y, bool enabled) {
    if (x >= 0 && y >= 0 && x < width_ && y < height_) {
        enabled_[static_cast<std::size_t>(y) * width_ + x] = enabled ? 1 : 0;
    }
}

void PixelMask::enable_all() {
    std::fill(enabled_.begin(), enabled_.end(), 1);
}

std::size_t PixelMask::disabled_count() const {
    return static_cast<std::size_t>(std::count(enabled_.begin(), enabled_.end(), 0));
}

driver_abi::Grid PixelMask::to_grid() const {
    if (width_ != driver_abi::kGridWidth || height_ != driver_abi::kGridHeight) {
        throw std::logic_error("PixelMask::to_grid needs a 320 x 320 mask");
    }
    driver_abi::Grid g;
    std::memset(&g, 0, sizeof(g));
    g.width  = static_cast<std::uint32_t>(width_);
    g.height = static_cast<std::uint32_t>(height_);
    for (int y = 0; y < height_; ++y) {
        for (int x = 0; x < width_; ++x) {
            if (enabled(x, y)) {
                g.rows[y].vectors[x / 32] |= (1u << (x % 32));
            }
        }
    }
    return g;
}

PixelMask PixelMask::from_grid(const driver_abi::Grid &g) {
    PixelMask m(driver_abi::kGridWidth, driver_abi::kGridHeight);
    if (is_driver_boot_value(g)) {
        return m; // all enabled
    }
    for (int y = 0; y < driver_abi::kGridHeight; ++y) {
        for (int x = 0; x < driver_abi::kGridWidth; ++x) {
            m.set(x, y, (g.rows[y].vectors[x / 32] >> (x % 32)) & 1u);
        }
    }
    return m;
}

bool PixelMask::is_driver_boot_value(const driver_abi::Grid &g) {
    // The driver's init does memset(vectors, 0xFF, width / 32) = 10 bytes per row.
    for (int y = 0; y < driver_abi::kGridHeight; ++y) {
        const auto *bytes = reinterpret_cast<const std::uint8_t *>(g.rows[y].vectors);
        for (int i = 0; i < 40; ++i) {
            if (bytes[i] != (i < 10 ? 0xFF : 0x00)) {
                return false;
            }
        }
    }
    return true;
}

} // namespace eb
