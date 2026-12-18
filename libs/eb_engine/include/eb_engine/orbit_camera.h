#pragma once

#include <array>

namespace eb {

using Vec3 = std::array<float, 3>;
using Mat4 = std::array<float, 16>; ///< column-major, as OpenGL expects

/// Perspective camera that orbits a target, for the 3D views. World axes: x right, y up,
/// z = time (newest towards +z). At yaw = pitch = 0 it looks along -z, so x and y appear as in
/// the event frame with the newest events in front.
class OrbitCamera {
public:
    enum class Preset {
        Default, ///< three-quarter view
        Front,   ///< x to the right, y up (like the event frame)
        Side,    ///< time to the right, y up
        Top,     ///< x to the right, time downwards
    };

    OrbitCamera() {
        set_preset(Preset::Default);
    }
    void set_preset(Preset preset);

    /// Mouse drag in fractions of the view height (right / down positive); the scene follows.
    void orbit(float dx, float dy);
    void pan(float dx, float dy);
    /// Positive steps move closer.
    void zoom(float steps);

    /// World to clip space. aspect = width / height of the view.
    Mat4 view_projection(float aspect) const;

private:
    struct Basis {
        Vec3 right, up, back;
    };
    Basis basis() const;

    float yaw_ = 0.0f, pitch_ = 0.0f; ///< radians
    float distance_ = 1.0f;
    Vec3 target_    = {0, 0, 0};
};

/// Projects a world point to the view: x, y in 0..1 from the top left. False if behind the camera.
bool project(const Mat4 &view_projection, const Vec3 &p, float &x, float &y);

} // namespace eb
