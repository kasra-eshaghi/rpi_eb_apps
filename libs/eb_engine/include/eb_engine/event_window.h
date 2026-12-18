#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

#include <metavision/sdk/base/events/event_cd.h>
#include <metavision/sdk/base/utils/timestamp.h>

#include "eb_engine/event_slicer.h"

namespace eb {

/// A set of events to draw as one frame, in time order, possibly spread over several buffers.
/// Holds shared ownership of the buffers, so it stays valid while the camera keeps streaming.
struct EventWindow {
    using Buffer = std::vector<Metavision::EventCD>;
    using Range  = std::pair<const Metavision::EventCD *, const Metavision::EventCD *>;

    std::vector<std::shared_ptr<const Buffer>> owners; ///< keeps `ranges` alive
    std::vector<Range> ranges;                         ///< events to draw, oldest first
    Metavision::timestamp t_begin = 0;                 ///< time range covered, µs: [t_begin, t_end)
    Metavision::timestamp t_end   = 0;

    std::size_t size() const;
    bool empty() const {
        return ranges.empty();
    }
    Metavision::timestamp duration() const {
        return t_end - t_begin;
    }

    /// The events of one slice (shares ownership of the slice).
    static EventWindow from_slice(const std::shared_ptr<const EventSlice> &slice);
};

/// Calls fn(event) for about one event in `stride` (all of them if stride <= 1), oldest first.
/// One event is picked at a pseudo-random place in each run of `stride`: the sensor sends events
/// in groups of neighbouring pixels, so a fixed step would keep hitting the same columns.
template <typename Fn>
void for_each_sampled(const EventWindow &window, std::size_t stride, Fn &&fn) {
    if (stride <= 1) {
        for (const auto &[b, e] : window.ranges) {
            for (const auto *ev = b; ev != e; ++ev) {
                fn(*ev);
            }
        }
        return;
    }
    std::uint32_t rng = 0x9E3779B9u; // fixed seed: the same window always gives the same picture
    for (const auto &[b, e] : window.ranges) {
        const auto n = static_cast<std::size_t>(e - b);
        for (std::size_t i = 0; i < n; i += stride) {
            rng = rng * 1664525u + 1013904223u;
            fn(b[i + (rng >> 8) % std::min(stride, n - i)]);
        }
    }
}

/// Smallest stride that keeps n_events / stride at or below max_events.
inline std::size_t sampling_stride(std::size_t n_events, std::size_t max_events) {
    max_events = std::max<std::size_t>(1, max_events);
    return std::max<std::size_t>(1, (n_events + max_events - 1) / max_events);
}

} // namespace eb
