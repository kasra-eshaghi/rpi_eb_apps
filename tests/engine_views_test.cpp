// Unit tests for the view-mode data: sampling, history cap,
// TimeSurface, PointSet, VoxelGrid, OrbitCamera. Needs no camera and no display.
#include <cmath>
#include <memory>
#include <set>
#include <vector>

#include "eb_engine/colormap.h"
#include "eb_engine/orbit_camera.h"
#include "eb_engine/point_set.h"
#include "eb_engine/recent_events.h"
#include "eb_engine/time_surface.h"
#include "eb_engine/voxel_grid.h"
#include "test_check.h"

using Metavision::EventCD;

namespace {

eb::EventWindow make_window(std::vector<EventCD> events, Metavision::timestamp t_begin, Metavision::timestamp t_end) {
    auto slice     = std::make_shared<eb::EventSlice>();
    slice->events  = std::move(events);
    slice->t_begin = t_begin;
    slice->t_end   = t_end;
    return eb::EventWindow::from_slice(slice);
}

std::vector<EventCD> ramp(Metavision::timestamp t0, Metavision::timestamp step, int n) {
    std::vector<EventCD> ev;
    for (int i = 0; i < n; ++i) {
        ev.emplace_back(static_cast<unsigned short>(i % 32), static_cast<unsigned short>(i / 32 % 32),
                        static_cast<short>(i % 2), t0 + i * step);
    }
    return ev;
}

void test_sampling() {
    CHECK(eb::sampling_stride(0, 10) == 1);
    CHECK(eb::sampling_stride(10, 10) == 1);
    CHECK(eb::sampling_stride(11, 10) == 2);
    const auto w = make_window(ramp(0, 1, 3200), 0, 3200);
    std::size_t n = 0;
    Metavision::timestamp prev = -1;
    std::set<int> columns;
    eb::for_each_sampled(w, 32, [&](const EventCD &ev) {
        CHECK(ev.t > prev);
        prev = ev.t;
        ++n;
        columns.insert(ev.x);
    });
    CHECK(n == 100);
    CHECK(columns.size() > 16); // a fixed step of 32 would always hit the same column
}

void test_history_cap() {
    eb::RecentEvents r(100);
    r.set_keep_us(1'000'000);
    const auto ev = ramp(0, 10, 250);
    r.push(ev.data(), ev.data() + 50); // t 0..490
    r.push(ev.data() + 50, ev.data() + 100); // t 500..990
    CHECK(r.window(10'000).size() == 100); // at the cap: nothing dropped

    // 150 events > cap of 100: the oldest buffer goes, and the window says so.
    r.push(ev.data() + 100, ev.data() + 150); // t 1000..1490
    auto w = r.window(10'000);
    CHECK(w.size() == 100 && w.t_begin == 500 && w.t_end == 1491);
    w = r.window(100); // not affected
    CHECK(w.t_begin == 1391 && w.size() == 10);
}

void test_time_surface() {
    eb::TimeSurface s(4, 3);
    s.update(make_window({{0, 0, 1, 1000}, {1, 0, 0, 1500}, {2, 0, 1, 1999}, {9, 9, 1, 1999}}, 1000, 2000),
             eb::Colormap::Gray);
    CHECK(s.value(2, 0) == 255); // newest
    CHECK(s.value(1, 0) > 120 && s.value(1, 0) < 135); // half way
    CHECK(s.value(0, 0) == 0);   // at the start of the window
    CHECK(s.value(3, 2) == 0);   // never fired
    CHECK(s.rgba()[2 * 4] == 255 && s.rgba()[2 * 4 + 3] == 255);

    // Next, overlapping window: old pixels fade, the new one is on top.
    s.update(make_window({{1, 0, 0, 1500}, {2, 0, 1, 1999}, {3, 2, 1, 2499}}, 1500, 2500), eb::Colormap::Gray);
    CHECK(s.value(3, 2) == 255);
    CHECK(s.value(2, 0) > 120 && s.value(2, 0) < 135);
    CHECK(s.value(0, 0) == 0);

    // The clock restarted: nothing of the old events may remain.
    s.update(make_window({{0, 1, 1, 99}}, 0, 100), eb::Colormap::Gray);
    CHECK(s.value(0, 1) == 255);
    CHECK(s.value(2, 0) == 0 && s.value(3, 2) == 0);

    // A longer window over the same end brings older events back in (accumulation made longer).
    const auto all = make_window({{1, 1, 1, 5200}, {2, 2, 1, 5999}}, 5000, 6000);
    s.update(make_window({{2, 2, 1, 5999}}, 5900, 6000), eb::Colormap::Gray);
    CHECK(s.value(1, 1) == 0);
    s.update(all, eb::Colormap::Gray);
    CHECK(s.value(1, 1) > 40);

    // No events yet: all zero, also near t = 0.
    s.reset();
    s.update(eb::EventWindow(), eb::Colormap::Gray);
    CHECK(s.value(0, 0) == 0);
}

void test_point_set() {
    eb::PointSet ps;
    ps.build(make_window({{5, 6, 1, 100}, {7, 8, 0, 150}, {400, 8, 0, 160}}, 100, 200), 320, 320, 1000);
    CHECK(ps.total == 3 && ps.stride == 1 && ps.points.size() == 2); // one event outside the sensor
    CHECK(ps.points[0].x == 5 && ps.points[0].y == 6 && ps.points[0].p == 1 && ps.points[0].t == 0);
    CHECK(ps.points[1].p == 0 && std::abs(ps.points[1].t - 32767) <= 1);

    ps.build(make_window(ramp(0, 1, 10'000), 0, 10'000), 320, 320, 3000);
    CHECK(ps.total == 10'000 && ps.stride == 4 && ps.points.size() == 2500);
    ps.build(eb::EventWindow(), 320, 320, 3000);
    CHECK(ps.points.empty() && ps.total == 0);
}

void test_voxel_grid() {
    eb::VoxelGrid g;
    eb::VoxelSettings s;
    s.cell_px   = 10;
    s.time_bins = 4;
    const auto w = make_window({{0, 0, 1, 0}, {9, 9, 1, 10}, {5, 5, 0, 99}, {10, 0, 0, 100}, {319, 319, 1, 399}}, 0, 400);
    g.build(w, 320, 320, s, 1000);
    CHECK(g.occupied() == 3 && g.voxels().size() == 3 && g.max_count() == 3 && g.stride() == 1);
    const auto &v = g.voxels();
    CHECK(v[0].x == 0 && v[0].y == 0 && v[0].t == 0 && v[0].on == 2 && v[0].off == 1);
    CHECK(v[1].x == 1 && v[1].y == 0 && v[1].t == 1 && v[1].on == 0 && v[1].off == 1);
    CHECK(v[2].x == 31 && v[2].y == 31 && v[2].t == 3 && v[2].on == 1);

    g.build(w, 320, 320, s, 1); // only the fullest cell
    CHECK(g.occupied() == 3 && g.voxels().size() == 1 && g.voxels()[0].count() == 3);

    s.min_events = 2; // hides the two single-event cells
    g.build(w, 320, 320, s, 1000);
    CHECK(g.occupied() == 1 && g.voxels()[0].count() == 3);
    s.min_events = 1;

    s.cell_px = 7; // does not divide 320: the last cell is a partial one
    g.build(w, 320, 320, s, 1000);
    CHECK(g.voxels().back().x == 45);
    s.cell_px = 0;
    CHECK(s.clamped().cell_px == eb::VoxelSettings::kMinCell);

    // Above the counting limit, counts are scaled back up.
    const auto n = static_cast<int>(eb::VoxelGrid::kMaxEventsCounted) + 100'000;
    g.build(make_window(ramp(0, 1, n), 0, n), 32, 32, eb::VoxelSettings{32, 1, 1}, 1000);
    CHECK(g.stride() == 2);
    CHECK(std::abs(static_cast<double>(g.max_count()) / n - 1.0) < 0.01);
}

void test_orbit_camera() {
    using Preset = eb::OrbitCamera::Preset;
    eb::OrbitCamera cam;
    float x = 0, y = 0, x2 = 0, y2 = 0;
    cam.set_preset(Preset::Front);
    auto m = cam.view_projection(1.0f);
    CHECK(eb::project(m, {0, 0, 0}, x, y) && std::abs(x - 0.5f) < 1e-4f && std::abs(y - 0.5f) < 1e-4f);
    CHECK(eb::project(m, {0.5f, 0.5f, 0}, x, y) && x > 0.5f && x < 1.0f && y < 0.5f && y > 0.0f); // right, up
    CHECK(!eb::project(m, {0, 0, 10}, x, y)); // behind the camera

    cam.set_preset(Preset::Side); // newest (+z) to the right
    CHECK(eb::project(cam.view_projection(1.0f), {0, 0.2f, 0.5f}, x, y) && x > 0.6f && y < 0.5f);
    cam.set_preset(Preset::Top); // newest at the bottom, x still to the right
    CHECK(eb::project(cam.view_projection(1.0f), {0.2f, 0, 0.5f}, x, y) && x > 0.5f && y > 0.6f);

    // The scene follows the mouse: the near side moves with an orbit drag, everything with a pan.
    cam.set_preset(Preset::Front);
    cam.orbit(0.1f, 0.1f);
    CHECK(eb::project(cam.view_projection(1.0f), {0, 0, 0.5f}, x, y) && x > 0.5f && y > 0.5f);
    cam.set_preset(Preset::Front);
    cam.pan(0.1f, 0.2f);
    CHECK(eb::project(cam.view_projection(1.0f), {0, 0, 0}, x, y));
    CHECK(std::abs(x - 0.6f) < 1e-3f && std::abs(y - 0.7f) < 1e-3f);

    cam.set_preset(Preset::Front);
    eb::project(cam.view_projection(1.0f), {0.5f, 0, 0}, x, y);
    cam.zoom(2);
    eb::project(cam.view_projection(1.0f), {0.5f, 0, 0}, x2, y2);
    CHECK(x2 > x);
}

void test_colormap() {
    const auto &gray = eb::colormap_lut(eb::Colormap::Gray);
    CHECK((gray[0] == eb::Rgba{0, 0, 0, 255}) && (gray[255] == eb::Rgba{255, 255, 255, 255}));
    const auto &jet = eb::colormap_lut(eb::Colormap::Jet);
    CHECK(jet[0].b > jet[0].r && jet[255].r > jet[255].b); // old = blue, new = red
}

} // namespace

int main() {
    test_sampling();
    test_history_cap();
    test_time_surface();
    test_point_set();
    test_voxel_grid();
    test_orbit_camera();
    test_colormap();
    return test_result();
}
