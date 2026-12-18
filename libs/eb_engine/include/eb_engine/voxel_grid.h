#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "eb_engine/event_window.h"

namespace eb {

struct VoxelSettings {
    static constexpr int kMinCell = 2, kMaxCell = 64; ///< sensor pixels
    static constexpr int kMinBins = 1, kMaxBins = 64;

    int cell_px   = 8;  ///< cell width and height, sensor pixels
    int time_bins = 16; ///< number of equal time steps in the window
    int min_events = 1; ///< cells with fewer events are left out (hides background noise)

    VoxelSettings clamped() const;
};

/// One occupied cell.
struct Voxel {
    std::uint16_t x, y, t;       ///< cell indices; t = 0 is the oldest time bin
    std::uint32_t on = 0, off = 0; ///< events in the cell
    std::uint32_t count() const {
        return on + off;
    }
};

/// Events of a window counted in (x, y, time-bin) cells.
class VoxelGrid {
public:
    /// Above this many events, only a sample is counted (and the counts are scaled up).
    static constexpr std::size_t kMaxEventsCounted = 4'000'000;

    /// Replaces the content. If more than `max_voxels` cells are occupied, keeps the fullest ones.
    void build(const EventWindow &window, int width, int height, const VoxelSettings &settings,
               std::size_t max_voxels);

    const std::vector<Voxel> &voxels() const {
        return voxels_;
    }
    std::size_t occupied() const { ///< cells with at least min_events, including any over max_voxels
        return occupied_;
    }
    std::uint32_t max_count() const { ///< events in the fullest cell
        return max_count_;
    }
    std::size_t stride() const { ///< 1 = every event counted; n = about one in n
        return stride_;
    }
    const VoxelSettings &settings() const { ///< as used by the last build()
        return settings_;
    }

private:
    VoxelSettings settings_;
    std::vector<std::uint32_t> counts_; ///< OFF, ON per cell
    std::vector<Voxel> voxels_;
    std::size_t occupied_    = 0;
    std::uint32_t max_count_ = 0;
    std::size_t stride_      = 1;
};

} // namespace eb
