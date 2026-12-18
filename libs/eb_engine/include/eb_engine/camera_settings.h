#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "eb_engine/sensor_controls.h"
#include "eb_engine/sensor_payloads.h"

namespace Metavision {
class Camera;
class I_LL_Biases;
class I_ROI;
class I_ErcModule;
class I_CameraSynchronization;
} // namespace Metavision

namespace eb {

/// Error message, or nothing on success.
using Error = std::optional<std::string>;

struct BiasState {
    std::string name;
    int value         = 0; ///< read back from the camera
    int min           = 0; ///< driver range
    int max           = 0;
    int default_value = 0;
};

enum class RoiMode { ROI, RONI };
enum class SyncMode { Standalone, Master, Slave };

/// Which pixels may produce events: ROI/RONI windows plus a per-pixel mask, as the user set them.
struct RegionConfig {
    std::vector<RoiWindow> windows; ///< at most driver_abi::kMaxRoiWindows
    RoiMode mode         = RoiMode::ROI;
    bool windows_enabled = true;    ///< false: windows kept but not applied
    PixelMask user_mask;            ///< pixels the user (or the hot-pixel finder) turned off

    bool windows_active() const {
        return windows_enabled && !windows.empty();
    }
};

/// How a RegionConfig is programmed into the GenX320. Windows and the pixel mask use the same
/// per-pixel switches in the sensor, so they cannot be programmed independently:
///  - None:       whole sensor active (ROI unit reset, mask all on).
///  - RoiWindows: no masked pixels: windows through the sensor's ROI unit (roi_set). Fast; the
///                driver cannot include the last column/row in a window.
///  - PixelMask:  some masked pixels: windows and mask combined into one per-pixel mask (pxl_set),
///                ROI unit reset. Exact to the pixel, including the edges.
enum class RegionMethod { None, RoiWindows, PixelMask };

/// The per-pixel mask that implements a region: a pixel is on if the windows allow it (inside a
/// window for ROI, outside all windows for RONI; all if no active windows) and the user mask
/// allows it. Pure function.
PixelMask combined_mask(const RegionConfig &region, int width, int height);
RegionMethod region_method_for(const RegionConfig &region);

struct ErcState {
    bool enabled               = false;
    std::uint32_t rate         = 0; ///< events/s
    std::uint32_t min_rate     = 0;
    std::uint32_t max_rate     = 0;
    std::uint32_t default_rate = 0;
};

/// Parses a .bias file ("<value> % <name>" per line, '%' header lines allowed), as written by
/// I_LL_Biases::save_to_file and metavision_viewer. Pure function, for tests.
struct BiasFile {
    std::map<std::string, int> values;
    std::vector<std::string> errors; ///< unparsable lines
};
BiasFile parse_bias_file(const std::string &text);

/// Every camera setting the app can change, each read back from the camera.
///
/// Uses OpenEB facilities where the v4l2 plugin provides them (biases, ROI windows and mode,
/// ERC, sync) and SensorControls for the rest (pixel mask, ROI reset, test pattern). Every value
/// is checked against the driver's range before it is sent. UI thread only.
class CameraSettings {
public:
    /// `controls` may be null (no sensor subdevice found): then only the OpenEB facilities work.
    CameraSettings(Metavision::Camera &camera, std::unique_ptr<SensorControls> controls);
    ~CameraSettings();

    int sensor_width() const {
        return width_;
    }
    int sensor_height() const {
        return height_;
    }
    const SensorControls *controls() const {
        return controls_.get();
    }

    // --- Biases -----------------------------------------------------------------------------
    bool has_biases() const {
        return biases_ != nullptr;
    }
    std::vector<BiasState> biases() const;
    Error set_bias(const std::string &name, int value);
    Error reset_bias(const std::string &name);
    Error reset_all_biases();
    Error save_bias_file(const std::filesystem::path &path) const;
    /// Checks every value in the file against the driver's range first; sets nothing if any fails.
    Error load_bias_file(const std::filesystem::path &path);

    // --- Region: ROI / RONI windows and pixel mask (use these) ----------------------------------
    /// The region as last set through set_region() (app-side; the driver cannot report windows
    /// and mask separately).
    const RegionConfig &region() const {
        return region_;
    }
    RegionMethod region_method() const {
        return region_method_for(region_);
    }
    /// Programs a region, writing as little as possible (a brush stroke only rewrites its rows).
    Error set_region(const RegionConfig &region);
    /// Programs the current region again, forcing every row to be written. Needed after the stream
    /// restarts: the driver re-applies the mask before resetting the ROI unit, which erases it.
    Error reapply_region();
    /// True if the driver's controls hold what the region needs (read back from the camera).
    bool region_in_sync() const;

    // --- Low level: ROI unit and pixel mask on their own (tests; the UI uses set_region) --------
    bool has_roi() const {
        return roi_ != nullptr;
    }
    int max_roi_windows() const;
    /// Windows currently programmed (read back from the driver's roi_set control); empty after
    /// a reset, i.e. the whole sensor is active.
    std::vector<RoiWindow> roi_windows() const;
    RoiMode roi_mode() const;
    /// Programs windows (clipped to what the driver accepts) and the mode. Empty = clear_roi().
    Error set_roi(const std::vector<RoiWindow> &windows, RoiMode mode);
    Error set_roi_mode(RoiMode mode);
    /// Back to the whole sensor (driver control roi_reset).
    Error clear_roi();

    // --- Per-pixel mask ---------------------------------------------------------------------
    bool has_pixel_mask() const;
    /// Read back from the driver's pxl_set control.
    std::optional<PixelMask> pixel_mask() const;
    Error set_pixel_mask(const PixelMask &mask);

    // --- ERC --------------------------------------------------------------------------------
    bool has_erc() const {
        return erc_ != nullptr;
    }
    ErcState erc() const;
    Error set_erc(bool enabled, std::uint32_t rate);
    /// Programs the ERC rate into the sensor again. Needed after the stream restarts: the sensor
    /// powers up with the driver's default rate while the control still shows the old one.
    Error reapply_erc();

    /// After the stream (re)started: ERC rate and region programmed again.
    Error reapply_after_restart();

    // --- Sync -------------------------------------------------------------------------------
    bool has_sync() const {
        return sync_ != nullptr;
    }
    SyncMode sync_mode() const;
    Error set_sync_mode(SyncMode mode);

    // --- Test pattern (changing it needs the stream stopped: see LiveCamera) -------------------
    bool has_test_pattern() const;
    std::map<std::int64_t, std::string> test_patterns() const;
    std::optional<std::int64_t> test_pattern() const;
    /// Only while the camera is stopped.
    Error set_test_pattern_while_stopped(std::int64_t index);

    // --- Whole camera -----------------------------------------------------------------------
    /// Biases, ROI, pixel mask, ERC and sync back to the driver defaults. (Test pattern and
    /// streaming are LiveCamera's.)
    Error reset_to_defaults();

    /// OpenEB camera-state JSON (Camera::save), plus the ROI windows (which the plugin cannot
    /// report to OpenEB; clipped as the ROI unit needs them) and, under the extra key
    /// "eb_pi_studio", the exact windows, whether they are enabled, and the user's pixel mask.
    Error save_state(const std::filesystem::path &path) const;
    /// Checks the file's values against the driver ranges, then Camera::load, then the region.
    Error load_state(const std::filesystem::path &path);

private:
    Metavision::Camera &camera_;
    std::unique_ptr<SensorControls> controls_;
    Metavision::I_LL_Biases *biases_            = nullptr;
    Metavision::I_ROI *roi_                     = nullptr;
    Metavision::I_ErcModule *erc_               = nullptr;
    Metavision::I_CameraSynchronization *sync_  = nullptr;
    int width_ = 0, height_ = 0;
    RegionConfig region_;
    RegionMethod applied_method_ = RegionMethod::None; ///< what is programmed now

    Error write_mask_forced(const PixelMask &target);
    Error apply_region(const RegionConfig &region, bool force);
};

} // namespace eb
