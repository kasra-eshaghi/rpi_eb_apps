#include "eb_engine/file_player.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <deque>
#include <exception>
#include <limits>

namespace eb {
namespace {

using Metavision::EventCD;
using Metavision::timestamp;

constexpr timestamp kMinTime = std::numeric_limits<timestamp>::min() / 4; ///< "before everything"
constexpr timestamp kMaxTime = std::numeric_limits<timestamp>::max() / 4;
/// Events are kept in blocks of about this size.
constexpr std::size_t kBlockEvents = 65'536;
/// Jumps forward shorter than this read on instead of seeking.
constexpr timestamp kReadOnUs = 200'000;

/// Thrown inside the worker when a newer request made the current work useless.
struct Aborted {};

bool same(const PlaybackSettings &a, const PlaybackSettings &b) {
    return a.mode == b.mode && a.slice == b.slice && a.accumulation_us == b.accumulation_us &&
           a.advance_us == b.advance_us;
}

} // namespace

// ---------------------------------------------------------------------------------------------
// Store: a contiguous part of the recording in memory, extended by reading on or seeking
// ---------------------------------------------------------------------------------------------

class FilePlayer::Store {
public:
    Store(const std::filesystem::path &path, const std::atomic<std::uint64_t> &generation) :
        path_(path), generation_(generation), file_(std::make_unique<EventFile>(path, true)) {}

    const FileInfo &info() const {
        return file_->info();
    }
    void begin_work(std::uint64_t generation) {
        work_ = generation;
    }

    /// Makes every event in [from, to) available, unless the end of the file comes first (or the
    /// event cap dropped the oldest ones).
    void ensure(timestamp from, timestamp to) {
        // Events the cap dropped are not read again while moving forward: it would drop them again.
        const bool capped = lo_ == capped_to_ && from >= last_from_;
        if ((from < lo_ && !capped) || (from > hi_ && hi_ > kMinTime)) {
            reposition(from);
        }
        last_from_ = from;
        while (!eof_ && hi_ < to) {
            read_block(to, kBlockEvents);
        }
    }

    /// Reads on until an event at or after `until` is seen, `max_events` were added, or the end.
    void read_block(timestamp until, std::size_t max_events) {
        block_.clear();
        max_events = std::min(max_events, kBlockEvents);
        while (block_.size() < max_events && hi_ < until && !eof_) {
            if (generation_ != work_) {
                publish();
                throw Aborted{};
            }
            bool more = false;
            try {
                more = file_->read(block_);
            } catch (...) {
                eof_ = true;
                publish();
                throw;
            }
            if (!block_.empty()) {
                hi_ = std::max(hi_, block_.back().t);
                if (block_.back().t < drop_before_) {
                    block_.clear();
                }
            }
            eof_ = !more;
        }
        publish();
    }

    /// Forgets events older than t.
    void prune(timestamp t) {
        while (!blocks_.empty() && blocks_.front()->back().t < t) {
            drop_front();
        }
    }

    std::size_t size() const {
        return stored_;
    }
    bool eof() const {
        return eof_;
    }
    /// Newest event time read; at eof() the time of the last event (very small if there is none).
    timestamp newest() const {
        return hi_;
    }
    timestamp oldest_complete() const {
        return lo_;
    }

    /// Index (in the events held) of the first event at or after t.
    std::size_t index_of(timestamp t) const {
        std::size_t base = 0;
        for (const auto &b : blocks_) {
            if (b->back().t >= t) {
                const auto it = std::lower_bound(b->begin(), b->end(), t,
                                                 [](const EventCD &ev, timestamp v) { return ev.t < v; });
                return base + static_cast<std::size_t>(it - b->begin());
            }
            base += b->size();
        }
        return base;
    }
    timestamp time_at(std::size_t i) const {
        for (const auto &b : blocks_) {
            if (i < b->size()) {
                return (*b)[i].t;
            }
            i -= b->size();
        }
        return kMaxTime;
    }
    /// Events [first, last) as a window; shares the memory.
    EventWindow window(std::size_t first, std::size_t last, timestamp t_begin, timestamp t_end) const {
        EventWindow w;
        w.t_begin        = t_begin;
        w.t_end          = t_end;
        std::size_t base = 0;
        for (const auto &b : blocks_) {
            const std::size_t i0 = std::max(first, base), i1 = std::min(last, base + b->size());
            if (i0 < i1) {
                w.owners.push_back(b);
                w.ranges.emplace_back(b->data() + (i0 - base), b->data() + (i1 - base));
            }
            base += b->size();
        }
        return w;
    }

    EventFile::SeekState seek_state() const {
        return (indexed_ ? indexed_ : file_)->seek_state();
    }
    /// End of the recording as far as the file itself tells, -1 if unknown.
    timestamp end_time() const {
        const auto &f     = indexed_ ? indexed_ : file_;
        const timestamp d = f->stored_duration();
        if (d >= 0) {
            return d + 1;
        }
        return f->seek_state() == EventFile::SeekState::Ready ? f->seek_max() + 1 : -1;
    }

private:
    void publish() {
        if (block_.empty()) {
            return;
        }
        const auto first = std::lower_bound(block_.begin(), block_.end(), drop_before_,
                                            [](const EventCD &ev, timestamp v) { return ev.t < v; });
        if (first != block_.end()) {
            blocks_.push_back(std::make_shared<const EventWindow::Buffer>(first, block_.end()));
            stored_ += blocks_.back()->size();
        }
        block_.clear();
        while (stored_ > kMaxFrameEvents + 1'000'000 && blocks_.size() > 1) {
            drop_front();
            capped_to_ = lo_;
        }
    }

    void drop_front() {
        lo_ = std::max(lo_, blocks_.front()->back().t + 1);
        stored_ -= blocks_.front()->size();
        blocks_.pop_front();
    }

    /// Continues reading at time t (events before t are left out).
    void reposition(timestamp t) {
        const bool forward = t >= lo_;
        if (!(forward && (eof_ || t - hi_ < kReadOnUs))) {
            auto &seekable = indexed_ ? indexed_ : file_;
            if (seekable->seek(t)) {
                if (indexed_) {
                    file_ = std::move(indexed_);
                }
                hi_  = kMinTime;
                eof_ = false;
            } else if (!forward) {
                // No seeking to there: read the file from the start again. A file whose index is
                // ready or still being built is kept aside for the next seek.
                if (!indexed_ && file_->seek_state() != EventFile::SeekState::Unsupported) {
                    indexed_ = std::move(file_);
                }
                file_ = std::make_unique<EventFile>(path_, false);
                hi_   = kMinTime;
                eof_  = false;
            }
        }
        blocks_.clear();
        stored_      = 0;
        lo_          = t;
        drop_before_ = t;
    }

    const std::filesystem::path path_;
    const std::atomic<std::uint64_t> &generation_;
    std::uint64_t work_ = 0;

    std::unique_ptr<EventFile> file_;    ///< the one being read
    std::unique_ptr<EventFile> indexed_; ///< set while file_ has no index: the one to seek in

    std::deque<std::shared_ptr<const EventWindow::Buffer>> blocks_; ///< none empty, in time order
    std::size_t stored_ = 0;
    EventWindow::Buffer block_; ///< being read
    timestamp lo_          = kMinTime; ///< no event at or after lo_ (and up to hi_) is missing
    timestamp hi_          = kMinTime; ///< newest event time read; events before it are all read
    timestamp drop_before_ = kMinTime;
    timestamp last_from_   = kMinTime; ///< start of the last range asked for
    timestamp capped_to_   = kMaxTime; ///< lo_ as last raised by the event cap
    bool eof_              = false;
};

// ---------------------------------------------------------------------------------------------
// Frames
// ---------------------------------------------------------------------------------------------

std::optional<FilePlayer::Prepared> FilePlayer::make_next(Store &store, const PlaybackSettings &s,
                                                          const Cursor &from) const {
    Prepared p;
    p.start = from;

    if (s.mode == PlaybackSettings::Mode::Accumulation) {
        const double step = from.fraction + std::max(1.0, s.advance_us);
        const auto whole  = static_cast<timestamp>(std::floor(step));
        p.after           = {from.t + whole, 0, step - static_cast<double>(whole)};
        const timestamp t = p.after.t, acc = std::max<timestamp>(1, s.accumulation_us);
        store.ensure(std::min(t - acc, from.t), t);
        if (store.eof() && store.newest() < from.t) {
            return std::nullopt;
        }
        p.frame.window     = store.window(store.index_of(t - acc), store.index_of(t),
                                          std::min(std::max(t - acc, store.oldest_complete()), t), t);
        p.frame.position   = t;
        p.frame.advance_us = std::max(1.0, s.advance_us);
        return p;
    }

    const SliceSettings slice = s.slice.clamped();
    const bool by_time        = slice.mode != SliceSettings::Mode::ByCount;
    const bool by_count       = slice.mode != SliceSettings::Mode::ByTime;
    const timestamp t_limit   = by_time ? from.t + slice.duration_us : kMaxTime;
    const std::size_t n_limit = by_count ? std::min(slice.count, kMaxFrameEvents) : 0;

    store.ensure(from.t, by_count ? from.t : t_limit);
    const auto first = [&] {
        // The event cap may have dropped events after from.t, and the skipped ones with them.
        const std::size_t i = store.index_of(from.t);
        return store.oldest_complete() > from.t ? i : std::min(i + from.skip, store.size());
    };
    while (by_count && !store.eof() && store.newest() < t_limit && store.size() - first() < n_limit) {
        store.read_block(t_limit, n_limit - (store.size() - first()));
    }
    const std::size_t i0 = first();
    if (store.eof() && i0 >= store.size()) {
        return std::nullopt;
    }
    std::size_t i1 = by_time ? std::max(i0, store.index_of(t_limit)) : store.size();
    if (by_count && i1 - i0 >= n_limit) { // closed by count: ends at its last event
        i1                = i0 + n_limit;
        const timestamp t = store.time_at(i1 - 1);
        p.after           = {t, i1 - store.index_of(t), 0.0};
    } else if (by_time) {
        p.after = {t_limit, 0, 0.0};
    } else { // the rest of the file
        p.after = {store.newest() + 1, 0, 0.0};
    }
    p.frame.window     = store.window(i0, i1, std::min(std::max(from.t, store.oldest_complete()), p.after.t), p.after.t);
    p.frame.position   = p.after.t;
    p.frame.advance_us = static_cast<double>(p.after.t - from.t);
    return p;
}

std::optional<FilePlayer::Prepared> FilePlayer::make_seek(Store &store, const PlaybackSettings &s, timestamp t) const {
    const Cursor start{start_t_, 0, 0.0};
    if (t <= start_t_) {
        return make_next(store, s, start);
    }
    if (s.mode == PlaybackSettings::Mode::Accumulation) {
        PlaybackSettings exact = s;
        exact.advance_us       = 1.0; // a frame that ends exactly at t
        auto p                 = make_next(store, exact, {t - 1, 0, 0.0});
        if (!p && store.newest() > kMinTime) { // after the end: show the last frame
            p = make_next(store, exact, {store.newest(), 0, 0.0});
        }
        return p;
    }
    const SliceSettings slice = s.slice.clamped();
    if (slice.mode != SliceSettings::Mode::ByCount) {
        auto p = make_next(store, s, {std::max(start_t_, t - slice.duration_us), 0, 0.0});
        if (!p && store.newest() > kMinTime) {
            p = make_next(store, s, {std::max(start_t_, store.newest() + 1 - slice.duration_us), 0, 0.0});
        }
        return p;
    }
    if (auto p = make_next(store, s, {t, 0, 0.0})) {
        return p;
    }
    // By count, at the very end: the last `count` events.
    const timestamp last = store.newest();
    const std::size_t n  = std::min(slice.count, kMaxFrameEvents);
    if (last == kMinTime) {
        return std::nullopt;
    }
    for (timestamp span = 10'000;; span *= 4) {
        const timestamp from = std::max(start_t_, last - span);
        store.ensure(from, last + 1);
        if (store.size() >= n || from == start_t_) {
            const std::size_t i0 = store.size() - std::min(n, store.size());
            const timestamp t0   = store.time_at(i0);
            Prepared p;
            p.start          = {t0, i0 - store.index_of(t0), 0.0};
            p.after          = {last + 1, 0, 0.0};
            p.frame.window   = store.window(i0, store.size(), t0, last + 1);
            p.frame.position = last + 1;
            return p;
        }
    }
}

// ---------------------------------------------------------------------------------------------
// UI side
// ---------------------------------------------------------------------------------------------

FilePlayer::FilePlayer(const std::filesystem::path &path, const PlaybackSettings &settings) :
    path_(path), store_(std::make_unique<Store>(path, generation_)), settings_(settings) {
    info_    = store_->info();
    request_ = Request::Restart; // show the first frame
    worker_  = std::thread([this] { run(); });
    scanner_ = std::thread([this] { run_scan(); });
}

FilePlayer::~FilePlayer() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        quit_ = true;
        invalidate_locked();
    }
    stop_scan_ = true;
    worker_.join();
    scanner_.join();
}

void FilePlayer::invalidate_locked() {
    ++generation_;
    next_.reset();
    ended_ = false;
    wake_.notify_all();
}

std::optional<PlaybackFrame> FilePlayer::take(bool advance) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!next_ || (!next_->frame.jump && !advance)) {
        return std::nullopt;
    }
    PlaybackFrame frame = std::move(next_->frame);
    cursor_             = next_->after;
    shown_start_        = next_->start;
    have_shown_         = true;
    if (frame.jump) {
        request_ = Request::None;
    }
    next_.reset();
    wake_.notify_all();
    return frame;
}

void FilePlayer::set_settings(const PlaybackSettings &settings, bool redraw) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (same(settings, settings_)) {
        return;
    }
    if (redraw && have_shown_ && request_ == Request::None) {
        // The same mode: make the frame again from where it starts. Otherwise: the new kind of
        // frame, ending at the same time.
        request_   = settings.mode == settings_.mode ? Request::Redraw : Request::Seek;
        request_t_ = cursor_.t;
    }
    settings_ = settings;
    invalidate_locked();
}

void FilePlayer::seek(timestamp t) {
    std::lock_guard<std::mutex> lock(mutex_);
    request_   = Request::Seek;
    request_t_ = t;
    invalidate_locked();
}

void FilePlayer::restart() {
    std::lock_guard<std::mutex> lock(mutex_);
    request_ = Request::Restart;
    invalidate_locked();
}

bool FilePlayer::at_end() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return ended_ && !next_;
}

timestamp FilePlayer::position() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return cursor_.t;
}

EventFile::SeekState FilePlayer::seek_state() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return seek_state_;
}

timestamp FilePlayer::start_time() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return start_t_;
}

timestamp FilePlayer::end_time() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return scan_.done && scan_.last_t >= 0 ? scan_.last_t + 1 : end_t_;
}

FileScan FilePlayer::scan() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return scan_;
}

std::optional<std::string> FilePlayer::take_error() {
    std::lock_guard<std::mutex> lock(mutex_);
    auto e = std::move(error_);
    error_.reset();
    return e;
}

// ---------------------------------------------------------------------------------------------
// Threads
// ---------------------------------------------------------------------------------------------

void FilePlayer::run() {
    bool started = false; // start_t_ is known
    std::unique_lock<std::mutex> lock(mutex_);
    while (!quit_) {
        const bool has_work = !next_ && (!ended_ || request_ != Request::None);
        if (!has_work) {
            // Keep an eye on the seek index while it is being built.
            const auto state = store_->seek_state();
            if (state != seek_state_ || end_t_ < 0) {
                end_t_ = store_->end_time();
            }
            seek_state_ = state;
            if (state == EventFile::SeekState::Building) {
                wake_.wait_for(lock, std::chrono::milliseconds(50));
            } else {
                wake_.wait(lock);
            }
            continue;
        }

        const std::uint64_t generation = generation_;
        const PlaybackSettings s       = settings_;
        const Request request          = request_;
        const timestamp target         = request_t_;
        const Cursor cursor = cursor_, shown_start = shown_start_;
        const bool have_shown = have_shown_;
        lock.unlock();

        std::optional<Prepared> result;
        std::optional<std::string> error;
        bool aborted = false;
        try {
            store_->begin_work(generation);
            if (!started) {
                store_->read_block(kMaxTime, 1);
                const timestamp first = store_->size() > 0 ? store_->time_at(0) : 0;
                std::lock_guard<std::mutex> guard(mutex_);
                start_t_ = first; // only written here, so this thread may read it without the lock
                started  = true;
            }
            if (have_shown) {
                const bool acc = s.mode == PlaybackSettings::Mode::Accumulation;
                store_->prune(std::min(shown_start.t, acc ? cursor.t - s.accumulation_us : cursor.t));
            }
            switch (request) {
            case Request::None:
                result = make_next(*store_, s, cursor);
                break;
            case Request::Restart:
                result = make_seek(*store_, s, start_t_);
                break;
            case Request::Seek:
                result = make_seek(*store_, s, target);
                break;
            case Request::Redraw:
                result = s.mode == PlaybackSettings::Mode::Accumulation ? make_seek(*store_, s, cursor.t)
                                                                        : make_next(*store_, s, shown_start);
                break;
            }
            if (result && request != Request::None) {
                result->frame.jump       = true;
                result->frame.advance_us = 0.0;
            }
        } catch (const Aborted &) {
            aborted = true;
        } catch (const std::exception &e) {
            error = e.what();
        }

        lock.lock();
        if (aborted || generation != generation_) {
            continue; // something newer was asked for
        }
        if (error) {
            error_ = std::move(error);
        }
        if (result) {
            next_ = std::move(result);
        } else {
            ended_   = true;
            request_ = Request::None;
        }
    }
}

void FilePlayer::run_scan() {
    FileScan s;
    try {
        EventFile file(path_, false);
        const double size        = static_cast<double>(std::max<std::uintmax_t>(1, file.info().size_bytes));
        const timestamp duration = file.stored_duration();
        std::vector<EventCD> events;
        auto last_report = std::chrono::steady_clock::now();
        bool more        = true;
        while (more && !stop_scan_) {
            events.clear();
            more = file.read(events);
            for (const auto &ev : events) {
                s.on_events += ev.p ? 1 : 0;
            }
            if (!events.empty()) {
                s.events += events.size();
                s.first_t = s.first_t < 0 ? events.front().t : s.first_t;
                s.last_t  = std::max(s.last_t, events.back().t);
            }
            const auto now = std::chrono::steady_clock::now();
            if (now - last_report > std::chrono::milliseconds(50)) {
                last_report      = now;
                const double pos = duration > 0 ? static_cast<double>(s.last_t) / static_cast<double>(duration)
                                                : static_cast<double>(file.bytes_read()) / size;
                s.progress       = static_cast<float>(std::clamp(pos, 0.0, 1.0));
                std::lock_guard<std::mutex> lock(mutex_);
                scan_ = s;
            }
        }
        if (stop_scan_) {
            return;
        }
        s.progress = 1.0f;
    } catch (const std::exception &e) {
        s.error = e.what();
    }
    s.done = true;
    std::lock_guard<std::mutex> lock(mutex_);
    scan_ = s;
}

} // namespace eb
