#pragma once

#include <cstdint>
#include <vector>

#include <metavision/sdk/base/events/event_cd.h>

#include "eb_engine/event_window.h"

namespace eb {

struct Rgba {
    std::uint8_t r = 0, g = 0, b = 0, a = 255;
    bool operator==(const Rgba &o) const {
        return r == o.r && g == o.g && b == o.b && a == o.a;
    }
};

/// Colours for drawing events.
struct EventColors {
    Rgba background, on, off;
};

/// OpenEB's built-in palettes (same as metavision_viewer / CDFrameGenerator).
enum class EventPalette { Dark, Light, CoolWarm, Gray };
EventColors palette_colors(EventPalette palette);

/// RGBA image of a set of events: each pixel that had an event takes the ON or OFF colour of
/// its latest event, the rest is background. Row-major, top row first, 4 bytes per pixel.
class EventFrame {
public:
    EventFrame(int width = 0, int height = 0);

    void resize(int width, int height);
    void clear(Rgba background);
    /// Draws the events in order; events outside the frame are ignored.
    void draw(const Metavision::EventCD *begin, const Metavision::EventCD *end, Rgba on, Rgba off);
    /// Draws all events of a window, oldest first.
    void draw(const EventWindow &window, Rgba on, Rgba off);

    int width() const {
        return width_;
    }
    int height() const {
        return height_;
    }
    const std::vector<std::uint8_t> &rgba() const {
        return rgba_;
    }
    Rgba pixel(int x, int y) const;

private:
    int width_ = 0, height_ = 0;
    std::vector<std::uint8_t> rgba_;
};

} // namespace eb
