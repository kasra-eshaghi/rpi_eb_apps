#include "eb_engine/point_set.h"

#include <algorithm>

namespace eb {

void PointSet::build(const EventWindow &window, int width, int height, std::size_t max_points) {
    total  = window.size();
    stride = sampling_stride(total, max_points);
    points.clear();
    points.reserve(total / stride + window.ranges.size());
    const double scale = 65535.0 / static_cast<double>(std::max<Metavision::timestamp>(1, window.duration()));
    for_each_sampled(window, stride, [&](const Metavision::EventCD &ev) {
        if (ev.x < width && ev.y < height) {
            const double t = std::clamp(static_cast<double>(ev.t - window.t_begin) * scale, 0.0, 65535.0);
            points.push_back({ev.x, ev.y, static_cast<std::uint16_t>(t), static_cast<std::uint16_t>(ev.p ? 1 : 0)});
        }
    });
}

} // namespace eb
