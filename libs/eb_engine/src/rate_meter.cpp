#include "eb_engine/rate_meter.h"

#include <algorithm>

namespace eb {

void RateMeter::add(std::uint64_t count, double now_s) {
    if (start_s_ < 0.0) {
        start_s_ = now_s;
    }
    samples_.emplace_back(now_s, count);
    sum_ += count;
    prune(now_s);
}

double RateMeter::rate(double now_s) {
    if (start_s_ < 0.0) {
        return 0.0;
    }
    prune(now_s);
    // Short after the first sample the window is only partly filled; don't divide by ~0.
    const double span = std::clamp(now_s - start_s_, 0.1, window_s_);
    return static_cast<double>(sum_) / span;
}

void RateMeter::reset() {
    samples_.clear();
    sum_     = 0;
    start_s_ = -1.0;
}

void RateMeter::prune(double now_s) {
    while (!samples_.empty() && samples_.front().first <= now_s - window_s_) {
        sum_ -= samples_.front().second;
        samples_.pop_front();
    }
}

} // namespace eb
