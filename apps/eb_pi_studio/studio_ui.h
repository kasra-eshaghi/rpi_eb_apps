#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <imgui.h>

#include "eb_engine/event_frame.h"
#include "eb_engine/event_slicer.h"
#include "eb_engine/event_window.h"
#include "eb_engine/export_job.h"
#include "eb_engine/file_player.h"
#include "eb_engine/hot_pixels.h"
#include "eb_engine/live_camera.h"
#include "eb_engine/orbit_camera.h"
#include "eb_engine/point_set.h"
#include "eb_engine/rate_meter.h"
#include "eb_engine/recordings.h"
#include "eb_engine/time_surface.h"
#include "eb_engine/voxel_grid.h"
#include "gl_texture.h"
#include "scene3d.h"

namespace eb_pi_studio {

/// Window layout, panels and the live view. Call update() then draw() once per frame
/// between ImGui::NewFrame() and ImGui::Render(), with the GL context current.
class StudioUi {
public:
    StudioUi();
    ~StudioUi();
    StudioUi(const StudioUi &)            = delete;
    StudioUi &operator=(const StudioUi &) = delete;

    /// Pulls new data from the engine (newest slice, errors) and updates the frame texture.
    void update();
    void draw();

    /// Opens the first camera found (command-line option --open).
    void open_first_camera();
    /// Opens a recording and plays it (command-line option --play).
    void open_file(const std::filesystem::path &path);

    /// Adds a line to the log panel and prints it on the terminal.
    void log(std::string line);

    /// True once the user picked File > Quit.
    bool quit_requested() const {
        return quit_requested_;
    }

private:
    // Event colour presets; Custom = the user edited a colour.
    enum class Palette { Dark, Light, CoolWarm, Gray, Custom };

    // How frames are made:
    //  Packets:      one packet (by time / count / mixed) = one frame, shown as soon as it is complete.
    //  Accumulation: like Metavision Studio: every 1/fps seconds, show the last `accumulation` of events.
    enum class FrameMode { Packets, Accumulation };

    /// What the main view draws. All modes draw the same frame (shown_).
    enum class ViewMode { EventFrame, TimeSurface, Points3D, Voxels };
    static bool is_3d(ViewMode m) {
        return m == ViewMode::Points3D || m == ViewMode::Voxels;
    }

    void draw_menu_bar();
    void draw_main_view(float width, float height);
    void draw_side_panel(float width, float height);
    void draw_image_view(); ///< event frame, time surface
    void draw_bottom_panel(float width, float height);
    void draw_status_bar();

    // The open source: the camera or a recording, never both.
    bool source_open() const {
        return camera_.is_open() || player_ != nullptr;
    }
    int source_width() const {
        return player_ ? player_->info().width : camera_.info().width;
    }
    int source_height() const {
        return player_ ? player_->info().height : camera_.info().height;
    }
    /// Puts a frame on screen, whatever it comes from.
    void show_frame(eb::EventWindow window);

    // Recording and playback (playback_panel.cpp).
    void update_recording();
    void update_playback();
    void close_file();
    void start_recording();
    void stop_recording(); ///< does nothing if not recording
    void draw_record_section();
    void draw_files_section();
    void draw_file_info_section();
    void draw_playback_bar(float width, float height);
    float playback_bar_height() const;
    void init_recordings_dir();
    void set_recordings_dir(const std::string &dir);
    void refresh_files();
    eb::PlaybackSettings playback_settings() const;

    // Export (export_panel.cpp).
    void update_export();
    void reset_export_choices(); ///< after opening a file
    void draw_export_section();
    void draw_export_video_options();
    void draw_export_cut_options();
    void draw_cut_range(const ImVec2 &seek_min, const ImVec2 &seek_max); ///< on the seek bar, the last item
    eb::ExportRequest export_request() const;
    void start_export();
    bool exporting() const {
        return export_job_ && export_job_->state() == eb::ExportJob::State::Running;
    }

    void draw_source_section();
    void draw_frames_section();
    void draw_packet_settings();
    void draw_accumulation_settings();
    void draw_display_section();
    void draw_camera_info_section();

    // View modes (view_modes.cpp).
    void draw_view_section();
    void draw_3d_view();
    void set_view_mode(ViewMode mode);
    void rebuild_scene(); ///< 3D modes: shown_ -> scene_

    // Camera settings (settings_panel.cpp).
    void draw_stream_section();
    void draw_biases_section();
    void draw_region_section();
    void draw_hot_pixel_section();
    void draw_erc_section();
    void draw_sync_section();
    void draw_camera_state_section();
    void draw_reset_footer();
    void draw_locked_note(); ///< "Locked while recording", if so
    /// Mouse tools and overlays on the image; `origin`/`zoom` place sensor pixels on screen.
    void handle_image_tools(const ImVec2 &origin, float zoom);
    void draw_image_overlays(const ImVec2 &origin, float zoom);
    void draw_view_banners();
    void rebuild_overlay();

    void init_settings_paths();
    void refresh_settings(); ///< read every setting back from the camera
    void apply_region(const eb::RegionConfig &region, const char *what);
    void reset_camera_to_defaults();
    /// Logs and shows an error; returns true if there was one.
    bool report(const eb::Error &err, const std::string &what);

    void refresh_sources();
    void open_camera(const std::string &serial);
    void close_camera();
    void set_ui_theme(bool dark);
    void set_palette(Palette p);
    void set_paused(bool paused);
    void set_frame_mode(FrameMode mode);
    void apply_history_length();
    void rebuild_frame();

    // --- Layout -----------------------------------------------------------------------------
    float side_panel_width_    = 360.0f;
    float bottom_panel_height_ = 170.0f;
    bool dark_theme_           = true;
    bool show_imgui_demo_      = false;
    bool quit_requested_       = false;

    // --- Source -----------------------------------------------------------------------------
    eb::LiveCamera camera_;
    std::vector<eb::SourceEntry> sources_;
    int selected_source_ = 0;
    std::string source_error_;

    // --- Recording ----------------------------------------------------------------------------
    std::filesystem::path recordings_dir_; ///< the file browser stays inside this folder
    char recordings_dir_edit_[512] = {};
    char record_name_[128]         = {}; ///< empty: a name made from date and time
    eb::LiveCamera::RecordingStatus recording_; ///< refreshed a few times per second
    double next_recording_check_ = 0.0;
    std::uintmax_t free_bytes_   = 0;

    // --- File browser and playback --------------------------------------------------------------
    std::filesystem::path browse_dir_;
    std::vector<eb::RecordingEntry> files_;
    std::string files_error_;
    std::filesystem::path selected_file_;
    std::unique_ptr<eb::FilePlayer> player_; ///< null when no file is open
    int playback_fps_      = 30;   ///< Packets mode: packets shown per second
    float playback_speed_  = 1.0f; ///< Accumulation mode
    bool seek_dragging_    = false; ///< the seek bar is held: playing waits
    eb::RateMeter played_us_;       ///< recording time played per second = measured speed
    double play_started_   = 0.0;   ///< UI time when playing (re)started
    double measured_speed_ = 0.0;   ///< 0 until measured; kept while paused

    // --- Export -------------------------------------------------------------------------------------
    std::unique_ptr<eb::ExportJob> export_job_; ///< the running or last export
    eb::ExportFormat export_format_ = eb::ExportFormat::Hdf5;
    char export_name_[128]          = {}; ///< empty: made from the recording's name
    std::string export_error_;            ///< why the last export could not start
    long long video_accumulation_us_ = 33'333;
    float video_slow_motion_         = 1.0f;
    long long cut_begin_ = 0, cut_end_ = -1; ///< µs from the start of the recording; end -1: its end
    bool cut_dragging_       = false;
    long long cut_drag_from_ = 0;

    // --- Frames (applied to the camera on change) ----------------------------------------------
    FrameMode frame_mode_ = FrameMode::Packets;
    eb::SliceSettings slice_settings_;              ///< Packets mode
    long long accumulation_us_ = 20'000;            ///< Accumulation mode
    int accumulation_fps_      = 30;                ///< Accumulation mode
    double next_frame_time_    = 0.0;               ///< Accumulation mode: UI time (s) of the next frame

    // --- Display ------------------------------------------------------------------------------
    bool paused_      = false;
    Palette palette_  = Palette::Dark;
    float bg_rgb_[3]  = {0, 0, 0};
    float on_rgb_[3]  = {1, 1, 1};
    float off_rgb_[3] = {0, 0, 1};
    bool zoom_fit_    = true;
    float zoom_       = 2.0f;  ///< used when zoom_fit_ is false
    float shown_zoom_ = 1.0f;  ///< zoom actually used in the last frame (for the status bar)

    eb::EventWindow shown_;     ///< events on screen
    bool have_frame_ = false;   ///< shown_ holds a frame (it may have no events)
    eb::EventFrame frame_;
    GlTexture texture_;
    bool frame_dirty_ = false;

    // --- View modes ---------------------------------------------------------------------------
    ViewMode view_mode_       = ViewMode::EventFrame;
    eb::TimeSurface time_surface_;
    eb::Colormap surface_map_ = eb::Colormap::Jet;
    Scene3D scene_;
    eb::OrbitCamera orbit_;
    eb::PointSet points_;
    int max_points_k_ = 1000; ///< thousands
    float point_size_ = 2.0f; ///< screen pixels
    eb::VoxelGrid voxels_;
    eb::VoxelSettings voxel_settings_;
    bool voxel_by_count_ = false; ///< colour by event count instead of polarity
    bool rotating_ = false, panning_ = false; ///< mouse drag in the 3D view

    // --- Statistics ---------------------------------------------------------------------------
    std::uint64_t frames_shown_   = 0;
    std::uint64_t frames_dropped_ = 0; ///< Packets mode: packets never shown (not counted while paused)
    eb::RateMeter shown_rate_;         ///< frames shown per second
    eb::RateMeter dropped_rate_;       ///< Packets mode: packets dropped per second
    int hover_x_ = -1, hover_y_ = -1;  ///< sensor pixel under the mouse, -1 if none

    // --- Camera settings, as read back from the camera (refresh_settings) ------------------------
    struct SettingsCache {
        bool valid = false;
        std::vector<eb::BiasState> biases;
        eb::ErcState erc;
        eb::SyncMode sync = eb::SyncMode::Standalone;
        std::optional<std::int64_t> test_pattern;
        bool region_in_sync = true;
        eb::RegionMethod region_method = eb::RegionMethod::None;
    };
    SettingsCache cam_;
    double next_settings_refresh_ = 0.0;
    std::string settings_error_;       ///< last error from a settings change, shown in the footer
    std::uint32_t erc_rate_edit_ = 0;  ///< ERC rate being typed (applied on Enter / leaving the field)
    bool erc_rate_editing_       = false;
    char bias_path_[512]  = {};     ///< .bias file to load / save
    char state_path_[512] = {};     ///< camera-state JSON to load / save

    // --- Image tools (ROI windows, mask brush) ----------------------------------------------------
    enum class ImageTool { None, DrawWindow, MaskBrush };
    ImageTool tool_     = ImageTool::None;
    bool show_overlays_ = true;
    int brush_size_     = 1;            ///< square brush, pixels per side
    bool dragging_      = false;
    bool drag_masks_    = true;         ///< MaskBrush: left button masks, right button unmasks
    int drag_x0_ = 0, drag_y0_ = 0;     ///< drag start (sensor pixel)
    int drag_x1_ = 0, drag_y1_ = 0;     ///< current drag position (sensor pixel)
    eb::PixelMask brush_mask_;          ///< user mask being painted (applied on release)
    GlTexture overlay_;
    bool overlay_dirty_ = true;
    std::vector<std::uint8_t> overlay_rgba_;

    // --- Hot-pixel finder ---------------------------------------------------------------------------
    float hot_count_s_   = 1.0f;        ///< counting time, s of camera time
    float hot_k_sigma_   = 5.0f;
    std::optional<std::vector<std::uint32_t>> hot_counts_; ///< last count
    eb::HotPixelResult hot_result_;

    // --- Log ----------------------------------------------------------------------------------
    std::vector<std::string> log_lines_;
    bool log_scroll_to_bottom_ = false;
};

} // namespace eb_pi_studio
