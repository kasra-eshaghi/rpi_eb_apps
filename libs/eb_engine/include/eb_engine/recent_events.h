#pragma once

#include <cstddef>
#include <deque>
#include <memory>
#include <mutex>
#include <vector>

#include <metavision/sdk/base/events/event_cd.h>
#include <metavision/sdk/base/utils/timestamp.h>

#include "eb_engine/event_window.h"

namespace eb {

/// Rolling history of the most recent events, for the "accumulation time + fps" display mode:
/// the producer (camera thread) pushes every buffer; the UI asks for the last N µs at its own
/// frame rate. Buffers are stored as shared, immutable chunks, so window() only copies pointers
/// under the lock and the camera thread is never held up by drawing.
///
/// Thread-safe.
class RecentEvents {
public:
    /// Default cap on stored events (320 MB), so a long history can't exhaust the Pi's memory
    /// during a burst.
    static constexpr std::size_t kDefaultMaxEvents = 20'000'000;

    explicit RecentEvents(std::size_t max_events = kDefaultMaxEvents) : max_events_(max_events) {}

    /// How much history to keep, in µs of camera time. 0 disables the history (push() does
    /// nothing) and frees it.
    void set_keep_us(Metavision::timestamp keep_us);
    Metavision::timestamp keep_us() const;
    bool enabled() const;

    /// Adds events (must come in time order). Copies them.
    void push(const Metavision::EventCD *begin, const Metavision::EventCD *end);

    /// The events of the last `duration_us`, ending at the newest event: [t_end - duration, t_end)
    /// with t_end = newest timestamp + 1. Empty window (t_begin = t_end = 0) if nothing was pushed.
    /// If the event cap already dropped part of that time, t_begin moves up to what is left.
    EventWindow window(Metavision::timestamp duration_us) const;

    /// Timestamp of the newest event pushed, -1 if none.
    Metavision::timestamp latest_t() const;

    void clear();

private:
    void prune_locked();

    mutable std::mutex mutex_;
    std::deque<std::shared_ptr<const EventWindow::Buffer>> chunks_; ///< each non-empty, in time order
    Metavision::timestamp keep_us_ = 0;
    Metavision::timestamp latest_  = -1;
    const std::size_t max_events_;
    std::size_t stored_                   = 0;  ///< events in chunks_
    Metavision::timestamp capped_before_ = -1; ///< history before this time was dropped by the event cap
};

} // namespace eb
