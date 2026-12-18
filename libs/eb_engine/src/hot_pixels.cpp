#include "eb_engine/hot_pixels.h"

#include <algorithm>
#include <cmath>

namespace eb {

HotPixelResult find_hot_pixels(const std::vector<std::uint32_t> &counts, int width, int height, double k_sigma,
                               std::uint32_t min_count) {
    HotPixelResult r;
    const std::size_t n = static_cast<std::size_t>(width) * height;
    if (n == 0 || counts.size() < n) {
        return r;
    }
    double sum = 0.0, sum2 = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        sum += counts[i];
        sum2 += static_cast<double>(counts[i]) * counts[i];
    }
    r.mean      = sum / n;
    r.stddev    = std::sqrt(std::max(0.0, sum2 / n - r.mean * r.mean));
    r.threshold = std::max(r.mean + k_sigma * r.stddev, static_cast<double>(min_count) - 0.5);

    std::vector<std::pair<std::uint32_t, std::size_t>> hot;
    for (std::size_t i = 0; i < n; ++i) {
        if (counts[i] > r.threshold) {
            hot.emplace_back(counts[i], i);
        }
    }
    std::sort(hot.begin(), hot.end(), [](const auto &a, const auto &b) { return a.first > b.first; });
    for (const auto &[c, i] : hot) {
        r.pixels.emplace_back(static_cast<int>(i % width), static_cast<int>(i / width));
    }
    return r;
}

} // namespace eb
