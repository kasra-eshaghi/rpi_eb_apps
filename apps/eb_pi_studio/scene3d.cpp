#include "scene3d.h"

#include <algorithm>
#include <cstddef>
#include <utility>

#include <GLES3/gl3.h>

namespace eb_pi_studio {
namespace {

// u_half: half size of the volume; u_sensor: sensor width and height in pixels.
constexpr const char *kPointVs = R"(#version 300 es
precision highp float;
layout(location = 0) in vec4 a_event; // x, y (pixels), t (0..65535), polarity
uniform mat4 u_vp;
uniform vec3 u_half;
uniform vec2 u_sensor;
uniform float u_size;
uniform vec3 u_on, u_off;
out vec3 v_colour;
void main() {
    vec3 f = vec3((a_event.xy + 0.5) / u_sensor, a_event.z / 65535.0); // 0..1
    gl_Position  = u_vp * vec4((f * 2.0 - 1.0) * vec3(1.0, -1.0, 1.0) * u_half, 1.0);
    gl_PointSize = u_size;
    v_colour     = a_event.w > 0.5 ? u_on : u_off;
}
)";

constexpr const char *kCubeVs = R"(#version 300 es
precision highp float;
layout(location = 0) in vec3 a_corner; // 0..1
layout(location = 1) in vec3 a_normal;
layout(location = 2) in vec3 a_cell;
layout(location = 3) in vec4 a_colour;
uniform mat4 u_vp;
uniform vec3 u_half;
uniform vec2 u_sensor;
uniform float u_cell, u_bins;
out vec3 v_colour;
void main() {
    vec3 c = a_cell + mix(vec3(0.05), vec3(0.95), a_corner); // small gap between cubes
    // Cells at the right and bottom edges may be cut off by the sensor's border.
    vec3 f = vec3(min(c.xy * u_cell / u_sensor, vec2(1.0)), c.z / u_bins);
    gl_Position = u_vp * vec4((f * 2.0 - 1.0) * vec3(1.0, -1.0, 1.0) * u_half, 1.0);
    // Fixed shade per face direction, so the cubes' edges are visible.
    vec3 n   = abs(a_normal);
    v_colour = a_colour.rgb * (n.z * 1.0 + n.y * 0.8 + n.x * 0.6);
}
)";

constexpr const char *kLineVs = R"(#version 300 es
precision highp float;
layout(location = 0) in vec3 a_pos; // -1..1
uniform mat4 u_vp;
uniform vec3 u_half;
uniform vec3 u_line;
out vec3 v_colour;
void main() {
    gl_Position = u_vp * vec4(a_pos * u_half, 1.0);
    v_colour    = u_line;
}
)";

constexpr const char *kFs = R"(#version 300 es
precision mediump float;
in vec3 v_colour;
out vec4 o_colour;
void main() {
    o_colour = vec4(v_colour, 1.0);
}
)";

void set_colour(GLuint prog, const char *name, const eb::Rgba &c) {
    glUniform3f(glGetUniformLocation(prog, name), c.r / 255.0f, c.g / 255.0f, c.b / 255.0f);
}

} // namespace

bool Scene3D::View::operator==(const View &o) const {
    return width == o.width && height == o.height && view_projection == o.view_projection &&
           background == o.background && on == o.on && off == o.off && outline == o.outline &&
           point_size == o.point_size;
}

Scene3D::~Scene3D() {
    if (!initialised_) {
        return;
    }
    for (GLuint p : {point_prog_, cube_prog_, line_prog_}) {
        glDeleteProgram(p);
    }
    const GLuint vaos[] = {point_vao_, cube_vao_, line_vao_};
    glDeleteVertexArrays(3, vaos);
    const GLuint vbos[] = {point_vbo_, cube_vbo_, instance_vbo_, line_vbo_};
    glDeleteBuffers(4, vbos);
    glDeleteFramebuffers(1, &fbo_);
    glDeleteTextures(1, &color_);
    glDeleteRenderbuffers(1, &depth_);
}

unsigned int Scene3D::build_program(const char *vertex_src, const char *fragment_src) {
    const GLuint prog = glCreateProgram();
    char msg[512]     = {};
    for (const auto &[type, src] : {std::pair<GLenum, const char *>{GL_VERTEX_SHADER, vertex_src},
                                    std::pair<GLenum, const char *>{GL_FRAGMENT_SHADER, fragment_src}}) {
        const GLuint sh = glCreateShader(type);
        glShaderSource(sh, 1, &src, nullptr);
        glCompileShader(sh);
        GLint ok = 0;
        glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
        if (!ok) {
            glGetShaderInfoLog(sh, sizeof(msg), nullptr, msg);
            error_ = std::string("3D view: shader error: ") + msg;
        }
        glAttachShader(prog, sh);
        glDeleteShader(sh); // freed together with the program
    }
    glLinkProgram(prog);
    GLint ok = 0;
    glGetProgramiv(prog, GL_LINK_STATUS, &ok);
    if (!ok && error_.empty()) {
        glGetProgramInfoLog(prog, sizeof(msg), nullptr, msg);
        error_ = std::string("3D view: shader link error: ") + msg;
    }
    return prog;
}

bool Scene3D::init() {
    if (initialised_) {
        return error_.empty();
    }
    initialised_ = true;
    point_prog_  = build_program(kPointVs, kFs);
    cube_prog_   = build_program(kCubeVs, kFs);
    line_prog_   = build_program(kLineVs, kFs);

    glGenBuffers(1, &point_vbo_);
    glGenBuffers(1, &cube_vbo_);
    glGenBuffers(1, &instance_vbo_);
    glGenBuffers(1, &line_vbo_);
    glGenVertexArrays(1, &point_vao_);
    glGenVertexArrays(1, &cube_vao_);
    glGenVertexArrays(1, &line_vao_);

    glBindVertexArray(point_vao_);
    glBindBuffer(GL_ARRAY_BUFFER, point_vbo_);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 4, GL_UNSIGNED_SHORT, GL_FALSE, sizeof(eb::EventPoint), nullptr);

    // Cube: 6 faces x 2 triangles; position and normal per vertex.
    std::vector<float> cube;
    for (int axis = 0; axis < 3; ++axis) {
        for (int side = 0; side < 2; ++side) {
            for (const auto &[u, v] : {std::pair<int, int>{0, 0}, {1, 0}, {1, 1}, {0, 0}, {1, 1}, {0, 1}}) {
                float p[3], n[3] = {0, 0, 0};
                p[axis]           = static_cast<float>(side);
                p[(axis + 1) % 3] = static_cast<float>(u);
                p[(axis + 2) % 3] = static_cast<float>(v);
                n[axis]           = side ? 1.0f : -1.0f;
                cube.insert(cube.end(), p, p + 3);
                cube.insert(cube.end(), n, n + 3);
            }
        }
    }
    glBindVertexArray(cube_vao_);
    glBindBuffer(GL_ARRAY_BUFFER, cube_vbo_);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(cube.size() * sizeof(float)), cube.data(), GL_STATIC_DRAW);
    for (GLuint i = 0; i < 2; ++i) {
        glEnableVertexAttribArray(i);
        glVertexAttribPointer(i, 3, GL_FLOAT, GL_FALSE, 6 * sizeof(float),
                              reinterpret_cast<const void *>(i * 3 * sizeof(float)));
    }
    glBindBuffer(GL_ARRAY_BUFFER, instance_vbo_);
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 3, GL_UNSIGNED_SHORT, GL_FALSE, sizeof(VoxelInstance), nullptr);
    glVertexAttribDivisor(2, 1);
    glEnableVertexAttribArray(3);
    glVertexAttribPointer(3, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(VoxelInstance),
                          reinterpret_cast<const void *>(offsetof(VoxelInstance, colour)));
    glVertexAttribDivisor(3, 1);

    // Outline: the 12 edges of the volume.
    std::vector<float> lines;
    for (int axis = 0; axis < 3; ++axis) {
        for (float a : {-1.0f, 1.0f}) {
            for (float b : {-1.0f, 1.0f}) {
                for (float end : {-1.0f, 1.0f}) {
                    float p[3];
                    p[axis]           = end;
                    p[(axis + 1) % 3] = a;
                    p[(axis + 2) % 3] = b;
                    lines.insert(lines.end(), p, p + 3);
                }
            }
        }
    }
    glBindVertexArray(line_vao_);
    glBindBuffer(GL_ARRAY_BUFFER, line_vbo_);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(lines.size() * sizeof(float)), lines.data(), GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 0, nullptr);

    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    return error_.empty();
}

bool Scene3D::resize(int width, int height) {
    if (width == fb_width_ && height == fb_height_) {
        return true;
    }
    if (fbo_ == 0) {
        glGenFramebuffers(1, &fbo_);
        glGenTextures(1, &color_);
        glGenRenderbuffers(1, &depth_);
    }
    glBindTexture(GL_TEXTURE_2D, color_);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindRenderbuffer(GL_RENDERBUFFER, depth_);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, width, height);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, color_, 0);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depth_);
    const bool ok = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (!ok) {
        error_ = "3D view: cannot create a " + std::to_string(width) + "x" + std::to_string(height) + " framebuffer";
        return false;
    }
    fb_width_  = width;
    fb_height_ = height;
    return true;
}

void Scene3D::set_points(const std::vector<eb::EventPoint> &points, int width, int height) {
    if (!init()) {
        return;
    }
    glBindBuffer(GL_ARRAY_BUFFER, point_vbo_);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(points.size() * sizeof(eb::EventPoint)), points.data(),
                 GL_STREAM_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    content_       = Content::Points;
    count_         = static_cast<int>(points.size());
    sensor_width_  = std::max(1, width);
    sensor_height_ = std::max(1, height);
    dirty_         = true;
}

void Scene3D::set_voxels(const std::vector<VoxelInstance> &voxels, int width, int height, int cell_px, int time_bins) {
    if (!init()) {
        return;
    }
    glBindBuffer(GL_ARRAY_BUFFER, instance_vbo_);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(voxels.size() * sizeof(VoxelInstance)), voxels.data(),
                 GL_STREAM_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    content_       = Content::Voxels;
    count_         = static_cast<int>(voxels.size());
    sensor_width_  = std::max(1, width);
    sensor_height_ = std::max(1, height);
    cell_px_       = cell_px;
    time_bins_     = time_bins;
    dirty_         = true;
}

eb::Vec3 Scene3D::half_size() const {
    const auto longer = static_cast<float>(std::max(sensor_width_, sensor_height_));
    return {0.5f * static_cast<float>(sensor_width_) / longer, 0.5f * static_cast<float>(sensor_height_) / longer,
            0.5f * kTimeLength};
}

bool Scene3D::render(const View &view) {
    if (!dirty_ && view == last_view_) {
        return true;
    }
    if (view.width <= 0 || view.height <= 0 || !init() || !resize(view.width, view.height)) {
        return false;
    }
    glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
    glViewport(0, 0, view.width, view.height);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glClearColor(view.background.r / 255.0f, view.background.g / 255.0f, view.background.b / 255.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    const eb::Vec3 half = half_size();
    const auto use      = [&](GLuint prog) {
        glUseProgram(prog);
        glUniformMatrix4fv(glGetUniformLocation(prog, "u_vp"), 1, GL_FALSE, view.view_projection.data());
        glUniform3fv(glGetUniformLocation(prog, "u_half"), 1, half.data());
        glUniform2f(glGetUniformLocation(prog, "u_sensor"), static_cast<float>(sensor_width_),
                    static_cast<float>(sensor_height_)); // ignored where unused
    };

    use(line_prog_);
    set_colour(line_prog_, "u_line", view.outline);
    glBindVertexArray(line_vao_);
    glDrawArrays(GL_LINES, 0, 24);

    if (content_ == Content::Points && count_ > 0) {
        use(point_prog_);
        glUniform1f(glGetUniformLocation(point_prog_, "u_size"), view.point_size);
        set_colour(point_prog_, "u_on", view.on);
        set_colour(point_prog_, "u_off", view.off);
        glBindVertexArray(point_vao_);
        glDrawArrays(GL_POINTS, 0, count_);
    } else if (content_ == Content::Voxels && count_ > 0) {
        use(cube_prog_);
        glUniform1f(glGetUniformLocation(cube_prog_, "u_cell"), static_cast<float>(cell_px_));
        glUniform1f(glGetUniformLocation(cube_prog_, "u_bins"), static_cast<float>(time_bins_));
        glBindVertexArray(cube_vao_);
        glDrawArraysInstanced(GL_TRIANGLES, 0, 36, count_);
    }

    glBindVertexArray(0);
    glUseProgram(0);
    glDisable(GL_DEPTH_TEST);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    last_view_ = view;
    dirty_     = false;
    return true;
}

} // namespace eb_pi_studio
