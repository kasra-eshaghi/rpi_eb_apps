#pragma once

#include <cstdint>
#include <utility>
#include <vector>

namespace eb {

/// Result of hot-pixel detection on per-pixel event counts.
struct HotPixelResult {
    double mean   = 0.0; ///< mean count per pixel
    double stddev = 0.0;
    double threshold = 0.0; ///< a pixel is hot if its count is above this
    std::vector<std::pair<int, int>> pixels; ///< (x, y), most active first
};

/// Same method as OpenEB's metavision_active_pixel_detection: count events per pixel over a
/// short calibration in a static scene; a pixel is "hot" if its count exceeds
/// mean + k_sigma * stddev (and at least `min_count`).
/// `counts` is row-major, width * height.
HotPixelResult find_hot_pixels(const std::vector<std::uint32_t> &counts, int width, int height, double k_sigma,
                               std::uint32_t min_count = 1);

} // namespace eb
