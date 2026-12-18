#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "eb_engine/event_window.h"

namespace eb {

/// One event as a 3D point. Packed (8 bytes) so it can go to the GPU as is.
struct EventPoint {
    std::uint16_t x, y;
    std::uint16_t t; ///< position in the window: 0 = t_begin, 65535 = t_end
    std::uint16_t p; ///< 1 = ON, 0 = OFF
};

/// The events of a window as (x, y, t) points, subsampled if there are too many.
struct PointSet {
    std::vector<EventPoint> points;
    std::size_t total  = 0; ///< events in the window
    std::size_t stride = 1; ///< 1 = every event is a point; n = about one event in n

    /// Replaces the content; events outside width x height are left out.
    void build(const EventWindow &window, int width, int height, std::size_t max_points);
};

} // namespace eb
