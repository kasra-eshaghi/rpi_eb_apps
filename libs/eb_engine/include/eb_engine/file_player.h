#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "eb_engine/event_file.h"
#include "eb_engine/event_slicer.h"
#include "eb_engine/event_window.h"

namespace eb {

/// How a recording is cut into frames: the same choices as for the live camera.
struct PlaybackSettings {
    enum class Mode { Packets, Accumulation };
    Mode mode = Mode::Packets;
    SliceSettings slice;                          ///< Packets: one packet = one frame
    Metavision::timestamp accumulation_us = 20'000; ///< Accumulation: what each frame shows
    double advance_us = 33'333.3;                 ///< Accumulation: how far each frame moves forward
};

/// One frame of a recording.
struct PlaybackFrame {
    EventWindow window;
    Metavision::timestamp position = 0; ///< playback position after this frame (end of the frame)
    double advance_us              = 0; ///< time moved forward since the previous frame; 0 after a jump
    bool jump                      = false; ///< result of a seek or a settings change, not of playing on
};

/// Totals for a recording, found by reading it once in the background.
struct FileScan {
    bool done       = false;
    float progress  = 0.0f; ///< 0..1
    std::uint64_t events = 0, on_events = 0;
    Metavision::timestamp first_t = -1, last_t = -1; ///< of the events, -1 if there are none (yet)
    std::string error;
};

/// Plays a recording. A worker thread reads the file and prepares one frame ahead; the UI takes
/// frames at its own pace with take(). Nothing is ever dropped: playing slower or faster only
/// changes how often take() is called.
///
/// Methods are for one thread (the UI); none of them waits for the file.
class FilePlayer {
public:
    /// Longest packet or accumulation kept in memory, in events (320 MB). Beyond it a frame shows
    /// only its newest events, as for the live camera's history.
    static constexpr std::size_t kMaxFrameEvents = 20'000'000;

    /// Opens the file and prepares the first frame. Throws std::runtime_error if it can't be opened.
    explicit FilePlayer(const std::filesystem::path &path, const PlaybackSettings &settings = PlaybackSettings());
    ~FilePlayer();
    FilePlayer(const FilePlayer &)            = delete;
    FilePlayer &operator=(const FilePlayer &) = delete;

    const FileInfo &info() const {
        return info_;
    }

    /// Takes the next frame if it is ready. With `advance` false, only a jump frame (after a seek
    /// or a redraw) is returned, so this can be called at every UI frame, also while paused.
    std::optional<PlaybackFrame> take(bool advance);

    /// Applies from the next frame on. `redraw`: also make the current frame again with the new
    /// settings (for when playback is paused).
    void set_settings(const PlaybackSettings &settings, bool redraw);

    /// Jumps so that the next frame ends at `t`. Later calls replace earlier unfinished ones.
    void seek(Metavision::timestamp t);
    /// Back to the first frame. Works at any time, also while the seek index is being built.
    void restart();

    /// True once the last frame has been taken.
    bool at_end() const;
    /// Position after the last frame taken.
    Metavision::timestamp position() const;

    /// Whether seek() works now. DAT files have no index: seeking reads up to the position.
    EventFile::SeekState seek_state() const;
    /// Start (first event) and end of the recording, µs; end is -1 until known.
    Metavision::timestamp start_time() const;
    Metavision::timestamp end_time() const;

    FileScan scan() const;
    /// Read error that ended playback, once.
    std::optional<std::string> take_error();

private:
    /// A place in the event stream: the `skip`-th event at or after time t.
    struct Cursor {
        Metavision::timestamp t = 0;
        std::size_t skip        = 0;
        double fraction         = 0.0; ///< sub-µs part of t (Accumulation mode)
    };
    struct Prepared {
        PlaybackFrame frame;
        Cursor start, after;
    };
    enum class Request { None, Seek, Restart, Redraw };
    class Store; ///< events in memory + the open file; used by the worker thread only

    void invalidate_locked();
    void run();
    void run_scan();

    std::optional<Prepared> make_next(Store &store, const PlaybackSettings &s, const Cursor &from) const;
    std::optional<Prepared> make_seek(Store &store, const PlaybackSettings &s, Metavision::timestamp t) const;

    const std::filesystem::path path_;
    FileInfo info_;
    std::unique_ptr<Store> store_;

    mutable std::mutex mutex_;
    std::condition_variable wake_;
    PlaybackSettings settings_;
    Request request_                      = Request::None;
    Metavision::timestamp request_t_      = 0;
    std::optional<Prepared> next_;        ///< the frame prepared ahead
    Cursor cursor_;                       ///< after the last frame taken
    Cursor shown_start_;                  ///< start of the last frame taken
    bool have_shown_ = false;
    bool ended_      = false;             ///< nothing after cursor_
    std::optional<std::string> error_;
    Metavision::timestamp start_t_ = 0, end_t_ = -1;
    EventFile::SeekState seek_state_ = EventFile::SeekState::Building;
    bool quit_                       = false;
    std::atomic<std::uint64_t> generation_{0}; ///< bumped when work in progress became useless

    FileScan scan_; ///< guarded by mutex_
    std::atomic<bool> stop_scan_{false};

    std::thread worker_, scanner_;
};

} // namespace eb
