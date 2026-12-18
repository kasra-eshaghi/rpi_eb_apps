#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <vector>

#include <metavision/sdk/base/events/event_cd.h>
#include <metavision/sdk/base/utils/timestamp.h>
#include <metavision/sdk/core/algorithms/event_buffer_reslicer_algorithm.h>

namespace eb {

/// How the event stream is cut into packets ("slices"); one slice becomes one displayed frame.
struct SliceSettings {
    enum class Mode { ByTime, ByCount, Mixed };

    static constexpr Metavision::timestamp kMinDurationUs = 100;     ///< smaller slices flood the pipeline
    static constexpr Metavision::timestamp kMaxDurationUs = 10'000'000;
    static constexpr std::size_t kMinCount                = 1;
    static constexpr std::size_t kMaxCount                = 50'000'000;

    Mode mode                        = Mode::ByTime;
    Metavision::timestamp duration_us = 33'000; ///< used by ByTime and Mixed
    std::size_t count                 = 100'000; ///< used by ByCount and Mixed (Mixed: cap per slice)

    /// Copy with duration and count clamped to the allowed ranges.
    SliceSettings clamped() const;
    bool operator==(const SliceSettings &o) const {
        return mode == o.mode && duration_us == o.duration_us && count == o.count;
    }
    bool operator!=(const SliceSettings &o) const {
        return !(*this == o);
    }
};

/// One packet of events.
struct EventSlice {
    std::uint64_t index = 0;              ///< 0, 1, 2, ... since the slicer was created or reset
    Metavision::timestamp t_begin = 0;    ///< start of the time range covered, µs (inclusive)
    Metavision::timestamp t_end   = 0;    ///< end of the time range, µs: see EventSlicer
    bool closed_by_count = false;         ///< true if the event-count limit ended this slice
    std::vector<Metavision::EventCD> events;
};

/// Cuts a stream of event buffers into EventSlices, using OpenEB's EventBufferReslicerAlgorithm
/// (the algorithm behind Metavision::CameraStreamSlicer).
///
/// Time ranges: a slice ended by time covers [t_end - duration, t_end). A slice ended by
/// count covers [previous slice's t_end, its last event's time]. In time mode a gap in the
/// stream produces empty slices, one per elapsed duration.
///
/// process() and reset() must be called from one thread (OpenEB's event thread);
/// set_settings() may be called from any thread and takes effect at the next process().
class EventSlicer {
public:
    using SliceCallback = std::function<void(std::shared_ptr<EventSlice>)>;

    explicit EventSlicer(SliceCallback on_slice, const SliceSettings &settings = SliceSettings());

    void set_settings(const SliceSettings &settings);
    SliceSettings settings() const;

    void process(const Metavision::EventCD *begin, const Metavision::EventCD *end);

    /// Drops the slice in progress and starts again (e.g. after switching source).
    void reset();

private:
    using Reslicer = Metavision::EventBufferReslicerAlgorithm;

    static Reslicer::Condition to_condition(const SliceSettings &s);
    void on_new_slice(Reslicer::ConditionStatus status, Metavision::timestamp ts, std::size_t n_events);

    SliceCallback on_slice_;
    Reslicer reslicer_;
    std::shared_ptr<EventSlice> current_;
    std::uint64_t next_index_             = 0;
    Metavision::timestamp prev_end_       = -1; ///< t_end of the previous slice, -1 if none
    Metavision::timestamp active_duration_ = 0; ///< duration of the condition in use

    mutable std::mutex settings_mutex_;
    SliceSettings settings_;      ///< latest requested settings (guarded)
    bool settings_changed_ = true; ///< guarded
};

} // namespace eb
