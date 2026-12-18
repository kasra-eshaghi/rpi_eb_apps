#pragma once

#include <cstdint>

namespace eb_pi_studio {

/// An RGBA8 OpenGL ES texture, nearest-neighbour filtered (event pixels stay sharp when zoomed).
/// Must be created, used and destroyed with the GL context current.
class GlTexture {
public:
    GlTexture() = default;
    ~GlTexture();
    GlTexture(const GlTexture &)            = delete;
    GlTexture &operator=(const GlTexture &) = delete;

    /// Uploads a tightly packed RGBA8 image, (re)allocating the texture if the size changed.
    void upload(const std::uint8_t *rgba, int width, int height);

    bool valid() const {
        return id_ != 0;
    }
    /// For ImGui::Image().
    void *imgui_id() const {
        return reinterpret_cast<void *>(static_cast<std::uintptr_t>(id_));
    }
    int width() const {
        return width_;
    }
    int height() const {
        return height_;
    }

private:
    unsigned int id_ = 0;
    int width_ = 0, height_ = 0;
};

} // namespace eb_pi_studio
