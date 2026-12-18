#include "eb_engine/time_surface.h"

#include <algorithm>

namespace eb {
namespace {

/// "No event yet": far in the past, but safe to subtract from any timestamp.
constexpr Metavision::timestamp kNever = -(Metavision::timestamp(1) << 60);

} // namespace

TimeSurface::TimeSurface(int width, int height) {
    resize(width, height);
}

void TimeSurface::resize(int width, int height) {
    width_  = std::max(0, width);
    height_ = std::max(0, height);
    last_t_.create(height_, width_, 1);
    rgba_.assign(static_cast<std::size_t>(width_) * height_ * 4, 0);
    gray_ = cv::Mat::zeros(height_, width_, CV_8UC1);
    reset();
}

void TimeSurface::reset() {
    last_t_.set_to(kNever);
    covered_begin_ = covered_end_ = 0;
}

void TimeSurface::update(const EventWindow &window, Colormap map) {
    if (width_ == 0 || height_ == 0) {
        return;
    }
    // Continue from the previous window if this one starts inside what is covered and ends
    // later; otherwise (gap, clock restarted, longer window) start over.
    if (window.t_end < covered_end_ || window.t_begin > covered_end_ || window.t_begin < covered_begin_) {
        reset();
        covered_begin_ = window.t_begin;
        covered_end_   = window.t_begin;
    }
    Metavision::timestamp newest = window.t_end - 1;
    for (const auto &[b, e] : window.ranges) {
        const auto *first =
            std::lower_bound(b, e, covered_end_, [](const Metavision::EventCD &ev, Metavision::timestamp t) { return ev.t < t; });
        for (const auto *ev = first; ev != e; ++ev) {
            if (ev->x < width_ && ev->y < height_) {
                last_t_.at(ev->y, ev->x) = ev->t;
            }
        }
        newest = std::max(newest, (e - 1)->t); // packets cut by count include t_end itself
    }
    covered_end_ = window.t_end;

    last_t_.generate_img_time_surface_collapsing_channels(
        newest, std::max<Metavision::timestamp>(1, newest - window.t_begin), gray_);
    const auto &lut = colormap_lut(map);
    std::uint8_t *out = rgba_.data();
    for (int y = 0; y < height_; ++y) {
        const std::uint8_t *row = gray_.ptr<std::uint8_t>(y);
        for (int x = 0; x < width_; ++x, out += 4) {
            const Rgba &c = lut[row[x]];
            out[0]        = c.r;
            out[1]        = c.g;
            out[2]        = c.b;
            out[3]        = 255;
        }
    }
}

std::uint8_t TimeSurface::value(int x, int y) const {
    return gray_.at<std::uint8_t>(y, x);
}

} // namespace eb
