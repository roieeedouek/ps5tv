// PS5Tv - Turns decoded pictures into a texture the interface can draw.
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstddef>
#include <cstdint>

#include "gfx/canvas.hpp"
#include "gfx/gl.hpp"

struct AVFrame;

namespace tv
{

class VideoView
{
  public:
    bool init();
    // Uploads one picture (planar YUV, 8 or 10 bits) and converts it to RGB
    // on the GPU, blending the two fields of interlaced ones.
    void show(const AVFrame *frame);
    void clear()
    {
        ready_ = false;
    }

    bool ready() const
    {
        return ready_;
    }
    // First row on top: draw it with gfx::kFullUv.
    GLuint texture() const
    {
        return canvas_.texture();
    }
    // Width over height as it should appear, pixel shape included.
    float aspect() const
    {
        return aspect_;
    }

    // Developer switch: false uploads textures instead, to compare.
    bool uses_buffer() const
    {
        return drew_buffer_;
    }
    void use_buffer(bool on)
    {
        use_buffer_ = on;
    }

  private:
    static constexpr int kSlots = 4;
    static constexpr int kParts = 4;
    struct Slot
    {
        GLuint buffers[kParts] = {};
        GLuint textures[kParts] = {};
        std::uint8_t *memory[kParts] = {};
    };
    bool write_buffer(const AVFrame *frame, const int (&widths)[3], const int (&heights)[3], bool deep);
    void drop_buffers();
    Slot slots_[kSlots];
    int slot_ = 0;
    int buffer_width_ = 0;
    int buffer_height_ = 0;
    int buffer_chroma_width_ = 0;
    int buffer_chroma_height_ = 0;
    bool buffer_deep_ = false;
    bool use_buffer_ = true;
    bool drew_buffer_ = false;
    GLuint buffer_program_ = 0;
    GLint buffer_limit_ = 0;
    void upload(int plane, const AVFrame *frame, int width, int height, bool deep);

    GLuint program_ = 0;
    GLuint vao_ = 0;
    GLuint planes_[3] = {};
    int plane_width_[3] = {};
    int plane_height_[3] = {};
    bool plane_deep_[3] = {};
    hui::gfx::Canvas canvas_;
    float aspect_ = 16.0f / 9.0f;
    bool ready_ = false;
};

} // namespace tv
