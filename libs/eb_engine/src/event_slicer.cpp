#include "eb_engine/event_slicer.h"

#include <algorithm>

namespace eb {

SliceSettings SliceSettings::clamped() const {
    SliceSettings s = *this;
    s.duration_us   = std::clamp(duration_us, kMinDurationUs, kMaxDurationUs);
    s.count         = std::clamp(count, kMinCount, kMaxCount);
    return s;
}

EventSlicer::EventSlicer(SliceCallback on_slice, const SliceSettings &settings) :
    on_slice_(std::move(on_slice)), settings_(settings.clamped()) {
    reslicer_.set_on_new_slice_callback(
        [this](Reslicer::ConditionStatus status, Metavision::timestamp ts, std::size_t n) { on_new_slice(status, ts, n); });
    current_ = std::make_shared<EventSlice>();
}

void EventSlicer::set_settings(const SliceSettings &settings) {
    std::lock_guard<std::mutex> lock(settings_mutex_);
    settings_         = settings.clamped();
    settings_changed_ = true;
}

SliceSettings EventSlicer::settings() const {
    std::lock_guard<std::mutex> lock(settings_mutex_);
    return settings_;
}

EventSlicer::Reslicer::Condition EventSlicer::to_condition(const SliceSettings &s) {
    switch (s.mode) {
    case SliceSettings::Mode::ByCount:
        return Reslicer::Condition::make_n_events(s.count);
    case SliceSettings::Mode::Mixed:
        return Reslicer::Condition::make_mixed(s.duration_us, s.count);
    case SliceSettings::Mode::ByTime:
    default:
        return Reslicer::Condition::make_n_us(s.duration_us);
    }
}

void EventSlicer::process(const Metavision::EventCD *begin, const Metavision::EventCD *end) {
    {
        std::lock_guard<std::mutex> lock(settings_mutex_);
        if (settings_changed_) {
            settings_changed_ = false;
            const auto cond   = to_condition(settings_);
            active_duration_  = cond.is_tracking_duration() ? cond.delta_ts : 0;
            // May close the current slice right away if the new condition is stricter.
            reslicer_.set_slicing_condition(cond);
        }
    }
    reslicer_.process_events(begin, end, [this](const Metavision::EventCD *b, const Metavision::EventCD *e) {
        current_->events.insert(current_->events.end(), b, e);
    });
}

void EventSlicer::reset() {
    reslicer_.reset();
    current_    = std::make_shared<EventSlice>();
    next_index_ = 0;
    prev_end_   = -1;
}

void EventSlicer::on_new_slice(Reslicer::ConditionStatus status, Metavision::timestamp ts, std::size_t /*n_events*/) {
    auto slice   = std::move(current_);
    slice->index = next_index_++;
    slice->t_end = ts;
    if (status == Reslicer::ConditionStatus::MET_N_US && active_duration_ > 0) {
        slice->t_begin = ts - active_duration_;
    } else if (prev_end_ >= 0) {
        slice->t_begin = prev_end_;
    } else {
        slice->t_begin = slice->events.empty() ? ts : slice->events.front().t;
    }
    slice->closed_by_count = status == Reslicer::ConditionStatus::MET_N_EVENTS;
    prev_end_              = ts;

    // Start the next slice with room for about as many events as this one had.
    current_ = std::make_shared<EventSlice>();
    current_->events.reserve(slice->events.size());

    if (on_slice_) {
        on_slice_(std::move(slice));
    }
}

} // namespace eb
