#include "eb_engine/camera_settings.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <exception>
#include <fstream>
#include <sstream>

#include <unistd.h>

#include <nlohmann/json.hpp>

#include <metavision/hal/device/device.h>
#include <metavision/hal/facilities/i_camera_synchronization.h>
#include <metavision/hal/facilities/i_erc_module.h>
#include <metavision/hal/facilities/i_ll_biases.h>
#include <metavision/hal/facilities/i_roi.h>
#include <metavision/sdk/stream/camera.h>

namespace eb {
namespace {

std::string trim(const std::string &s) {
    const auto b = s.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) {
        return {};
    }
    const auto e = s.find_last_not_of(" \t\r\n");
    return s.substr(b, e - b + 1);
}

template <typename F>
Error guarded(const std::string &what, F &&f) {
    try {
        return f();
    } catch (const std::exception &e) {
        return what + ": " + e.what();
    }
}

} // namespace

BiasFile parse_bias_file(const std::string &text) {
    BiasFile out;
    std::istringstream in(text);
    std::string line;
    int line_no = 0;
    while (std::getline(in, line)) {
        ++line_no;
        const std::string t = trim(line);
        if (t.empty() || t[0] == '%') {
            continue; // blank or header line
        }
        std::istringstream ls(t);
        std::string value_str, sep, name;
        ls >> value_str >> sep >> name;
        int value = 0;
        try {
            std::size_t used = 0;
            value            = std::stoi(value_str, &used);
            if (used != value_str.size()) {
                throw std::invalid_argument("trailing characters");
            }
        } catch (const std::exception &) {
            out.errors.push_back("line " + std::to_string(line_no) + ": '" + t + "'");
            continue;
        }
        if (sep != "%" || name.empty()) {
            out.errors.push_back("line " + std::to_string(line_no) + ": '" + t + "'");
            continue;
        }
        out.values[name] = value;
    }
    return out;
}

CameraSettings::CameraSettings(Metavision::Camera &camera, std::unique_ptr<SensorControls> controls) :
    camera_(camera), controls_(std::move(controls)) {
    auto &device = camera_.get_device();
    biases_      = device.get_facility<Metavision::I_LL_Biases>();
    roi_         = device.get_facility<Metavision::I_ROI>();
    erc_         = device.get_facility<Metavision::I_ErcModule>();
    sync_        = device.get_facility<Metavision::I_CameraSynchronization>();
    width_       = camera_.geometry().get_width();
    height_      = camera_.geometry().get_height();
    region_.user_mask = PixelMask(width_, height_);

    // Opening the camera resets the ROI unit (whole sensor on), but the mask control may still hold
    // a mask from an earlier session, which the driver would re-apply at the next stream start.
    // Start from a clean, known region: mask control all on.
    if (has_pixel_mask()) {
        const PixelMask all_on(width_, height_);
        auto m = pixel_mask();
        if (!m || *m != all_on) {
            set_pixel_mask(all_on); // best effort; region_in_sync() reports a failure
        }
    }
}

CameraSettings::~CameraSettings() = default;

// --- Biases ------------------------------------------------------------------------------------

std::vector<BiasState> CameraSettings::biases() const {
    std::vector<BiasState> out;
    if (!biases_) {
        return out;
    }
    for (const auto &[name, value] : biases_->get_all_biases()) {
        BiasState b;
        b.name  = name;
        b.value = value;
        if (controls_ && controls_->has(name)) {
            const auto &ci  = controls_->info(name);
            b.min           = static_cast<int>(ci.minimum);
            b.max           = static_cast<int>(ci.maximum);
            b.default_value = static_cast<int>(ci.default_value);
        } else {
            // No subdevice: OpenEB's recommended range (for the v4l2 plugin, the driver range).
            Metavision::LL_Bias_Info info;
            biases_->get_bias_info(name, info);
            std::tie(b.min, b.max) = info.get_bias_recommended_range();
            b.default_value        = value;
        }
        out.push_back(b);
    }
    return out;
}

Error CameraSettings::set_bias(const std::string &name, int value) {
    if (!biases_) {
        return std::string("This camera has no biases");
    }
    for (const auto &b : biases()) {
        if (b.name == name) {
            if (value < b.min || value > b.max) {
                return "Bias " + name + " = " + std::to_string(value) + " is outside the driver range [" +
                       std::to_string(b.min) + ", " + std::to_string(b.max) + "]";
            }
            return guarded("Setting " + name, [&]() -> Error {
                if (!biases_->set(name, value)) {
                    return "Setting " + name + " was refused";
                }
                return std::nullopt;
            });
        }
    }
    return "Unknown bias '" + name + "'";
}

Error CameraSettings::reset_bias(const std::string &name) {
    for (const auto &b : biases()) {
        if (b.name == name) {
            return set_bias(name, b.default_value);
        }
    }
    return "Unknown bias '" + name + "'";
}

Error CameraSettings::reset_all_biases() {
    for (const auto &b : biases()) {
        if (b.value != b.default_value) {
            if (auto err = set_bias(b.name, b.default_value)) {
                return err;
            }
        }
    }
    return std::nullopt;
}

Error CameraSettings::save_bias_file(const std::filesystem::path &path) const {
    if (!biases_) {
        return std::string("This camera has no biases");
    }
    return guarded("Saving " + path.string(), [&]() -> Error {
        biases_->save_to_file(path); // same format as metavision_viewer
        return std::nullopt;
    });
}

Error CameraSettings::load_bias_file(const std::filesystem::path &path) {
    if (!biases_) {
        return std::string("This camera has no biases");
    }
    if (path.extension() != ".bias") {
        return "Not a .bias file: " + path.string();
    }
    std::ifstream f(path);
    if (!f) {
        return "Cannot read " + path.string();
    }
    std::stringstream ss;
    ss << f.rdbuf();
    const BiasFile file = parse_bias_file(ss.str());
    if (!file.errors.empty()) {
        return "Cannot parse " + path.string() + ", " + file.errors.front();
    }
    if (file.values.empty()) {
        return "No biases in " + path.string();
    }
    // Check everything first, then set.
    const auto current = biases();
    for (const auto &[name, value] : file.values) {
        auto it = std::find_if(current.begin(), current.end(), [&](const BiasState &b) { return b.name == name; });
        if (it == current.end()) {
            return "Unknown bias '" + name + "' in " + path.string();
        }
        if (value < it->min || value > it->max) {
            return "Bias " + name + " = " + std::to_string(value) + " in " + path.string() +
                   " is outside the driver range [" + std::to_string(it->min) + ", " + std::to_string(it->max) + "]";
        }
    }
    for (const auto &[name, value] : file.values) {
        if (auto err = set_bias(name, value)) {
            return err;
        }
    }
    return std::nullopt;
}

// --- ROI ---------------------------------------------------------------------------------------

int CameraSettings::max_roi_windows() const {
    return roi_ ? static_cast<int>(std::min<std::size_t>(roi_->get_max_supported_windows_count(),
                                                         driver_abi::kMaxRoiWindows))
                : 0;
}

std::vector<RoiWindow> CameraSettings::roi_windows() const {
    std::vector<RoiWindow> out;
    driver_abi::RoiSet set{};
    if (controls_ && controls_->get_compound("roi_set", &set, sizeof(set))) {
        for (std::uint32_t i = 0; i < std::min<std::uint32_t>(set.n, driver_abi::kMaxRoiWindows); ++i) {
            const auto &r = set.rois[i];
            out.push_back({static_cast<int>(r.x), static_cast<int>(r.y), static_cast<int>(r.width),
                           static_cast<int>(r.height)});
        }
    }
    return out;
}

RoiMode CameraSettings::roi_mode() const {
    if (roi_) {
        try {
            return roi_->get_mode() == Metavision::I_ROI::Mode::RONI ? RoiMode::RONI : RoiMode::ROI;
        } catch (const std::exception &) {
        }
    }
    return RoiMode::ROI;
}

Error CameraSettings::set_roi_mode(RoiMode mode) {
    if (!roi_) {
        return std::string("This camera has no ROI");
    }
    return guarded("Setting the ROI mode", [&]() -> Error {
        if (!roi_->set_mode(mode == RoiMode::RONI ? Metavision::I_ROI::Mode::RONI : Metavision::I_ROI::Mode::ROI)) {
            return std::string("Setting the ROI mode was refused");
        }
        return std::nullopt;
    });
}

Error CameraSettings::set_roi(const std::vector<RoiWindow> &windows, RoiMode mode) {
    if (!roi_) {
        return std::string("This camera has no ROI");
    }
    std::vector<Metavision::I_ROI::Window> ws;
    for (const auto &w : windows) {
        const RoiWindow c = clamp_window_for_driver(w, width_, height_);
        if (c.width > 0 && c.height > 0) {
            ws.emplace_back(c.x, c.y, c.width, c.height);
        }
    }
    if (ws.empty()) {
        if (auto err = clear_roi()) {
            return err;
        }
        return set_roi_mode(mode);
    }
    if (static_cast<int>(ws.size()) > max_roi_windows()) {
        return "Too many windows: " + std::to_string(ws.size()) + ", the sensor takes at most " +
               std::to_string(max_roi_windows());
    }
    if (auto err = set_roi_mode(mode)) {
        return err;
    }
    return guarded("Setting the ROI windows", [&]() -> Error {
        if (!roi_->set_windows(ws)) {
            return std::string("The driver refused the ROI windows");
        }
        roi_->enable(true); // plugin-side flag only; kept consistent for Camera::save
        return std::nullopt;
    });
}

Error CameraSettings::clear_roi() {
    if (!controls_) {
        return std::string("No sensor subdevice: cannot reset the ROI");
    }
    if (auto err = controls_->press_button("roi_reset")) {
        return err;
    }
    if (roi_) {
        roi_->enable(false);
    }
    return std::nullopt;
}

// --- Pixel mask --------------------------------------------------------------------------------

bool CameraSettings::has_pixel_mask() const {
    return controls_ && controls_->has("pxl_set") && width_ == driver_abi::kGridWidth &&
           height_ == driver_abi::kGridHeight;
}

std::optional<PixelMask> CameraSettings::pixel_mask() const {
    if (!has_pixel_mask()) {
        return std::nullopt;
    }
    auto grid = std::make_unique<driver_abi::Grid>();
    if (!controls_->get_compound("pxl_set", grid.get(), sizeof(*grid))) {
        return std::nullopt;
    }
    return PixelMask::from_grid(*grid);
}

Error CameraSettings::set_pixel_mask(const PixelMask &mask) {
    if (!has_pixel_mask()) {
        return std::string("This camera has no per-pixel mask");
    }
    if (mask.width() != width_ || mask.height() != height_) {
        return std::string("Pixel mask size does not match the sensor");
    }
    const auto grid = std::make_unique<driver_abi::Grid>(mask.to_grid());
    return controls_->set_compound("pxl_set", grid.get(), sizeof(*grid));
}

// --- ERC ---------------------------------------------------------------------------------------

ErcState CameraSettings::erc() const {
    ErcState s;
    if (!erc_) {
        return s;
    }
    try {
        s.enabled = erc_->is_enabled();
        s.rate    = erc_->get_cd_event_rate();
    } catch (const std::exception &) {
    }
    s.default_rate = s.rate;
    if (controls_ && controls_->has("erc_rate")) {
        // Driver range. (The plugin's own min/max getters read the int64 control with the wrong
        // type and return garbage.)
        const auto &ci = controls_->info("erc_rate");
        s.min_rate     = static_cast<std::uint32_t>(std::max<std::int64_t>(0, ci.minimum));
        s.max_rate     = static_cast<std::uint32_t>(std::min<std::int64_t>(ci.maximum, UINT32_MAX));
        s.default_rate = static_cast<std::uint32_t>(ci.default_value);
    } else {
        try {
            s.min_rate = erc_->get_min_supported_cd_event_rate();
            s.max_rate = erc_->get_max_supported_cd_event_rate();
        } catch (const std::exception &) {
        }
        if (s.min_rate > s.max_rate) {
            s.min_rate = s.max_rate = 0;
        }
    }
    return s;
}

Error CameraSettings::set_erc(bool enabled, std::uint32_t rate) {
    if (!erc_) {
        return std::string("This camera has no ERC");
    }
    const ErcState cur = erc();
    if (rate < cur.min_rate || rate > cur.max_rate) {
        return "ERC rate " + std::to_string(rate) + " ev/s is outside the driver range [" +
               std::to_string(cur.min_rate) + ", " + std::to_string(cur.max_rate) + "]";
    }
    return guarded("Setting the ERC", [&]() -> Error {
        if (!enabled) {
            if (cur.enabled && !erc_->enable(false)) {
                return std::string("The driver refused to disable the ERC");
            }
            if (rate != cur.rate && !erc_->set_cd_event_rate(rate)) { // stored; applied when enabled
                return std::string("The driver refused the ERC rate");
            }
            return std::nullopt;
        }
        // Driver quirk: it programs the rate into the sensor only when the rate control changes
        // while the ERC is enabled. So enable first, then write the rate; if the control already
        // holds that value, write a neighbouring (in-range) value first so the change is seen.
        if (!cur.enabled && !erc_->enable(true)) {
            return std::string("The driver refused to enable the ERC");
        }
        if (erc_->get_cd_event_rate() == rate) {
            const std::uint32_t nudge = rate > cur.min_rate ? rate - 1 : rate + 1;
            if (!erc_->set_cd_event_rate(nudge)) {
                return std::string("The driver refused the ERC rate");
            }
        }
        if (!erc_->set_cd_event_rate(rate)) {
            return std::string("The driver refused the ERC rate");
        }
        return std::nullopt;
    });
}

Error CameraSettings::reapply_erc() {
    if (!erc_) {
        return std::nullopt;
    }
    const ErcState cur = erc();
    return cur.enabled ? set_erc(true, cur.rate) : std::nullopt;
}

// --- Sync --------------------------------------------------------------------------------------

SyncMode CameraSettings::sync_mode() const {
    if (sync_) {
        try {
            switch (sync_->get_mode()) {
            case Metavision::I_CameraSynchronization::SyncMode::MASTER:
                return SyncMode::Master;
            case Metavision::I_CameraSynchronization::SyncMode::SLAVE:
                return SyncMode::Slave;
            default:
                break;
            }
        } catch (const std::exception &) {
        }
    }
    return SyncMode::Standalone;
}

Error CameraSettings::set_sync_mode(SyncMode mode) {
    if (!sync_) {
        return std::string("This camera has no sync control");
    }
    return guarded("Setting the sync mode", [&]() -> Error {
        bool ok = false;
        switch (mode) {
        case SyncMode::Standalone:
            ok = sync_->set_mode_standalone();
            break;
        case SyncMode::Master:
            ok = sync_->set_mode_master();
            break;
        case SyncMode::Slave:
            ok = sync_->set_mode_slave();
            break;
        }
        if (!ok) {
            return std::string("The driver refused the sync mode");
        }
        return std::nullopt;
    });
}

// --- Test pattern ------------------------------------------------------------------------------

bool CameraSettings::has_test_pattern() const {
    return controls_ && controls_->has("test_pattern");
}

std::map<std::int64_t, std::string> CameraSettings::test_patterns() const {
    return has_test_pattern() ? controls_->info("test_pattern").menu : std::map<std::int64_t, std::string>{};
}

std::optional<std::int64_t> CameraSettings::test_pattern() const {
    return has_test_pattern() ? controls_->get("test_pattern") : std::nullopt;
}

Error CameraSettings::set_test_pattern_while_stopped(std::int64_t index) {
    if (!has_test_pattern()) {
        return std::string("This camera has no test pattern control");
    }
    return controls_->set_menu("test_pattern", index);
}

// --- Region: windows + pixel mask ----------------------------------------------------------------

PixelMask combined_mask(const RegionConfig &region, int width, int height) {
    PixelMask m(width, height);
    const bool use_windows = region.windows_active();
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            bool on = true;
            if (use_windows) {
                bool inside = false;
                for (const auto &w : region.windows) {
                    inside = inside || w.contains(x, y);
                }
                on = region.mode == RoiMode::ROI ? inside : !inside;
            }
            if (region.user_mask.width() == width && region.user_mask.height() == height) {
                on = on && region.user_mask.enabled(x, y);
            }
            m.set(x, y, on);
        }
    }
    return m;
}

RegionMethod region_method_for(const RegionConfig &region) {
    if (region.user_mask.disabled_count() > 0) {
        return RegionMethod::PixelMask;
    }
    return region.windows_active() ? RegionMethod::RoiWindows : RegionMethod::None;
}

namespace {

bool rows_equal(const driver_abi::Grid &a, const driver_abi::Grid &b, int y) {
    return std::memcmp(a.rows[y].vectors, b.rows[y].vectors, sizeof(a.rows[y].vectors)) == 0;
}

} // namespace

Error CameraSettings::write_mask_forced(const PixelMask &target) {
    // The driver only rewrites rows that differ from what it last wrote, but after an ROI-unit
    // reset or a sensor power cycle the hardware no longer matches that. So first write a copy in
    // which every unchanged row differs by one pixel, then the target: every row gets written.
    auto current = std::make_unique<driver_abi::Grid>();
    if (!controls_->get_compound("pxl_set", current.get(), sizeof(*current))) {
        return std::string("Cannot read the pixel mask control");
    }
    auto want  = std::make_unique<driver_abi::Grid>(target.to_grid());
    auto nudge = std::make_unique<driver_abi::Grid>(*want);
    bool any   = false;
    for (int y = 0; y < driver_abi::kGridHeight; ++y) {
        if (rows_equal(*current, *want, y)) {
            nudge->rows[y].vectors[0] ^= 1u; // pixel (0, y), for a moment
            any = true;
        }
    }
    if (any) {
        if (auto err = controls_->set_compound("pxl_set", nudge.get(), sizeof(*nudge))) {
            return err;
        }
    }
    return controls_->set_compound("pxl_set", want.get(), sizeof(*want));
}

Error CameraSettings::apply_region(const RegionConfig &region, bool force) {
    const RegionMethod method = region_method_for(region);
    if (method != RegionMethod::None && !has_pixel_mask() && method == RegionMethod::PixelMask) {
        return std::string("This camera has no per-pixel mask");
    }
    if (static_cast<int>(region.windows.size()) > driver_abi::kMaxRoiWindows) {
        return "Too many windows: at most " + std::to_string(driver_abi::kMaxRoiWindows);
    }
    const PixelMask all_on(width_, height_);

    switch (method) {
    case RegionMethod::None:
    case RegionMethod::RoiWindows: {
        // Mask control back to all-on first (it would override rows of the windows), then the
        // ROI unit, which programs the whole pixel array.
        if (has_pixel_mask()) {
            auto m = pixel_mask();
            if (!m || *m != all_on) {
                if (auto err = set_pixel_mask(all_on)) {
                    return err;
                }
            }
        }
        if (!has_roi()) {
            return method == RegionMethod::None ? Error{} : Error{std::string("This camera has no ROI")};
        }
        if (auto err = clear_roi()) {
            return err;
        }
        if (method == RegionMethod::RoiWindows) {
            if (auto err = set_roi(region.windows, region.mode)) {
                return err;
            }
        } else if (auto err = set_roi_mode(RoiMode::ROI)) {
            return err;
        }
        break;
    }
    case RegionMethod::PixelMask: {
        const PixelMask target = combined_mask(region, width_, height_);
        const bool from_other  = applied_method_ != RegionMethod::PixelMask;
        if (from_other || force) {
            // ROI unit to "whole sensor" (it programs every pixel on), then every row of the mask.
            if (has_roi()) {
                if (auto err = clear_roi()) {
                    return err;
                }
                if (auto err = set_roi_mode(RoiMode::ROI)) {
                    return err;
                }
            }
            if (auto err = write_mask_forced(target)) {
                return err;
            }
        } else if (auto err = set_pixel_mask(target)) { // only changed rows are written
            return err;
        }
        break;
    }
    }
    applied_method_ = method;
    return std::nullopt;
}

Error CameraSettings::set_region(const RegionConfig &region) {
    RegionConfig r = region;
    if (r.user_mask.width() != width_ || r.user_mask.height() != height_) {
        r.user_mask = PixelMask(width_, height_);
    }
    for (auto &w : r.windows) { // inside the sensor
        const int x0 = std::clamp(w.x, 0, width_), y0 = std::clamp(w.y, 0, height_);
        const int x1 = std::clamp(w.x + w.width, x0, width_), y1 = std::clamp(w.y + w.height, y0, height_);
        w = {x0, y0, x1 - x0, y1 - y0};
    }
    r.windows.erase(std::remove_if(r.windows.begin(), r.windows.end(),
                                   [](const RoiWindow &w) { return w.width <= 0 || w.height <= 0; }),
                    r.windows.end());
    auto err = apply_region(r, false);
    if (!err) {
        region_ = r;
    }
    return err;
}

Error CameraSettings::reapply_region() {
    return apply_region(region_, true);
}

bool CameraSettings::region_in_sync() const {
    const RegionMethod method = region_method_for(region_);
    const auto windows        = roi_windows();
    const auto mask           = pixel_mask();
    const PixelMask all_on(width_, height_);
    switch (method) {
    case RegionMethod::None:
        return windows.empty() && (!mask || *mask == all_on);
    case RegionMethod::RoiWindows: {
        std::vector<RoiWindow> expect;
        for (const auto &w : region_.windows) {
            const RoiWindow c = clamp_window_for_driver(w, width_, height_);
            if (c.width > 0 && c.height > 0) {
                expect.push_back(c);
            }
        }
        return windows == expect && roi_mode() == region_.mode && (!mask || *mask == all_on);
    }
    case RegionMethod::PixelMask:
        return windows.empty() && mask && *mask == combined_mask(region_, width_, height_);
    }
    return false;
}

Error CameraSettings::reapply_after_restart() {
    std::string errors;
    if (auto e = reapply_erc()) {
        errors += *e;
    }
    if (region_method() != RegionMethod::None || !region_in_sync()) {
        if (auto e = reapply_region()) {
            errors += (errors.empty() ? "" : "; ") + *e;
        }
    }
    return errors.empty() ? Error{} : Error{errors};
}

// --- Whole camera ------------------------------------------------------------------------------

Error CameraSettings::reset_to_defaults() {
    std::string errors;
    auto note = [&errors](const Error &e) {
        if (e) {
            errors += (errors.empty() ? "" : "; ") + *e;
        }
    };
    if (has_biases()) {
        note(reset_all_biases());
    }
    if (has_roi() || has_pixel_mask()) {
        RegionConfig none;
        none.user_mask = PixelMask(width_, height_);
        note(apply_region(none, true));
        region_ = none;
    }
    if (has_erc()) {
        const auto e = erc();
        note(set_erc(false, e.default_rate));
    }
    if (has_sync()) {
        note(set_sync_mode(SyncMode::Standalone));
    }
    if (!errors.empty()) {
        return errors;
    }
    return std::nullopt;
}

Error CameraSettings::save_state(const std::filesystem::path &path) const {
    return guarded("Saving " + path.string(), [&]() -> Error {
        if (!camera_.save(path)) {
            return "OpenEB could not save the camera state to " + path.string();
        }
        std::ifstream in(path);
        nlohmann::json j = nlohmann::json::parse(in);
        in.close();

        // OpenEB's schema: windows as the ROI unit takes them (metavision_viewer -j loads these).
        auto &roi     = j["roi_state"];
        roi["window"] = nlohmann::json::array();
        for (const auto &w : region_.windows) {
            const RoiWindow c = clamp_window_for_driver(w, width_, height_);
            if (c.width > 0 && c.height > 0) {
                roi["window"].push_back({{"x", c.x}, {"y", c.y}, {"width", c.width}, {"height", c.height}});
            }
        }
        roi["enabled"] = region_.windows_active();
        roi["mode"]    = region_.mode == RoiMode::RONI ? "RONI" : "ROI";

        // Exact windows and the user's pixel mask: no OpenEB representation for this plugin;
        // ignored by metavision_viewer.
        auto &ext              = j["eb_pi_studio"];
        ext["version"]         = 2;
        ext["windows_enabled"] = region_.windows_enabled;
        ext["windows"]         = nlohmann::json::array();
        for (const auto &w : region_.windows) {
            ext["windows"].push_back({{"x", w.x}, {"y", w.y}, {"width", w.width}, {"height", w.height}});
        }
        ext["disabled_pixels"] = nlohmann::json::array();
        for (int y = 0; y < region_.user_mask.height(); ++y) {
            for (int x = 0; x < region_.user_mask.width(); ++x) {
                if (!region_.user_mask.enabled(x, y)) {
                    ext["disabled_pixels"].push_back({x, y});
                }
            }
        }
        std::ofstream out(path);
        out << j.dump(1) << '\n';
        if (!out) {
            return "Cannot write " + path.string();
        }
        return std::nullopt;
    });
}

Error CameraSettings::load_state(const std::filesystem::path &path) {
    return guarded("Loading " + path.string(), [&]() -> Error {
        std::ifstream in(path);
        if (!in) {
            return "Cannot read " + path.string();
        }
        const nlohmann::json j = nlohmann::json::parse(in);

        // 1. Check values against the driver ranges before anything is sent.
        if (j.contains("ll_biases_state") && j["ll_biases_state"].contains("bias")) {
            const auto current = biases();
            for (const auto &b : j["ll_biases_state"]["bias"]) {
                const std::string name = b.at("name").get<std::string>();
                const int value        = b.at("value").get<int>();
                auto it = std::find_if(current.begin(), current.end(), [&](const BiasState &s) { return s.name == name; });
                if (it == current.end()) {
                    return "Unknown bias '" + name + "' in " + path.string();
                }
                if (value < it->min || value > it->max) {
                    return "Bias " + name + " = " + std::to_string(value) + " is outside the driver range [" +
                           std::to_string(it->min) + ", " + std::to_string(it->max) + "]";
                }
            }
        }
        if (j.contains("event_rate_control_state") && j["event_rate_control_state"].contains("cd_event_count") &&
            erc_) {
            const auto count = j["event_rate_control_state"]["cd_event_count"].get<std::int64_t>();
            const auto e     = erc();
            if (count < e.min_rate || count > e.max_rate) {
                return "ERC rate " + std::to_string(count) + " is outside the driver range";
            }
        }

        // 2. The region: our exact copy if present, else OpenEB's windows.
        RegionConfig region;
        region.user_mask = PixelMask(width_, height_);
        auto read_windows = [&](const nlohmann::json &arr) {
            for (const auto &w : arr) {
                region.windows.push_back({w.value("x", 0), w.value("y", 0), w.value("width", 0), w.value("height", 0)});
            }
        };
        if (j.contains("roi_state")) {
            region.mode            = j["roi_state"].value("mode", "ROI") == "RONI" ? RoiMode::RONI : RoiMode::ROI;
            region.windows_enabled = j["roi_state"].value("enabled", true);
        }
        if (j.contains("eb_pi_studio") && j["eb_pi_studio"].contains("windows")) {
            read_windows(j["eb_pi_studio"]["windows"]);
            region.windows_enabled = j["eb_pi_studio"].value("windows_enabled", region.windows_enabled);
        } else if (j.contains("roi_state") && j["roi_state"].contains("window")) {
            read_windows(j["roi_state"]["window"]);
        }
        if (static_cast<int>(region.windows.size()) > driver_abi::kMaxRoiWindows) {
            return "Too many ROI windows in " + path.string();
        }
        if (j.contains("eb_pi_studio") && j["eb_pi_studio"].contains("disabled_pixels")) {
            for (const auto &p : j["eb_pi_studio"]["disabled_pixels"]) {
                const int x = p.at(0).get<int>(), y = p.at(1).get<int>();
                if (x < 0 || y < 0 || x >= width_ || y >= height_) {
                    return "Pixel (" + std::to_string(x) + ", " + std::to_string(y) + ") is outside the sensor";
                }
                region.user_mask.set(x, y, false);
            }
        }

        // 3. Biases, ERC, sync through OpenEB; the region is ours (OpenEB's plugin would send
        //    edge windows the driver rejects, and knows nothing of the mask).
        nlohmann::json for_openeb = j;
        for_openeb.erase("roi_state");
        const auto tmp = std::filesystem::temp_directory_path() /
                         ("eb_pi_studio_state_" + std::to_string(::getpid()) + ".json");
        {
            std::ofstream out(tmp);
            out << for_openeb.dump(1);
        }
        const bool ok = camera_.load(tmp);
        std::filesystem::remove(tmp);
        if (!ok) {
            return "OpenEB could not load " + path.string();
        }
        if (has_roi() || has_pixel_mask()) {
            if (auto err = set_region(region)) {
                return err;
            }
        }
        return std::nullopt;
    });
}

} // namespace eb
