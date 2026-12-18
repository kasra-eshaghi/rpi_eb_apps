// Unit tests for the camera-settings logic that needs no camera: region combination (windows +
// pixel mask), driver payload conversion, window clipping, .bias parsing, hot-pixel detection.
#include <vector>

#include "eb_engine/camera_settings.h"
#include "eb_engine/hot_pixels.h"
#include "eb_engine/sensor_payloads.h"
#include "test_check.h"

namespace {

using eb::RegionConfig;
using eb::RegionMethod;
using eb::RoiMode;

void test_region_method() {
    RegionConfig r;
    CHECK(eb::region_method_for(r) == RegionMethod::None);
    r.windows.push_back({10, 10, 5, 5});
    CHECK(eb::region_method_for(r) == RegionMethod::RoiWindows);
    r.windows_enabled = false;
    CHECK(eb::region_method_for(r) == RegionMethod::None);
    r.user_mask.set(3, 3, false);
    CHECK(eb::region_method_for(r) == RegionMethod::PixelMask);
}

void test_combined_mask() {
    RegionConfig r;
    r.windows = {{10, 20, 5, 4}, {100, 100, 2, 2}};
    r.user_mask.set(11, 21, false); // inside window 1
    r.user_mask.set(200, 200, false); // outside both

    r.mode = RoiMode::ROI;
    auto m = eb::combined_mask(r, 320, 320);
    CHECK(m.enabled(10, 20) && m.enabled(14, 23) && m.enabled(101, 101));
    CHECK(!m.enabled(15, 20) && !m.enabled(10, 24) && !m.enabled(0, 0)); // window ends are exclusive
    CHECK(!m.enabled(11, 21));                                          // user mask wins
    CHECK(m.disabled_count() == 320u * 320u - (20 + 4 - 1));            // no "ghost" regions

    r.mode = RoiMode::RONI;
    m      = eb::combined_mask(r, 320, 320);
    CHECK(!m.enabled(10, 20) && !m.enabled(101, 101));
    CHECK(m.enabled(0, 0) && m.enabled(319, 319));
    CHECK(!m.enabled(200, 200));
    CHECK(m.disabled_count() == 20u + 4u + 1u);

    r.windows_enabled = false; // windows ignored, mask only
    m                 = eb::combined_mask(r, 320, 320);
    CHECK(m.disabled_count() == 2);
}

void test_clamp_window_for_driver() {
    const auto c = eb::clamp_window_for_driver({260, 260, 60, 60}, 320, 320);
    CHECK(c.x == 260 && c.y == 260 && c.width == 59 && c.height == 59); // x + width < 320
    const auto d = eb::clamp_window_for_driver({-5, 10, 20, 400}, 320, 320);
    CHECK(d.x == 0 && d.width == 15 && d.y == 10 && d.height == 309);
    const auto e = eb::clamp_window_for_driver({319, 0, 1, 10}, 320, 320);
    CHECK(e.width == 0); // nothing left
}

void test_pixel_mask_grid() {
    eb::PixelMask m;
    CHECK(m.disabled_count() == 0);
    m.set(0, 0, false);
    m.set(31, 5, false);
    m.set(32, 5, false);
    m.set(319, 319, false);
    m.set(400, 0, false); // ignored
    CHECK(m.disabled_count() == 4);
    const auto g = m.to_grid();
    CHECK(g.width == 320 && g.height == 320);
    CHECK((g.rows[0].vectors[0] & 1u) == 0);
    CHECK((g.rows[5].vectors[0] >> 31) == 0);
    CHECK((g.rows[5].vectors[1] & 1u) == 0);
    CHECK((g.rows[319].vectors[9] >> 31) == 0);
    CHECK(g.rows[1].vectors[3] == 0xFFFFFFFFu);
    CHECK(eb::PixelMask::from_grid(g) == m);

    // The value the driver gives the control at boot reads as "all enabled".
    eb::driver_abi::Grid boot{};
    boot.width  = 320;
    boot.height = 320;
    for (auto &row : boot.rows) {
        row.vectors[0] = row.vectors[1] = 0xFFFFFFFFu;
        row.vectors[2]                  = 0x0000FFFFu;
    }
    CHECK(eb::PixelMask::is_driver_boot_value(boot));
    CHECK(eb::PixelMask::from_grid(boot).disabled_count() == 0);
    CHECK(!eb::PixelMask::is_driver_boot_value(g));
}

void test_parse_bias_file() {
    const auto f = eb::parse_bias_file("% gen 3.1 CD standard biases\n"
                                       "51   % bias_diff\n"
                                       "28   % bias_diff_off\n"
                                       "\n"
                                       "  25 % bias_diff_on  \n");
    CHECK(f.errors.empty());
    CHECK(f.values.size() == 3);
    CHECK(f.values.at("bias_diff") == 51 && f.values.at("bias_diff_on") == 25);

    const auto bad = eb::parse_bias_file("abc % bias_fo\n12 bias_hpf\n7x % bias_refr\n");
    CHECK(bad.errors.size() == 3);
    CHECK(bad.values.empty());
}

void test_hot_pixels() {
    std::vector<std::uint32_t> counts(320 * 320, 2);
    counts[10 * 320 + 20]  = 500;
    counts[200 * 320 + 5]  = 900;
    counts[100 * 320 + 99] = 4; // a bit busier, not hot
    const auto r = eb::find_hot_pixels(counts, 320, 320, 5.0);
    CHECK(r.pixels.size() == 2);
    CHECK(r.pixels.size() == 2 && r.pixels[0] == std::make_pair(5, 200)); // most active first
    CHECK(r.threshold > 4.0);
    CHECK(eb::find_hot_pixels(counts, 320, 320, 5.0, 1000).pixels.empty()); // min_count
    CHECK(eb::find_hot_pixels({}, 320, 320, 5.0).pixels.empty());
}

} // namespace

int main() {
    test_region_method();
    test_combined_mask();
    test_clamp_window_for_driver();
    test_pixel_mask_grid();
    test_parse_bias_file();
    test_hot_pixels();
    return test_result();
}
