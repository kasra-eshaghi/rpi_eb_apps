#include "eb_engine/voxel_grid.h"

#include <algorithm>

namespace eb {

VoxelSettings VoxelSettings::clamped() const {
    VoxelSettings s;
    s.cell_px   = std::clamp(cell_px, kMinCell, kMaxCell);
    s.time_bins = std::clamp(time_bins, kMinBins, kMaxBins);
    s.min_events = std::max(1, min_events);
    return s;
}

void VoxelGrid::build(const EventWindow &window, int width, int height, const VoxelSettings &settings,
                      std::size_t max_voxels) {
    settings_ = settings.clamped();
    voxels_.clear();
    occupied_  = 0;
    max_count_ = 0;
    stride_    = sampling_stride(window.size(), kMaxEventsCounted);
    if (width <= 0 || height <= 0 || window.empty()) {
        return;
    }

    const int cell = settings_.cell_px, nt = settings_.time_bins;
    const int nx = (width + cell - 1) / cell, ny = (height + cell - 1) / cell;
    counts_.assign(static_cast<std::size_t>(nx) * ny * nt * 2, 0);
    const Metavision::timestamp duration = std::max<Metavision::timestamp>(1, window.duration());
    for_each_sampled(window, stride_, [&](const Metavision::EventCD &ev) {
        if (ev.x >= width || ev.y >= height) {
            return;
        }
        const auto bin = std::clamp<Metavision::timestamp>((ev.t - window.t_begin) * nt / duration, 0, nt - 1);
        ++counts_[((static_cast<std::size_t>(bin) * ny + ev.y / cell) * nx + ev.x / cell) * 2 + (ev.p ? 1 : 0)];
    });

    const std::uint32_t *c = counts_.data();
    const auto scale       = static_cast<std::uint32_t>(stride_);
    const auto min_events  = static_cast<std::uint32_t>(settings_.min_events);
    for (int t = 0; t < nt; ++t) {
        for (int y = 0; y < ny; ++y) {
            for (int x = 0; x < nx; ++x, c += 2) {
                if ((c[0] + c[1]) * scale < min_events) {
                    continue;
                }
                voxels_.push_back({static_cast<std::uint16_t>(x), static_cast<std::uint16_t>(y),
                                   static_cast<std::uint16_t>(t), c[1] * scale, c[0] * scale});
                max_count_ = std::max(max_count_, voxels_.back().count());
            }
        }
    }
    occupied_ = voxels_.size();
    if (voxels_.size() > max_voxels) {
        std::nth_element(voxels_.begin(), voxels_.begin() + static_cast<std::ptrdiff_t>(max_voxels), voxels_.end(),
                         [](const Voxel &a, const Voxel &b) { return a.count() > b.count(); });
        voxels_.resize(max_voxels);
    }
}

} // namespace eb
