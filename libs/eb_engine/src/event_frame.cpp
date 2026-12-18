#include "eb_engine/event_frame.h"

#include <cmath>

#include <metavision/sdk/core/utils/colors.h>

namespace eb {
namespace {

Rgba to_rgba(const Metavision::RGBColor &c) {
    auto u8 = [](double v) { return static_cast<std::uint8_t>(std::lround(std::fmin(std::fmax(v, 0.0), 1.0) * 255.0)); };
    return {u8(c.r), u8(c.g), u8(c.b), 255};
}

} // namespace

EventColors palette_colors(EventPalette palette) {
    Metavision::ColorPalette p = Metavision::ColorPalette::Dark;
    switch (palette) {
    case EventPalette::Dark:
        p = Metavision::ColorPalette::Dark;
        break;
    case EventPalette::Light:
        p = Metavision::ColorPalette::Light;
        break;
    case EventPalette::CoolWarm:
        p = Metavision::ColorPalette::CoolWarm;
        break;
    case EventPalette::Gray:
        p = Metavision::ColorPalette::Gray;
        break;
    }
    using Metavision::ColorType;
    return {to_rgba(Metavision::get_color(p, ColorType::Background)),
            to_rgba(Metavision::get_color(p, ColorType::Positive)),
            to_rgba(Metavision::get_color(p, ColorType::Negative))};
}

EventFrame::EventFrame(int width, int height) {
    resize(width, height);
}

void EventFrame::resize(int width, int height) {
    width_  = width > 0 ? width : 0;
    height_ = height > 0 ? height : 0;
    rgba_.assign(static_cast<std::size_t>(width_) * height_ * 4, 0);
}

void EventFrame::clear(Rgba bg) {
    for (std::size_t i = 0; i < rgba_.size(); i += 4) {
        rgba_[i]     = bg.r;
        rgba_[i + 1] = bg.g;
        rgba_[i + 2] = bg.b;
        rgba_[i + 3] = bg.a;
    }
}

void EventFrame::draw(const Metavision::EventCD *begin, const Metavision::EventCD *end, Rgba on, Rgba off) {
    for (auto *ev = begin; ev != end; ++ev) {
        if (ev->x >= width_ || ev->y >= height_) {
            continue;
        }
        const Rgba &c   = ev->p ? on : off;
        std::uint8_t *px = &rgba_[(static_cast<std::size_t>(ev->y) * width_ + ev->x) * 4];
        px[0]           = c.r;
        px[1]           = c.g;
        px[2]           = c.b;
        px[3]           = c.a;
    }
}

void EventFrame::draw(const EventWindow &window, Rgba on, Rgba off) {
    for (const auto &[b, e] : window.ranges) {
        draw(b, e, on, off);
    }
}

Rgba EventFrame::pixel(int x, int y) const {
    const std::uint8_t *px = &rgba_[(static_cast<std::size_t>(y) * width_ + x) * 4];
    return {px[0], px[1], px[2], px[3]};
}

} // namespace eb
