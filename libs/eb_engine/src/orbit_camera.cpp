#include "eb_engine/orbit_camera.h"

#include <algorithm>
#include <cmath>

namespace eb {
namespace {

constexpr float kPi              = 3.14159265f;
constexpr float kHalfPi          = kPi / 2;
constexpr float kTanHalfFov      = 0.364f; // 40 degrees
constexpr float kNear            = 0.02f;
constexpr float kFar             = 50.0f;
constexpr float kDefaultDistance = 3.5f;
constexpr float kMinDistance     = 0.1f;
constexpr float kMaxDistance     = 20.0f;

float dot(const Vec3 &a, const Vec3 &b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

} // namespace

void OrbitCamera::set_preset(Preset preset) {
    target_   = {0, 0, 0};
    distance_ = kDefaultDistance;
    yaw_      = preset == Preset::Default ? -0.75f : preset == Preset::Side ? -kHalfPi : 0.0f;
    pitch_    = preset == Preset::Default ? 0.4f : preset == Preset::Top ? kHalfPi : 0.0f;
}

void OrbitCamera::orbit(float dx, float dy) {
    yaw_   = std::remainder(yaw_ - dx * kPi, 2 * kPi);
    pitch_ = std::clamp(pitch_ + dy * kPi, -kHalfPi, kHalfPi);
}

void OrbitCamera::pan(float dx, float dy) {
    const Basis b     = basis();
    const float scale = 2 * kTanHalfFov * distance_; // view height at the target
    for (int i = 0; i < 3; ++i) {
        target_[i] = std::clamp(target_[i] + (-dx * b.right[i] + dy * b.up[i]) * scale, -5.0f, 5.0f);
    }
}

void OrbitCamera::zoom(float steps) {
    distance_ = std::clamp(distance_ * std::pow(1.15f, -steps), kMinDistance, kMaxDistance);
}

OrbitCamera::Basis OrbitCamera::basis() const {
    const float cy = std::cos(yaw_), sy = std::sin(yaw_), cp = std::cos(pitch_), sp = std::sin(pitch_);
    return {{cy, 0, -sy}, {-sp * sy, cp, -sp * cy}, {cp * sy, sp, cp * cy}};
}

Mat4 OrbitCamera::view_projection(float aspect) const {
    const Basis b = basis();
    const Vec3 eye = {target_[0] + distance_ * b.back[0], target_[1] + distance_ * b.back[1],
                      target_[2] + distance_ * b.back[2]};
    aspect         = std::max(aspect, 0.01f);
    // In a view narrower than tall, fit the field of view to the width instead.
    const float f  = std::min(1.0f, aspect) / kTanHalfFov;
    const float fx = f / aspect;
    const float za = -(kFar + kNear) / (kFar - kNear), zb = -2 * kFar * kNear / (kFar - kNear);
    const float tx = -dot(b.right, eye), ty = -dot(b.up, eye), tz = -dot(b.back, eye);
    Mat4 m{};
    for (int i = 0; i < 3; ++i) {
        m[i * 4 + 0] = fx * b.right[i];
        m[i * 4 + 1] = f * b.up[i];
        m[i * 4 + 2] = za * b.back[i];
        m[i * 4 + 3] = -b.back[i];
    }
    m[12] = fx * tx;
    m[13] = f * ty;
    m[14] = za * tz + zb;
    m[15] = -tz;
    return m;
}

bool project(const Mat4 &m, const Vec3 &p, float &x, float &y) {
    const float w = m[3] * p[0] + m[7] * p[1] + m[11] * p[2] + m[15];
    if (w <= 1e-4f) {
        return false;
    }
    x = 0.5f + 0.5f * (m[0] * p[0] + m[4] * p[1] + m[8] * p[2] + m[12]) / w;
    y = 0.5f - 0.5f * (m[1] * p[0] + m[5] * p[1] + m[9] * p[2] + m[13]) / w;
    return true;
}

} // namespace eb
