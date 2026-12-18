// Hardware test for eb::LiveCamera: opens the first camera, streams 2 s with 10 ms slices,
// checks the slices and the camera info, then checks the recent-events history. Needs the camera and `source ~/repos/psee_env.sh`.
#include <chrono>
#include <iostream>
#include <thread>

#include "eb_engine/live_camera.h"
#include "test_check.h"

int main() {
    const auto sources = eb::LiveCamera::list_sources();
    CHECK(!sources.empty());
    if (sources.empty()) {
        return test_result();
    }
    std::cout << "Opening " << sources[0].type << " camera '" << sources[0].serial << "'\n";

    eb::LiveCamera cam;
    eb::SliceSettings s;
    s.mode        = eb::SliceSettings::Mode::ByTime;
    s.duration_us = 10'000;
    cam.set_slice_settings(s);
    cam.open(sources[0].serial);
    CHECK(cam.is_open());

    const auto &info = cam.info();
    std::cout << "Sensor " << info.sensor_name << ' ' << info.width << 'x' << info.height << ", serial '" << info.serial
              << "', format " << info.event_format << ", link "
              << (info.link_frequency_hz ? std::to_string(*info.link_frequency_hz) : "?") << " Hz, subdev "
              << info.sensor_subdev << '\n';
    CHECK(info.width > 0 && info.height > 0);
    CHECK(!info.sensor_name.empty());
    CHECK(!info.event_format.empty());
    CHECK(info.link_frequency_hz.has_value() && *info.link_frequency_hz > 0);
    CHECK(!info.facilities.empty());

    // Take slices like the UI does, at ~60 Hz, for 2 s.
    std::uint64_t taken = 0, skipped = 0;
    Metavision::timestamp last_end = -1;
    bool increasing                = true;
    const auto t_stop              = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (std::chrono::steady_clock::now() < t_stop) {
        std::this_thread::sleep_for(std::chrono::milliseconds(16));
        auto t = cam.take_latest();
        skipped += t.skipped;
        if (t.slice) {
            ++taken;
            increasing = increasing && t.slice->t_end > last_end;
            CHECK(t.slice->t_end - t.slice->t_begin == 10'000);
            last_end = t.slice->t_end;
        }
    }
    const auto st = cam.stats();
    std::cout << "events " << st.events_total << ", rate " << st.event_rate << " ev/s, slices " << st.slices_total
              << ", taken " << taken << ", skipped " << skipped << '\n';
    for (const auto &e : cam.take_errors()) {
        std::cout << "camera error: " << e << '\n';
    }
    CHECK(increasing);
    CHECK(st.events_total > 0);
    // 2 s of 10 ms slices is ~200 slices (unless the scene is completely still).
    CHECK(st.slices_total > 50);
    CHECK(taken + skipped <= st.slices_total);

    // Accumulation mode: slicing off, history on; ask for the last 20 ms like the UI does.
    cam.set_slicing_enabled(false);
    cam.set_history_us(120'000);
    cam.take_latest();
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    const auto w = cam.recent_window(20'000);
    std::cout << "history window: " << w.size() << " events in [" << w.t_begin << ", " << w.t_end << ") over "
              << w.ranges.size() << " buffer(s)\n";
    CHECK(w.t_end > last_end);
    CHECK(w.duration() == 20'000);
    bool in_range = true;
    for (const auto &[b, e] : w.ranges) {
        for (auto *ev = b; ev != e; ++ev) {
            in_range = in_range && ev->t >= w.t_begin && ev->t < w.t_end;
        }
    }
    CHECK(in_range);
    CHECK(!cam.take_latest().slice); // no packets while slicing is off

    cam.close();
    CHECK(!cam.is_open());
    return test_result();
}
