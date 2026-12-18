#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "eb_engine/event_frame.h"
#include "eb_engine/orbit_camera.h"
#include "eb_engine/point_set.h"

namespace eb_pi_studio {

/// One cube of the voxel view. Packed (12 bytes), sent to the GPU as is.
struct VoxelInstance {
    std::uint16_t x, y, t, unused;
    eb::Rgba colour;
};

/// OpenGL ES 3 renderer for the 3D views: events as points or voxels as cubes, inside the outline
/// of the (x, y, t) volume. Draws into its own texture, which the UI shows as an image.
/// The volume is centred on the origin: the longer sensor side is 1 unit, time is kTimeLength
/// units along z with the newest events at +z.
/// Must be created, used and destroyed with the GL context current.
class Scene3D {
public:
    static constexpr float kTimeLength = 1.5f;

    Scene3D() = default;
    ~Scene3D();
    Scene3D(const Scene3D &)            = delete;
    Scene3D &operator=(const Scene3D &) = delete;

    /// Replace what is drawn. Sizes are the sensor's.
    void set_points(const std::vector<eb::EventPoint> &points, int width, int height);
    void set_voxels(const std::vector<VoxelInstance> &voxels, int width, int height, int cell_px, int time_bins);

    struct View {
        int width = 0, height = 0; ///< texture size, pixels
        eb::Mat4 view_projection{};
        eb::Rgba background, on, off, outline;
        float point_size = 2.0f;

        bool operator==(const View &o) const;
    };
    /// Renders if anything changed since the last call. Returns false on a GL error (see error()).
    bool render(const View &view);

    const std::string &error() const {
        return error_;
    }
    /// For ImGui::Image(); the first row is the bottom one.
    void *imgui_id() const {
        return reinterpret_cast<void *>(static_cast<std::uintptr_t>(color_));
    }
    /// Half the size of the volume along x, y, z.
    eb::Vec3 half_size() const;

private:
    enum class Content { None, Points, Voxels };

    bool init();
    bool resize(int width, int height);
    unsigned int build_program(const char *vertex_src, const char *fragment_src);

    std::string error_;
    bool initialised_ = false;
    unsigned int point_prog_ = 0, cube_prog_ = 0, line_prog_ = 0;
    unsigned int point_vao_ = 0, cube_vao_ = 0, line_vao_ = 0;
    unsigned int point_vbo_ = 0, cube_vbo_ = 0, instance_vbo_ = 0, line_vbo_ = 0;
    unsigned int fbo_ = 0, color_ = 0, depth_ = 0;
    int fb_width_ = 0, fb_height_ = 0;

    Content content_ = Content::None;
    int count_       = 0; ///< points or cubes
    int sensor_width_ = 1, sensor_height_ = 1;
    int cell_px_ = 1, time_bins_ = 1;
    bool dirty_ = true;
    View last_view_;
};

} // namespace eb_pi_studio
