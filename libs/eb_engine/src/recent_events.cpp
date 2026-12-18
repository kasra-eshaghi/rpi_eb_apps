#include "eb_engine/recent_events.h"

#include <algorithm>

namespace eb {

void RecentEvents::set_keep_us(Metavision::timestamp keep_us) {
    std::lock_guard<std::mutex> lock(mutex_);
    keep_us_ = std::max<Metavision::timestamp>(0, keep_us);
    if (keep_us_ == 0) {
        chunks_.clear();
        latest_ = capped_before_ = -1;
        stored_                  = 0;
    } else {
        prune_locked();
    }
}

Metavision::timestamp RecentEvents::keep_us() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return keep_us_;
}

bool RecentEvents::enabled() const {
    return keep_us() > 0;
}

void RecentEvents::push(const Metavision::EventCD *begin, const Metavision::EventCD *end) {
    if (begin == end) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (keep_us_ == 0) {
            return;
        }
    }
    // Copy outside the lock.
    auto chunk = std::make_shared<const EventWindow::Buffer>(begin, end);
    std::lock_guard<std::mutex> lock(mutex_);
    if (keep_us_ == 0) {
        return;
    }
    latest_ = std::max(latest_, chunk->back().t);
    stored_ += chunk->size();
    chunks_.push_back(std::move(chunk));
    prune_locked();
}

void RecentEvents::prune_locked() {
    // Drop whole chunks whose newest event is older than the history to keep.
    const Metavision::timestamp oldest_needed = latest_ - keep_us_;
    while (!chunks_.empty() && chunks_.front()->back().t < oldest_needed) {
        stored_ -= chunks_.front()->size();
        chunks_.pop_front();
    }
    // Event cap; always keep the newest chunk.
    while (stored_ > max_events_ && chunks_.size() > 1) {
        stored_ -= chunks_.front()->size();
        chunks_.pop_front();
        capped_before_ = chunks_.front()->front().t;
    }
}

EventWindow RecentEvents::window(Metavision::timestamp duration_us) const {
    EventWindow w;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (latest_ < 0) {
            return w;
        }
        w.t_end   = latest_ + 1;
        w.t_begin = w.t_end - std::max<Metavision::timestamp>(1, duration_us);
        w.t_begin = std::min(std::max(w.t_begin, capped_before_), w.t_end);
        // Newest chunks first, until one ends before the window.
        for (auto it = chunks_.rbegin(); it != chunks_.rend() && (*it)->back().t >= w.t_begin; ++it) {
            w.owners.push_back(*it);
        }
    }
    std::reverse(w.owners.begin(), w.owners.end());
    for (const auto &c : w.owners) {
        const auto *b = c->data(), *e = c->data() + c->size();
        const auto *first =
            std::lower_bound(b, e, w.t_begin, [](const Metavision::EventCD &ev, Metavision::timestamp t) { return ev.t < t; });
        if (first != e) {
            w.ranges.emplace_back(first, e);
        }
    }
    return w;
}

Metavision::timestamp RecentEvents::latest_t() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return latest_;
}

void RecentEvents::clear() {
    std::lock_guard<std::mutex> lock(mutex_);
    chunks_.clear();
    latest_ = capped_before_ = -1;
    stored_                  = 0;
}

} // namespace eb
