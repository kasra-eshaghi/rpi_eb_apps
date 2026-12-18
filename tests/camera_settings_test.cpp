// Hardware test for eb::CameraSettings: every setting the app changes, checked by reading it
// back and by measuring where events appear. Also reports how the GenX320 ROI behaves with
// several windows ("ghost" regions), at the sensor edge, and together with the pixel mask, and
// checks the app's combined region (windows + mask), also across stream restarts.
// Stream restarts here are few and >= 1 s apart (LiveCamera enforces it): fast stop/start
// cycles have crashed the Pi's CSI driver.
// Needs the camera (any scene with some activity; a static scene's noise is enough).
// Everything is reset to defaults at the end.
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <thread>

#include "eb_engine/live_camera.h"
#include "test_check.h"

using eb::RoiMode;
using eb::RoiWindow;

namespace {

eb::LiveCamera *g_cam = nullptr;

/// Events per pixel over `ms` of camera time, after `settle_ms` for the change to take effect.
std::vector<std::uint32_t> count_pixels(int ms = 400, int settle_ms = 150) {
    std::this_thread::sleep_for(std::chrono::milliseconds(settle_ms));
    g_cam->start_pixel_count(ms * 1000);
    for (int i = 0; i < 500; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        if (auto c = g_cam->take_pixel_count()) {
            return *c;
        }
    }
    std::cerr << "  (pixel count timed out: no events?)\n";
    return std::vector<std::uint32_t>(320 * 320, 0);
}

/// Mean events per pixel in a region.
double density(const std::vector<std::uint32_t> &c, RoiWindow r) {
    double sum = 0;
    for (int y = r.y; y < r.y + r.height; ++y) {
        for (int x = r.x; x < r.x + r.width; ++x) {
            sum += c[static_cast<std::size_t>(y) * 320 + x];
        }
    }
    return sum / (static_cast<double>(r.width) * r.height);
}

double density_outside(const std::vector<std::uint32_t> &c, const std::vector<RoiWindow> &inside) {
    double sum = 0;
    int n      = 0;
    for (int y = 0; y < 320; ++y) {
        for (int x = 0; x < 320; ++x) {
            bool in = false;
            for (const auto &w : inside) {
                in = in || w.contains(x, y);
            }
            if (!in) {
                sum += c[static_cast<std::size_t>(y) * 320 + x];
                ++n;
            }
        }
    }
    return n ? sum / n : 0.0;
}

void print_density(const char *label, double d) {
    std::printf("  %-48s %8.3f ev/pixel\n", label, d);
}

} // namespace

int main() {
    std::cout << std::unitbuf; // keep the output if OpenEB aborts the process
    const auto sources = eb::LiveCamera::list_sources();
    if (sources.empty()) {
        CHECK(!sources.empty());
        return test_result();
    }
    eb::LiveCamera cam;
    g_cam = &cam;
    cam.open(sources[0].serial);
    auto *s = cam.settings();
    CHECK(s != nullptr);
    if (!s) {
        return test_result();
    }
    CHECK(s->controls() != nullptr);
    CHECK(s->has_biases() && s->has_roi() && s->has_pixel_mask() && s->has_erc() && s->has_sync() &&
          s->has_test_pattern());

    const RoiWindow full{0, 0, 320, 320};
    const auto base = count_pixels();
    const double base_density = density(base, full);
    print_density("baseline, whole sensor", base_density);
    CHECK(base_density > 0.05); // need some activity for the measurements below

    // --- Biases: range, set, read back, reset -------------------------------------------------
    {
        const auto biases = s->biases();
        CHECK(biases.size() == 6);
        for (const auto &b : biases) {
            std::printf("  bias %-14s value %3d  range [%3d, %3d]  default %3d\n", b.name.c_str(), b.value, b.min,
                        b.max, b.default_value);
            CHECK(b.min <= b.default_value && b.default_value <= b.max);
        }
        CHECK(s->set_bias("bias_diff_on", 40) == std::nullopt);
        int readback = -1;
        for (const auto &b : s->biases()) {
            if (b.name == "bias_diff_on") {
                readback = b.value;
            }
        }
        CHECK(readback == 40);
        CHECK(s->set_bias("bias_diff_on", 200).has_value()); // out of range: refused
        CHECK(s->set_bias("no_such_bias", 1).has_value());

        // .bias file round trip
        const auto file = std::filesystem::temp_directory_path() / "eb_settings_test.bias";
        CHECK(s->save_bias_file(file) == std::nullopt);
        CHECK(s->reset_all_biases() == std::nullopt);
        CHECK(s->load_bias_file(file) == std::nullopt);
        for (const auto &b : s->biases()) {
            if (b.name == "bias_diff_on") {
                CHECK(b.value == 40);
            }
        }
        std::filesystem::remove(file);
        CHECK(s->reset_all_biases() == std::nullopt);
        for (const auto &b : s->biases()) {
            CHECK(b.value == b.default_value);
        }
    }

    // --- ROI: one window --------------------------------------------------------------------------
    const RoiWindow win{100, 100, 60, 60};
    {
        CHECK(s->set_roi({win}, RoiMode::ROI) == std::nullopt);
        const auto rb = s->roi_windows();
        CHECK(rb.size() == 1 && rb[0] == win);
        CHECK(s->roi_mode() == RoiMode::ROI);
        const auto c = count_pixels();
        print_density("ROI [100,100 60x60]: inside", density(c, win));
        print_density("ROI [100,100 60x60]: outside", density_outside(c, {win}));
        CHECK(density_outside(c, {win}) < 0.02 * std::max(base_density, density(c, win)) + 0.001);

        CHECK(s->set_roi_mode(RoiMode::RONI) == std::nullopt);
        CHECK(s->roi_mode() == RoiMode::RONI);
        const auto r = count_pixels();
        print_density("RONI same window: inside", density(r, win));
        print_density("RONI same window: outside", density_outside(r, {win}));
        CHECK(density(r, win) < 0.02 * density_outside(r, {win}) + 0.001);

        CHECK(s->clear_roi() == std::nullopt);
        CHECK(s->set_roi_mode(RoiMode::ROI) == std::nullopt);
        CHECK(s->roi_windows().empty());
        const auto cl = count_pixels();
        print_density("after clear: whole sensor", density(cl, full));
        print_density("after clear: former window", density(cl, win));
        CHECK(density(cl, full) > 0.3 * base_density);
    }

    // --- ROI: two windows -> ghost regions? ---------------------------------------------------------
    {
        const RoiWindow a{20, 20, 60, 60}, b{200, 200, 60, 60};
        const RoiWindow ghost1{20, 200, 60, 60}, ghost2{200, 20, 60, 60};
        CHECK(s->set_roi({a, b}, RoiMode::ROI) == std::nullopt);
        const auto c = count_pixels();
        std::cout << "Ghost-region check: ROI windows A=[20,20 60x60] and B=[200,200 60x60]\n";
        print_density("window A", density(c, a));
        print_density("window B", density(c, b));
        print_density("ghost (cols of A, rows of B)", density(c, ghost1));
        print_density("ghost (cols of B, rows of A)", density(c, ghost2));
        print_density("everything else", density_outside(c, {a, b, ghost1, ghost2}));
        const double ghosts = density(c, ghost1) + density(c, ghost2);
        const double real   = density(c, a) + density(c, b);
        std::cout << "  => " << (ghosts > 0.2 * real ? "GHOST REGIONS: events appear where the windows' rows and columns cross"
                                                     : "no ghost regions: only the two windows produce events")
                  << '\n';
        CHECK(s->clear_roi() == std::nullopt);
    }

    // --- ROI at the sensor edge --------------------------------------------------------------------
    {
        const RoiWindow edge{260, 260, 60, 60}; // to the last pixel; the driver needs x + width < 320
        CHECK(s->set_roi({edge}, RoiMode::ROI) == std::nullopt);
        const auto rb = s->roi_windows();
        CHECK(rb.size() == 1);
        if (!rb.empty()) {
            std::printf("Edge check: asked [260,260 60x60], driver got [%d,%d %dx%d]\n", rb[0].x, rb[0].y,
                        rb[0].width, rb[0].height);
        }
        const auto c = count_pixels(600);
        print_density("inside, cols/rows 260..318", density(c, {260, 260, 59, 59}));
        print_density("last column 319 (rows 260..319)", density(c, {319, 260, 1, 60}));
        print_density("last row 319 (cols 260..319)", density(c, {260, 319, 60, 1}));
        CHECK(s->clear_roi() == std::nullopt);
    }

    // --- Pixel mask alone ----------------------------------------------------------------------------
    const RoiWindow block{150, 40, 50, 50};
    {
        eb::PixelMask m;
        for (int y = block.y; y < block.y + block.height; ++y) {
            for (int x = block.x; x < block.x + block.width; ++x) {
                m.set(x, y, false);
            }
        }
        CHECK(s->set_pixel_mask(m) == std::nullopt);
        const auto rb = s->pixel_mask();
        CHECK(rb.has_value() && *rb == m);
        const auto c = count_pixels();
        print_density("pixel mask 50x50 block: inside", density(c, block));
        print_density("pixel mask 50x50 block: outside", density_outside(c, {block}));
        CHECK(density(c, block) < 0.02 * density_outside(c, {block}) + 0.001);
    }

    // --- Pixel mask + ROI window: do they interfere? -------------------------------------------------
    {
        // (a) Mask a small block INSIDE the future window, then set the window.
        const RoiWindow inner{110, 110, 10, 10};
        eb::PixelMask m;
        for (int y = inner.y; y < inner.y + inner.height; ++y) {
            for (int x = inner.x; x < inner.x + inner.width; ++x) {
                m.set(x, y, false);
            }
        }
        CHECK(s->set_pixel_mask(m) == std::nullopt);
        CHECK(s->set_roi({win}, RoiMode::ROI) == std::nullopt);
        const auto c = count_pixels();
        std::cout << "Mask then window: mask [110,110 10x10], then ROI window [100,100 60x60]\n";
        print_density("masked block inside the window", density(c, inner));
        print_density("whole window (incl. the block)", density(c, win));
        print_density("outside the window", density_outside(c, {win}));
        std::cout << "  => " << (density(c, inner) > 0.2 * density(c, win) ? "setting the window ERASED the pixel mask"
                                                                             : "the pixel mask survived the window")
                  << '\n';

        // (b) Window is set. Now change the mask: one more pixel in row 130, outside the window.
        eb::PixelMask m2 = m;
        m2.set(10, 130, false);
        CHECK(s->set_pixel_mask(m2) == std::nullopt);
        const auto c2 = count_pixels();
        std::cout << "Window then mask change in row 130:\n";
        print_density("ROI window", density(c2, win));
        print_density("row 130 outside the window", density(c2, {0, 130, 100, 1}));
        print_density("row 131 outside the window", density(c2, {0, 131, 100, 1}));
        print_density("masked block inside the window", density(c2, inner));
        std::cout << "  => " << (density(c2, {0, 130, 100, 1}) > 0.1 ? "changing the mask RE-ENABLED its whole row outside the window"
                                                                     : "the window still holds in row 130")
                  << '\n';

        CHECK(s->clear_roi() == std::nullopt);
        CHECK(s->set_pixel_mask(eb::PixelMask()) == std::nullopt);
        const auto c3 = count_pixels();
        print_density("after clearing both: whole sensor", density(c3, full));
    }

    // --- Region: windows + pixel mask combined (what the app uses) ------------------------------------
    {
        CHECK(s->reset_to_defaults() == std::nullopt);
        CHECK(s->region_in_sync());

        // Windows only -> ROI unit.
        eb::RegionConfig r;
        r.windows = {win};
        CHECK(s->set_region(r) == std::nullopt);
        CHECK(s->region_method() == eb::RegionMethod::RoiWindows);
        CHECK(s->region_in_sync());

        // Add masked pixels inside the window -> combined per-pixel mask.
        const RoiWindow inner{110, 110, 10, 10};
        for (int y = inner.y; y < inner.y + inner.height; ++y) {
            for (int x = inner.x; x < inner.x + inner.width; ++x) {
                r.user_mask.set(x, y, false);
            }
        }
        auto t0 = std::chrono::steady_clock::now();
        CHECK(s->set_region(r) == std::nullopt);
        const double switch_ms =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        CHECK(s->region_method() == eb::RegionMethod::PixelMask);
        CHECK(s->region_in_sync());
        auto c = count_pixels();
        std::printf("Combined ROI window + masked block (switch took %.0f ms):\n", switch_ms);
        print_density("masked block inside the window", density(c, inner));
        print_density("whole window", density(c, win));
        print_density("outside the window", density_outside(c, {win}));
        CHECK(density(c, inner) < 0.02 * density(c, win) + 0.001);
        CHECK(density_outside(c, {win}) < 0.02 * density(c, win) + 0.001);
        CHECK(density(c, win) > 0.0);

        // A brush stroke: one more pixel, a fast incremental write.
        r.user_mask.set(130, 130, false);
        t0 = std::chrono::steady_clock::now();
        CHECK(s->set_region(r) == std::nullopt);
        std::printf("  one more masked pixel: %.0f ms\n",
                    std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
        CHECK(s->region_in_sync());

        // RONI + mask; window reaching the sensor edge is exact in this mode.
        r.mode    = RoiMode::RONI;
        r.windows = {{260, 260, 60, 60}};
        CHECK(s->set_region(r) == std::nullopt);
        c = count_pixels();
        std::cout << "Combined RONI window [260,260 60x60] + masked block:\n";
        print_density("RONI window incl. last row/column", density(c, {260, 260, 60, 60}));
        print_density("masked block", density(c, inner));
        print_density("elsewhere", density_outside(c, {{260, 260, 60, 60}, inner}));
        CHECK(density(c, {260, 260, 60, 60}) < 0.02 * density_outside(c, {{260, 260, 60, 60}, inner}) + 0.001);
        CHECK(density(c, inner) < 0.02 * density_outside(c, {{260, 260, 60, 60}, inner}) + 0.001);

        // The region must survive a stream restart (the app re-applies it).
        t0 = std::chrono::steady_clock::now();
        CHECK(cam.set_streaming(false) == std::nullopt);
        CHECK(cam.set_streaming(true) == std::nullopt);
        std::printf("  stream restart incl. re-applying the region: %.0f ms\n",
                    std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
        CHECK(s->region_in_sync());
        c = count_pixels();
        print_density("after restart: RONI window", density(c, {260, 260, 60, 60}));
        print_density("after restart: masked block", density(c, inner));
        print_density("after restart: elsewhere", density_outside(c, {{260, 260, 60, 60}, inner}));
        CHECK(density(c, {260, 260, 60, 60}) < 0.02 * density_outside(c, {{260, 260, 60, 60}, inner}) + 0.001);
        CHECK(density(c, inner) < 0.02 * density_outside(c, {{260, 260, 60, 60}, inner}) + 0.001);

        // Windows only again, after a restart -> ROI unit, must hold too.
        eb::RegionConfig w_only;
        w_only.windows = {win};
        CHECK(s->set_region(w_only) == std::nullopt);
        CHECK(s->region_method() == eb::RegionMethod::RoiWindows);
        CHECK(cam.set_streaming(false) == std::nullopt);
        CHECK(cam.set_streaming(true) == std::nullopt);
        CHECK(s->region_in_sync());
        c = count_pixels();
        print_density("windows only, after restart: inside", density(c, win));
        print_density("windows only, after restart: outside", density_outside(c, {win}));
        CHECK(density_outside(c, {win}) < 0.02 * density(c, win) + 0.001);

        CHECK(s->reset_to_defaults() == std::nullopt);
        CHECK(s->region_in_sync());
        c = count_pixels();
        print_density("region cleared: whole sensor", density(c, full));
        CHECK(density(c, full) > 0.3 * base_density);
    }

    // --- ERC -----------------------------------------------------------------------------------------
    {
        const auto e = s->erc();
        std::printf("ERC: enabled %d, rate %u, range [%u, %u], default %u\n", e.enabled, e.rate, e.min_rate,
                    e.max_rate, e.default_rate);
        const double before = cam.stats().event_rate;
        CHECK(s->set_erc(true, 20000) == std::nullopt);
        CHECK(s->erc().enabled && s->erc().rate == 20000);
        std::this_thread::sleep_for(std::chrono::milliseconds(1500));
        const double during = cam.stats().event_rate;
        std::printf("  event rate %.0f ev/s -> %.0f ev/s with ERC at 20000 ev/s\n", before, during);
        if (before > 40000) {
            CHECK(during < 0.5 * before);
        }
        CHECK(cam.set_streaming(false) == std::nullopt);
        CHECK(cam.set_streaming(true) == std::nullopt);
        std::this_thread::sleep_for(std::chrono::milliseconds(1500));
        const double after_restart = cam.stats().event_rate;
        std::printf("  after a stream restart: %.0f ev/s\n", after_restart);
        if (before > 40000) {
            CHECK(after_restart < 0.5 * before);
        }
        CHECK(s->set_erc(true, 500'000'000).has_value()); // out of range
        CHECK(s->set_erc(false, e.default_rate) == std::nullopt);
        CHECK(!s->erc().enabled);
    }

    // --- Sync (read only here: a lone camera must stay standalone) ----------------------------------
    CHECK(s->sync_mode() == eb::SyncMode::Standalone);

    // --- Stream stop/start, test pattern -------------------------------------------------------------
    {
        cam.set_slicing_enabled(true);
        cam.take_latest();
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        const auto before = cam.take_latest().slice;
        CHECK(cam.set_streaming(false) == std::nullopt);
        const auto n0 = cam.stats().events_total;
        // The UI reads every setting back once a second, also while the sensor is powered off.
        try {
            const auto b = s->biases();
            CHECK(!b.empty());
            const auto e = s->erc();
            CHECK(e.max_rate > 0);
            (void)s->sync_mode();
            CHECK(s->test_pattern().has_value());
            CHECK(s->region_in_sync());
            std::cout << "  settings read back while stopped: OK (" << b.size() << " biases)\n";
        } catch (const std::exception &ex) {
            std::cout << "  reading settings while stopped threw: " << ex.what() << '\n';
            CHECK(false);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        CHECK(cam.stats().events_total == n0);
        CHECK(cam.set_streaming(true) == std::nullopt);
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        const auto after = cam.take_latest().slice;
        std::cout << "Stream restart: last packet before stop ends at t=" << (before ? before->t_end : -1)
                  << " us, a packet 0.3 s after restart ends at t=" << (after ? after->t_end : -1) << " us\n";
        const auto c = count_pixels();
        print_density("after stream stop/start", density(c, full));
        CHECK(density(c, full) > 0.05);

        const auto patterns = s->test_patterns();
        for (const auto &[i, name] : patterns) {
            std::cout << "  test pattern " << i << ": " << name << '\n';
        }
        CHECK(cam.set_test_pattern(1) == std::nullopt); // "Time base"
        CHECK(s->test_pattern() == 1);
        const auto tp = count_pixels();
        print_density("test pattern 1 (Time base)", density(tp, full));
        CHECK(cam.set_test_pattern(0) == std::nullopt); // back to "Pixel Array"
        CHECK(s->test_pattern() == 0);
        const auto back = count_pixels();
        print_density("back to Pixel Array", density(back, full));
        CHECK(density(back, full) > 0.05);
    }

    // --- Camera state JSON round trip ---------------------------------------------------------------
    {
        CHECK(s->set_bias("bias_diff_off", 50) == std::nullopt);
        eb::RegionConfig r;
        r.windows = {win, {0, 0, 320, 10}}; // the second one touches the sensor edge
        r.mode    = RoiMode::RONI;
        r.user_mask.set(5, 300, false);
        CHECK(s->set_region(r) == std::nullopt);
        const auto file = std::filesystem::temp_directory_path() / "eb_settings_test.json";
        CHECK(s->save_state(file) == std::nullopt);
        CHECK(s->reset_to_defaults() == std::nullopt);
        CHECK(s->region().windows.empty());
        CHECK(s->load_state(file) == std::nullopt);
        for (const auto &b : s->biases()) {
            if (b.name == "bias_diff_off") {
                CHECK(b.value == 50);
            }
        }
        const auto &lr = s->region();
        CHECK(lr.windows.size() == 2 && lr.windows[0] == win && lr.windows[1] == RoiWindow({0, 0, 320, 10}));
        CHECK(lr.mode == RoiMode::RONI && lr.windows_enabled);
        CHECK(!lr.user_mask.enabled(5, 300) && lr.user_mask.disabled_count() == 1);
        CHECK(s->region_in_sync());
        std::filesystem::remove(file);
    }

    // --- Reset everything ------------------------------------------------------------------------------
    CHECK(s->reset_to_defaults() == std::nullopt);
    CHECK(s->roi_windows().empty());
    CHECK(s->roi_mode() == RoiMode::ROI);
    CHECK(s->pixel_mask() && s->pixel_mask()->disabled_count() == 0);
    CHECK(s->region_in_sync());
    for (const auto &b : s->biases()) {
        CHECK(b.value == b.default_value);
    }
    CHECK(!s->erc().enabled);
    const auto end = count_pixels();
    print_density("after reset to defaults", density(end, full));

    for (const auto &e : cam.take_errors()) {
        std::cout << "camera error: " << e << '\n';
    }
    cam.close();
    return test_result();
}
