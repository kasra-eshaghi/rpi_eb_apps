// Hardware test: records about 2 s from the camera and reads the file back through EventFile and
// FilePlayer. Starts the stream once. Needs the camera, a scene that produces events, and
// `source ~/repos/psee_env.sh`.
#include <unistd.h>

#include <chrono>
#include <filesystem>
#include <iostream>
#include <thread>

#include "eb_engine/file_player.h"
#include "eb_engine/live_camera.h"
#include "eb_engine/recordings.h"
#include "test_check.h"

namespace fs = std::filesystem;

int main() {
    const auto sources = eb::LiveCamera::list_sources();
    CHECK(!sources.empty());
    if (sources.empty()) {
        return test_result();
    }
    // In the home folder: /tmp may be in memory, and recordings normally go to the SD card.
    const char *home   = std::getenv("HOME");
    const fs::path dir = fs::path(home ? home : "/tmp") / (".eb_recording_test_" + std::to_string(::getpid()));
    const fs::path raw = dir / "test.raw";

    int width = 0, height = 0;
    std::uint64_t bytes = 0, events = 0;
    {
        eb::LiveCamera cam;
        CHECK(cam.start_recording(raw).has_value()); // no camera open
        cam.open(sources[0].serial);
        width  = cam.info().width;
        height = cam.info().height;
        std::this_thread::sleep_for(std::chrono::milliseconds(500));

        const auto before = cam.stats().events_total;
        const auto err    = cam.start_recording(raw);
        CHECK(!err);
        if (err) {
            std::cerr << *err << '\n';
        }
        CHECK(cam.is_recording());
        CHECK(cam.start_recording(dir / "second.raw").has_value()); // one at a time
        std::this_thread::sleep_for(std::chrono::seconds(2));
        const auto st = cam.recording_status();
        CHECK(st.seconds > 1.9 && st.seconds < 4.0 && st.bytes > 0 && st.free > 0 && st.unwritten == 0);
        CHECK(!cam.check_recording());
        bytes = st.bytes;
        CHECK(!cam.stop_recording());
        events = cam.stats().events_total - before;
        CHECK(!cam.is_recording());
        CHECK(cam.start_recording(raw).has_value()); // never overwrites
        for (const auto &e : cam.take_errors()) {
            std::cerr << "camera error: " << e << '\n';
            CHECK(false);
        }
    }
    const auto paths = eb::RecordingPaths::from_raw(raw);
    CHECK(fs::exists(paths.bias) && fs::exists(paths.state));
    CHECK(fs::file_size(raw) >= bytes / 2);

    eb::PlaybackSettings s;
    s.slice.duration_us = 33'000;
    eb::FilePlayer player(raw, s);
    CHECK(player.info().width == width && player.info().height == height);
    std::uint64_t played = 0;
    int frames           = 0;
    const auto give_up   = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (!player.at_end() && std::chrono::steady_clock::now() < give_up) {
        if (auto f = player.take(true)) {
            played += f->window.size();
            ++frames;
        } else {
            std::this_thread::sleep_for(std::chrono::microseconds(200));
        }
    }
    while (!player.scan().done && std::chrono::steady_clock::now() < give_up) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    const auto scan       = player.scan();
    const double duration = static_cast<double>(scan.last_t - scan.first_t) / 1e6;
    std::cout << "recorded " << bytes << " bytes, ~" << events << " events seen live; file has " << scan.events
              << " events over " << duration << " s, played " << played << " in " << frames << " frames; "
              << player.info().sensor_name << ' ' << player.info().event_format << '\n';
    CHECK(player.at_end() && scan.done && scan.error.empty());
    CHECK(played == scan.events && played > 0);
    CHECK(duration > 1.5 && duration < 3.0);
    // The live count and the recording start and stop a few buffers apart.
    CHECK(scan.events > events * 0.8 && scan.events < events * 1.2);
    if (g_failures == 0) {
        fs::remove_all(dir);
    } else {
        std::cerr << "files kept in " << dir << '\n';
    }
    return test_result();
}
