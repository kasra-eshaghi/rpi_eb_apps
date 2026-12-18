#include "eb_engine/event_window.h"

namespace eb {

std::size_t EventWindow::size() const {
    std::size_t n = 0;
    for (const auto &r : ranges) {
        n += static_cast<std::size_t>(r.second - r.first);
    }
    return n;
}

EventWindow EventWindow::from_slice(const std::shared_ptr<const EventSlice> &slice) {
    EventWindow w;
    if (!slice) {
        return w;
    }
    // Aliasing constructor: points at slice->events, keeps the whole slice alive.
    std::shared_ptr<const Buffer> events(slice, &slice->events);
    if (!events->empty()) {
        w.ranges.emplace_back(events->data(), events->data() + events->size());
    }
    w.owners.push_back(std::move(events));
    w.t_begin = slice->t_begin;
    w.t_end   = slice->t_end;
    return w;
}

} // namespace eb
