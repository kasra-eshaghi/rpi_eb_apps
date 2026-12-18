// Unit tests for the eb_engine live-view pipeline pieces: EventSlicer, RateMeter, EventFrame,
// EventWindow, RecentEvents, sensor subdevice lookup. Needs no camera and no display.
#include <unistd.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <vector>

#include "eb_engine/event_frame.h"
#include "eb_engine/event_slicer.h"
#include "eb_engine/rate_meter.h"
#include "eb_engine/recent_events.h"
#include "eb_engine/sensor_subdev.h"
#include "test_check.h"

using Metavision::EventCD;
using SliceList = std::vector<std::shared_ptr<eb::EventSlice>>;

namespace {

/// One event every `step` µs from t0, n events, alternating polarity.
std::vector<EventCD> make_events(Metavision::timestamp t0, Metavision::timestamp step, int n) {
    std::vector<EventCD> ev;
    for (int i = 0; i < n; ++i) {
        ev.emplace_back(static_cast<unsigned short>(i % 320), static_cast<unsigned short>(i % 7),
                        static_cast<short>(i % 2), t0 + i * step);
    }
    return ev;
}

eb::EventSlicer make_slicer(SliceList &out, eb::SliceSettings s) {
    return eb::EventSlicer([&out](std::shared_ptr<eb::EventSlice> sl) { out.push_back(std::move(sl)); }, s);
}

void test_slice_by_time() {
    SliceList out;
    eb::SliceSettings s;
    s.mode        = eb::SliceSettings::Mode::ByTime;
    s.duration_us = 1000;
    auto slicer   = make_slicer(out, s);
    // 10 events per ms over 5 ms, fed in odd-sized buffers.
    const auto ev = make_events(0, 100, 50);
    slicer.process(ev.data(), ev.data() + 13);
    slicer.process(ev.data() + 13, ev.data() + 50);
    CHECK(out.size() == 4); // the 5th slice [4000, 5000) is still open
    for (std::size_t i = 0; i < out.size(); ++i) {
        CHECK(out[i]->index == i);
        CHECK(out[i]->events.size() == 10);
        CHECK(out[i]->t_end - out[i]->t_begin == 1000);
        CHECK(!out[i]->closed_by_count);
        for (const auto &e : out[i]->events) {
            CHECK(e.t >= out[i]->t_begin && e.t < out[i]->t_end);
        }
    }
    CHECK(out[1]->t_begin == out[0]->t_end);
}

void test_slice_by_time_gap_gives_empty_slices() {
    SliceList out;
    eb::SliceSettings s;
    s.duration_us = 1000;
    auto slicer   = make_slicer(out, s);
    std::vector<EventCD> ev = {{1, 1, 1, 100}, {2, 2, 0, 5500}};
    slicer.process(ev.data(), ev.data() + ev.size());
    CHECK(out.size() == 5); // [0,1000) with 1 event, then 4 empty ones up to 5000
    CHECK(out[0]->events.size() == 1);
    for (std::size_t i = 1; i < out.size(); ++i) {
        CHECK(out[i]->events.empty());
    }
}

void test_slice_by_count() {
    SliceList out;
    eb::SliceSettings s;
    s.mode      = eb::SliceSettings::Mode::ByCount;
    s.count     = 7;
    auto slicer = make_slicer(out, s);
    const auto ev = make_events(0, 10, 30);
    slicer.process(ev.data(), ev.data() + 30);
    CHECK(out.size() == 4); // 28 events in 4 slices, 2 waiting
    for (const auto &sl : out) {
        CHECK(sl->events.size() == 7);
        CHECK(sl->closed_by_count);
        CHECK(sl->t_end == sl->events.back().t);
    }
    CHECK(out[0]->t_begin == 0);
    CHECK(out[1]->t_begin == out[0]->t_end);
}

void test_slice_mixed() {
    SliceList out;
    eb::SliceSettings s;
    s.mode        = eb::SliceSettings::Mode::Mixed;
    s.duration_us = 1000;
    s.count       = 5;
    auto slicer   = make_slicer(out, s);
    // First ms: 10 events (count limit hits twice); then sparse: 1 event per ms.
    auto ev = make_events(0, 100, 10);
    for (int i = 0; i < 3; ++i) {
        ev.emplace_back(1, 1, 1, 1500 + i * 1000);
    }
    slicer.process(ev.data(), ev.data() + ev.size());
    CHECK(out.size() >= 3);
    CHECK(out[0]->closed_by_count && out[0]->events.size() == 5);
    CHECK(out[1]->closed_by_count && out[1]->events.size() == 5);
    bool saw_time_slice = false;
    for (std::size_t i = 2; i < out.size(); ++i) {
        saw_time_slice = saw_time_slice || (!out[i]->closed_by_count && out[i]->events.size() <= 5);
    }
    CHECK(saw_time_slice);
}

void test_settings_change_and_clamp() {
    SliceList out;
    eb::SliceSettings s;
    s.duration_us = 1; // below minimum: clamped
    auto slicer   = make_slicer(out, s);
    CHECK(slicer.settings().duration_us == eb::SliceSettings::kMinDurationUs);

    s.mode  = eb::SliceSettings::Mode::ByCount;
    s.count = 3;
    slicer.set_settings(s);
    const auto ev = make_events(0, 1, 9);
    slicer.process(ev.data(), ev.data() + 9);
    CHECK(out.size() == 3);
    for (const auto &sl : out) {
        CHECK(sl->events.size() == 3);
    }
}

void test_rate_meter() {
    eb::RateMeter m(1.0);
    CHECK(m.rate(0.0) == 0.0);
    for (int i = 0; i < 10; ++i) {
        m.add(100, 10.0 + i * 0.1); // 1000 per second for 1 s
    }
    const double r = m.rate(10.95);
    CHECK(r > 900.0 && r < 1100.0);
    CHECK(m.rate(20.0) == 0.0); // everything aged out
    m.reset();
    CHECK(m.rate(20.0) == 0.0);
}

void test_event_frame() {
    eb::EventFrame f(4, 3);
    CHECK(f.rgba().size() == 4 * 3 * 4);
    const eb::Rgba bg{1, 2, 3, 255}, on{200, 0, 0, 255}, off{0, 0, 200, 255};
    f.clear(bg);
    std::vector<EventCD> ev = {{0, 0, 1, 1}, {3, 2, 0, 2}, {3, 2, 1, 3}, {9, 9, 1, 4} /* outside */};
    f.draw(ev.data(), ev.data() + ev.size(), on, off);
    CHECK(f.pixel(0, 0) == on);
    CHECK(f.pixel(3, 2) == on); // latest event wins
    CHECK(f.pixel(1, 1) == bg);

    const auto dark = eb::palette_colors(eb::EventPalette::Dark);
    CHECK(!(dark.on == dark.off));
    CHECK(!(dark.background == dark.on));
}

void test_event_window_from_slice() {
    auto slice     = std::make_shared<eb::EventSlice>();
    slice->t_begin = 100;
    slice->t_end   = 200;
    slice->events  = make_events(100, 10, 10);
    std::weak_ptr<eb::EventSlice> weak = slice;
    eb::EventWindow w = eb::EventWindow::from_slice(slice);
    slice.reset();
    CHECK(!weak.expired()); // the window keeps the slice alive
    CHECK(w.size() == 10);
    CHECK(w.duration() == 100);
    w = eb::EventWindow();
    CHECK(weak.expired());
    CHECK(eb::EventWindow::from_slice(nullptr).empty());
}

void test_recent_events() {
    eb::RecentEvents r;
    // Disabled by default: push does nothing.
    auto ev = make_events(0, 10, 100); // t = 0..990
    r.push(ev.data(), ev.data() + 50);
    CHECK(r.latest_t() == -1);
    CHECK(r.window(1000).empty());

    r.set_keep_us(300);
    // Three chunks: t 0..490, 500..790, 800..990
    r.push(ev.data(), ev.data() + 50);
    r.push(ev.data() + 50, ev.data() + 80);
    r.push(ev.data() + 80, ev.data() + 100);
    CHECK(r.latest_t() == 990);

    // Last 100 us: (890, 990] -> t = 900..990, 10 events.
    auto w = r.window(100);
    CHECK(w.t_end == 991 && w.t_begin == 891);
    CHECK(w.size() == 10);
    CHECK(w.ranges.size() == 1);

    // Last 250 us spans two chunks: t = 750..990 -> 25 events.
    w = r.window(250);
    CHECK(w.size() == 25);
    CHECK(w.ranges.size() == 2);
    CHECK(w.ranges.front().first->t >= w.t_begin);

    // The first chunk (newest t = 490 < 990 - 300) was pruned: a long window can't see it.
    w = r.window(10'000);
    CHECK(w.size() == 50);

    // Windows stay valid after more pushes and pruning.
    auto kept = r.window(100);
    auto more = make_events(5000, 10, 10);
    r.push(more.data(), more.data() + more.size());
    CHECK(kept.size() == 10 && kept.ranges.front().first->t == 900);
    CHECK(r.window(1000).size() == 10); // only the new chunk is recent enough

    r.set_keep_us(0);
    CHECK(r.latest_t() == -1 && r.window(100).empty());
}

void test_find_sensor_subdev() {
    namespace fs = std::filesystem;
    const fs::path root = fs::temp_directory_path() / ("eb_engine_test_" + std::to_string(::getpid()));
    fs::create_directories(root / "v4l-subdev0");
    fs::create_directories(root / "v4l-subdev3");
    fs::create_directories(root / "video0");
    std::ofstream(root / "v4l-subdev0" / "name") << "csi2\n";
    std::ofstream(root / "v4l-subdev3" / "name") << "genx320 11-003c\n";
    std::ofstream(root / "video0" / "name") << "genx320 not a subdev\n";

    const auto dev = eb::find_sensor_subdev("genx320", root, "/dev");
    CHECK(dev.has_value() && *dev == fs::path("/dev/v4l-subdev3"));
    CHECK(eb::sensor_subdev_name("genx320", root) == std::string("genx320 11-003c"));
    CHECK(!eb::find_sensor_subdev("imx636", root).has_value());
    CHECK(!eb::find_sensor_subdev("genx320", root / "missing").has_value());
    CHECK(!eb::read_link_frequency(root / "missing").has_value());
    fs::remove_all(root);
}

} // namespace

int main() {
    test_slice_by_time();
    test_slice_by_time_gap_gives_empty_slices();
    test_slice_by_count();
    test_slice_mixed();
    test_settings_change_and_clamp();
    test_rate_meter();
    test_event_frame();
    test_event_window_from_slice();
    test_recent_events();
    test_find_sensor_subdev();
    return test_result();
}
