#pragma once

#include <cstdint>
#include <deque>
#include <utility>

namespace eb {

/// Counts per second over a sliding time window (e.g. events/s, frames/s).
/// Times are in seconds from any monotonic clock. Not thread-safe.
class RateMeter {
public:
    explicit RateMeter(double window_s = 1.0) : window_s_(window_s) {}

    void add(std::uint64_t count, double now_s);

    /// Average rate over the last window (or since the first add(), if that is more recent).
    double rate(double now_s);

    void reset();

private:
    void prune(double now_s);

    double window_s_;
    double start_s_ = -1.0; ///< time of the first add() since reset, -1 if none
    std::deque<std::pair<double, std::uint64_t>> samples_;
    std::uint64_t sum_ = 0;
};

} // namespace eb
