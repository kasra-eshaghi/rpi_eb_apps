// Unit tests for recordings: EventFile, FilePlayer and the file browser's helpers. Writes small
// RAW, HDF5 and DAT files with known events. Needs no camera and no display.
#include <unistd.h>

#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include <metavision/sdk/stream/hdf5_event_file_writer.h>
#include <metavision/sdk/stream/raw_evt2_event_file_writer.h>

#include "eb_engine/event_file.h"
#include "eb_engine/file_player.h"
#include "eb_engine/recordings.h"
#include "test_check.h"

namespace fs = std::filesystem;
using Metavision::EventCD;
using Metavision::timestamp;
using Events = std::vector<EventCD>;
using Mode   = eb::SliceSettings::Mode;

namespace {

bool equal(const EventCD &a, const EventCD &b) {
    return a.x == b.x && a.y == b.y && a.p == b.p && a.t == b.t;
}
bool equal(const Events &a, const Events &b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](auto &x, auto &y) { return equal(x, y); });
}

Events events_of(const eb::EventWindow &w) {
    Events out;
    for (const auto &[b, e] : w.ranges) {
        out.insert(out.end(), b, e);
    }
    return out;
}

Events between(const Events &all, timestamp from, timestamp to) {
    Events out;
    for (const auto &ev : all) {
        if (ev.t >= from && ev.t < to) {
            out.push_back(ev);
        }
    }
    return out;
}

/// 2 s: an event every 10 us, every third one doubled (equal times), and no events in [1.0, 1.2) s.
Events make_events() {
    Events ev;
    for (int i = 0; i < 200'000; ++i) {
        const timestamp t = i * 10;
        if (t >= 1'000'000 && t < 1'200'000) {
            continue;
        }
        for (int k = 0; k < (i % 3 == 0 ? 2 : 1); ++k) {
            ev.emplace_back(static_cast<unsigned short>((i + k) % 320), static_cast<unsigned short>((i / 320) % 320),
                            static_cast<short>((i + k) % 2), t);
        }
    }
    return ev;
}

void write_raw(const fs::path &path, const Events &ev) {
    Metavision::RAWEvt2EventFileWriter w(320, 320, path);
    w.add_events(ev.data(), ev.data() + ev.size());
    w.close();
}

void write_hdf5(const fs::path &path, const Events &ev) {
    Metavision::HDF5EventFileWriter w(path, {{"geometry", "320x320"}});
    w.add_events(ev.data(), ev.data() + ev.size());
    w.close();
}

void write_dat(const fs::path &path, const Events &ev) {
    std::ofstream out(path, std::ios::binary);
    out << "% Data file containing CD events.\n% Version 2\n% Height 320\n% Width 320\n";
    out.put(0x0C);
    out.put(8);
    for (const auto &e : ev) {
        const std::uint32_t word[2] = {static_cast<std::uint32_t>(e.t), static_cast<std::uint32_t>(e.x) |
                                                                            static_cast<std::uint32_t>(e.y) << 14 |
                                                                            static_cast<std::uint32_t>(e.p) << 28};
        out.write(reinterpret_cast<const char *>(word), sizeof(word));
    }
}

Events read_all(const fs::path &path) {
    eb::EventFile f(path, false);
    Events out;
    while (f.read(out)) {}
    return out;
}

template <typename Done>
bool wait_until(Done &&done) {
    const auto give_up = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < give_up) {
        if (done()) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::microseconds(50));
    }
    return false;
}

/// The next frame, waiting for it; nothing at the end of the file.
std::optional<eb::PlaybackFrame> next(eb::FilePlayer &p) {
    std::optional<eb::PlaybackFrame> f;
    CHECK(wait_until([&] { return (f = p.take(true)).has_value() || p.at_end(); }));
    return f;
}
/// The frame of a seek, restart or redraw, as the UI gets it while paused.
std::optional<eb::PlaybackFrame> jumped(eb::FilePlayer &p) {
    std::optional<eb::PlaybackFrame> f;
    CHECK(wait_until([&] { return (f = p.take(false)).has_value() || p.at_end(); }));
    CHECK(f && f->jump);
    return f;
}

eb::PlaybackSettings packets(Mode mode, timestamp us, std::size_t count) {
    eb::PlaybackSettings s;
    s.slice.mode        = mode;
    s.slice.duration_us = us;
    s.slice.count       = count;
    return s;
}

/// Plays to the end; returns all events shown and checks that frames follow each other.
Events play_all(eb::FilePlayer &p, int &frames, timestamp &last_position) {
    Events out;
    frames        = 0;
    last_position = -1;
    while (auto f = next(p)) {
        const Events ev = events_of(f->window);
        out.insert(out.end(), ev.begin(), ev.end());
        CHECK(last_position < 0 || f->window.t_begin == last_position);
        CHECK(f->position == f->window.t_end);
        last_position = f->position;
        ++frames;
    }
    return out;
}

void test_files_read_back(const fs::path &file, const Events &ref, const std::string &container) {
    CHECK(equal(read_all(file), ref));
    eb::EventFile f(file);
    CHECK(f.info().container == container);
    CHECK(f.info().width == 320 && f.info().height == 320);
    CHECK(f.info().size_bytes == fs::file_size(file));
}

/// Everything that must hold for any format, against the events known to be in the file.
void test_player(const fs::path &file, const Events &ref) {
    std::cout << "player: " << file.filename() << '\n';
    const timestamp start = ref.front().t, end = ref.back().t + 1;

    { // By time: every event once, fixed steps, empty packets in the gap.
        eb::FilePlayer p(file, packets(Mode::ByTime, 33'000, 1));
        int frames = 0;
        timestamp last;
        CHECK(equal(play_all(p, frames, last), ref));
        CHECK(frames == static_cast<int>((end - start + 32'999) / 33'000));
        CHECK(p.at_end() && !p.take(true));

        CHECK(wait_until([&] { return p.scan().done; }));
        const auto scan = p.scan();
        CHECK(scan.error.empty() && scan.events == ref.size());
        CHECK(scan.first_t == ref.front().t && scan.last_t == ref.back().t);
        std::uint64_t on = 0;
        for (const auto &e : ref) {
            on += e.p ? 1 : 0;
        }
        CHECK(scan.on_events == on);
        CHECK(p.start_time() == start && p.end_time() == end);

        // Restart from the end.
        p.restart();
        auto f = jumped(p);
        CHECK(f && equal(events_of(f->window), between(ref, start, start + 33'000)));
        CHECK(!p.at_end());
    }
    { // By count, including splits between events with equal times.
        for (const std::size_t n : {1000u, 7u}) {
            eb::FilePlayer p(file, packets(Mode::ByCount, 0, n));
            for (std::size_t i = 0; i < 50; ++i) {
                auto f = next(p);
                CHECK(f && equal(events_of(f->window), Events(ref.begin() + i * n, ref.begin() + (i + 1) * n)));
            }
        }
        eb::FilePlayer p(file, packets(Mode::ByCount, 0, 1000));
        int frames = 0;
        timestamp last;
        CHECK(equal(play_all(p, frames, last), ref));
        CHECK(frames == static_cast<int>((ref.size() + 999) / 1000));
        // Seek to the very end: the last packet's worth of events.
        p.seek(end);
        auto f = jumped(p);
        CHECK(f && equal(events_of(f->window), Events(ref.end() - 1000, ref.end())));
    }
    { // Mixed: no packet above either limit, nothing lost.
        eb::FilePlayer p(file, packets(Mode::Mixed, 10'000, 500));
        int frames = 0;
        Events all;
        while (auto f = next(p)) {
            const Events ev = events_of(f->window);
            CHECK(ev.size() <= 500 && f->window.duration() <= 10'000);
            all.insert(all.end(), ev.begin(), ev.end());
            ++frames;
        }
        CHECK(equal(all, ref) && frames > 200);
    }
    { // Seek, forward and back; then step on from there.
        eb::FilePlayer p(file, packets(Mode::ByTime, 10'000, 1));
        CHECK(jumped(p));
        CHECK(wait_until([&] { return p.seek_state() != eb::EventFile::SeekState::Building; }));
        for (const timestamp t : {1'500'000, 400'003, 405'000, 1'100'000, 1'999'000, 12'000, 1'700, 900'000}) {
            p.seek(start + t);
            auto f               = jumped(p);
            const timestamp from = std::max<timestamp>(start, start + t - 10'000);
            CHECK(f && f->window.t_begin == from && f->position == from + 10'000);
            CHECK(f && equal(events_of(f->window), between(ref, from, from + 10'000)));
            CHECK(p.position() == from + 10'000);
            f = next(p);
            CHECK(f && equal(events_of(f->window), between(ref, from + 10'000, from + 20'000)));
        }
        p.seek(end + 5'000'000); // past the end: the last packet
        auto f = jumped(p);
        CHECK(f && equal(events_of(f->window), between(ref, end - 10'000, end)));
        CHECK(!next(p));

        // Many seeks at once (dragging the seek bar): the last one counts.
        for (int i = 0; i < 100; ++i) {
            p.seek(start + 1'900'000 - i * 10'000);
        }
        f = jumped(p);
        CHECK(f && f->position == start + 1'900'000 - 99 * 10'000);
    }
    { // Accumulation: moves by advance_us (fractions add up), shows the last accumulation time.
        eb::PlaybackSettings s;
        s.mode            = eb::PlaybackSettings::Mode::Accumulation;
        s.accumulation_us = 50'000;
        s.advance_us      = 1e6 / 30;
        eb::FilePlayer p(file, s);
        for (int i = 1; i <= 45; ++i) {
            auto f            = next(p);
            const timestamp t = start + static_cast<timestamp>(std::floor(i * s.advance_us + 1e-3));
            CHECK(f && std::abs(f->position - t) <= 1);
            CHECK(f && f->window.duration() == 50'000);
            CHECK(f && equal(events_of(f->window), between(ref, f->position - 50'000, f->position)));
        }
        // Paused: a longer accumulation redraws the same moment; playing on is not affected.
        const timestamp at = p.position();
        s.accumulation_us  = 400'000;
        p.set_settings(s, true);
        auto f = jumped(p);
        CHECK(f && f->position == at && equal(events_of(f->window), between(ref, at - 400'000, at)));
        // Change to packets while paused: a packet that ends at the same moment.
        p.set_settings(packets(Mode::ByTime, 20'000, 1), true);
        f = jumped(p);
        CHECK(f && f->position == at && equal(events_of(f->window), between(ref, at - 20'000, at)));
        // Another packet size while paused: the same start.
        p.set_settings(packets(Mode::ByTime, 30'000, 1), true);
        f = jumped(p);
        CHECK(f && equal(events_of(f->window), between(ref, at - 20'000, at + 10'000)));
        // Without redraw nothing is shown until the next step.
        p.set_settings(packets(Mode::ByTime, 5'000, 1), false);
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        CHECK(!p.take(false));
        f = next(p);
        CHECK(f && !f->jump && equal(events_of(f->window), between(ref, at + 10'000, at + 15'000)));
    }
}

void test_bad_files(const fs::path &dir) {
    std::ofstream(dir / "garbage.raw") << "this is not a recording";
    std::ofstream(dir / "garbage.hdf5") << "this is not a recording";
    std::ofstream(dir / "garbage.dat") << "this is not a recording";
    for (const char *name : {"garbage.raw", "garbage.hdf5", "garbage.dat", "missing.raw", "settings.json"}) {
        bool thrown = false;
        try {
            eb::FilePlayer p(dir / name);
        } catch (const std::runtime_error &e) {
            thrown = true;
            std::cout << "  (expected) " << e.what() << '\n';
        }
        CHECK(thrown);
    }
    // A valid header without events: opens, ends at once.
    write_raw(dir / "empty.raw", {});
    eb::FilePlayer p(dir / "empty.raw");
    CHECK(!next(p));
    p.seek(1000);
    CHECK(!next(p));
    CHECK(wait_until([&] { return p.scan().done; }) && p.scan().events == 0);
}

void test_recordings_helpers(const fs::path &dir) {
    const fs::path d = dir / "browse";
    fs::create_directories(d / "sub");
    fs::create_directories(d / ".hidden");
    std::ofstream(d / "old.raw") << "x";
    std::ofstream(d / "new.HDF5") << "xyz";
    std::ofstream(d / "old.bias") << "x";
    std::ofstream(d / "old.raw.tmp_index") << "x";
    fs::last_write_time(d / "old.raw", fs::file_time_type::clock::now() - std::chrono::hours(1));
    std::string error;
    const auto list = eb::list_recordings(d, error);
    CHECK(error.empty() && list.size() == 3);
    if (list.size() == 3) {
        CHECK(list[0].is_dir && list[0].name == "sub");
        CHECK(list[1].name == "new.HDF5" && list[1].bytes == 3);
        CHECK(list[2].name == "old.raw");
    }
    CHECK(eb::list_recordings(d / "missing", error).empty() && !error.empty());

    const auto paths = eb::RecordingPaths::from_raw(d / "old.raw");
    CHECK(paths.bias == d / "old.bias" && paths.state == d / "old.json");
    CHECK(paths.existing() == d / "old.raw");
    CHECK(eb::RecordingPaths::from_raw(d / "fresh.raw").existing().empty());
    CHECK(eb::check_recording_name("take 1").empty());
    CHECK(!eb::check_recording_name("").empty() && !eb::check_recording_name("../x").empty());
    CHECK(eb::recording_name(0).rfind("recording_19", 0) == 0);
    CHECK(eb::free_space(d / "not" / "there") > 0);
}

} // namespace

int main() {
    const fs::path dir = fs::temp_directory_path() / ("eb_playback_test_" + std::to_string(::getpid()));
    fs::create_directories(dir);
    const Events ev = make_events();
    write_raw(dir / "a.raw", ev);
    write_hdf5(dir / "a.hdf5", ev);
    write_dat(dir / "a.dat", ev);
    test_files_read_back(dir / "a.raw", ev, "RAW");
    test_files_read_back(dir / "a.hdf5", ev, "HDF5");
    test_files_read_back(dir / "a.dat", ev, "DAT");
    for (const char *name : {"a.raw", "a.hdf5", "a.dat"}) {
        test_player(dir / name, ev);
    }
    test_player(dir / "a.raw", ev); // again, now with the seek index already on disk
    test_bad_files(dir);
    test_recordings_helpers(dir);
    fs::remove_all(dir);
    return test_result();
}
