#pragma once

#include <cstddef>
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

} // namespace eb
