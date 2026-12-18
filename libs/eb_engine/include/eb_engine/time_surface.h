#pragma once

#include <cstdint>
#include <vector>

#include <metavision/sdk/base/utils/timestamp.h>
#include <metavision/sdk/core/utils/mostrecent_timestamp_buffer.h>

#include "eb_engine/colormap.h"
#include "eb_engine/event_window.h"

namespace eb {

/// Time surface: each pixel's colour shows how recently it had an event (either polarity), from
/// the top of the colour map (at the window's end) to the bottom (at its start, or no event).
class TimeSurface {
public:
    TimeSurface(int width = 0, int height = 0);

    void resize(int width, int height);
    /// Forgets all events (e.g. when the source changes or its clock restarts).
    void reset();

    /// Draws the window. Successive overlapping windows only cost their new events.
    void update(const EventWindow &window, Colormap map);

    int width() const {
        return width_;
    }
    int height() const {
        return height_;
    }
    /// RGBA image, row-major, top row first.
    const std::vector<std::uint8_t> &rgba() const {
        return rgba_;
    }
    /// Recency of a pixel in the last window: 255 = newest, 0 = oldest or no event.
    std::uint8_t value(int x, int y) const;

private:
    int width_ = 0, height_ = 0;
    Metavision::MostRecentTimestampBuffer last_t_; ///< latest event time per pixel
    // last_t_ covers the events in [covered_begin_, covered_end_); empty if both are 0.
    Metavision::timestamp covered_begin_ = 0, covered_end_ = 0;
    cv::Mat gray_;
    std::vector<std::uint8_t> rgba_;
};

} // namespace eb
