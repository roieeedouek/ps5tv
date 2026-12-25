// PS5Tv - Turns decoded pictures into a texture the interface can draw.
// SPDX-License-Identifier: GPL-3.0-or-later

#include "tv/video_view.hpp"

#include "gfx/gl_program.hpp"
#include "platform/ps5/system.hpp"

#include <algorithm>

#include <cstddef>
#include <cstdint>
#include <cstring>

extern "C"
{
#include <libavutil/frame.h>
#include <libavutil/pixdesc.h>
}

namespace tv
{

namespace
{

constexpr const char *kVertex = R"(
out vec2 v_uv;
void main()
{
    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
    v_uv = p;
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)";

constexpr const char *kFragment = R"(
uniform sampler2D u_y;
uniform sampler2D u_u;
uniform sampler2D u_v;
uniform vec4 u_range;  // sample scale, black level, luma gain, chroma gain
uniform vec4 u_matrix; // red from V, green from U, green from V, blue from U
uniform float u_line;  // one line of an interlaced picture, else 0
in vec2 v_uv;
out vec4 frag_color;
void main()
{
    float y = texture(u_y, v_uv).r;
    if (u_line > 0.0)
        y = y * 0.5 + 0.25 * (texture(u_y, v_uv - vec2(0.0, u_line)).r + texture(u_y, v_uv + vec2(0.0, u_line)).r);
    y = (y * u_range.x - u_range.y) * u_range.z;
    float u = (texture(u_u, v_uv).r * u_range.x - 128.0 / 255.0) * u_range.w;
    float v = (texture(u_v, v_uv).r * u_range.x - 128.0 / 255.0) * u_range.w;
    frag_color = vec4(clamp(vec3(y + u_matrix.x * v, y - u_matrix.y * u - u_matrix.z * v, y + u_matrix.w * u), 0.0, 1.0), 1.0);
}
)";

// The same picture read straight from a buffer the processor writes. Textures
// have to be rearranged by the driver on every upload: 27 ms for one 1080p
// plane on the PS5, against 0.13 ms this way. The PS5 driver silently drops a
// draw that reads a buffer of more than 1048576 texels, so four samples share a
// texel and luma is split into an upper and a lower half: 4K fits that way.
constexpr const char *kBufferFragment = R"(
uniform samplerBuffer u_y;
uniform samplerBuffer u_y2;
uniform samplerBuffer u_u;
uniform samplerBuffer u_v;
uniform ivec4 u_luma;    // width, height, texels per row, rows in the upper half
uniform ivec4 u_chroma;  // width, height, texels per row
uniform vec4 u_range;
uniform vec4 u_matrix;
uniform float u_line;
out vec4 frag_color;
float luma(int x, int y)
{
    y = clamp(y, 0, u_luma.y - 1);
    if (y < u_luma.w)
        return texelFetch(u_y, y * u_luma.z + (x >> 2))[x & 3];
    return texelFetch(u_y2, (y - u_luma.w) * u_luma.z + (x >> 2))[x & 3];
}
vec2 chroma(ivec2 p)
{
    p = clamp(p, ivec2(0), u_chroma.xy - 1);
    int at = p.y * u_chroma.z + (p.x >> 2);
    return vec2(texelFetch(u_u, at)[p.x & 3], texelFetch(u_v, at)[p.x & 3]);
}
void main()
{
    ivec2 at = ivec2(gl_FragCoord.xy);
    float y = luma(at.x, at.y);
    if (u_line > 0.0)
        y = y * 0.5 + 0.25 * (luma(at.x, at.y - 1) + luma(at.x, at.y + 1));
    y = (y * u_range.x - u_range.y) * u_range.z;
    vec2 p = gl_FragCoord.xy / vec2(u_luma.xy) * vec2(u_chroma.xy) - 0.5;
    ivec2 c = ivec2(floor(p));
    vec2 f = p - vec2(c);
    vec2 uv = mix(mix(chroma(c), chroma(c + ivec2(1, 0)), f.x),
                  mix(chroma(c + ivec2(0, 1)), chroma(c + ivec2(1, 1)), f.x), f.y);
    uv = (uv * u_range.x - 128.0 / 255.0) * u_range.w;
    frag_color = vec4(clamp(vec3(y + u_matrix.x * uv.y, y - u_matrix.y * uv.x - u_matrix.z * uv.y, y + u_matrix.w * uv.x), 0.0, 1.0), 1.0);
}
)";

} // namespace

bool VideoView::init()
{
    buffer_program_ = hui::gfx::build_program("video buffer", kVertex, kBufferFragment);
    glGetIntegerv(GL_MAX_TEXTURE_BUFFER_SIZE, &buffer_limit_);
    hui::sys::log("[TV] buffer texture limit %d", buffer_limit_);
    program_ = hui::gfx::build_program("video", kVertex, kFragment);
    glGenVertexArrays(1, &vao_);
    return program_ != 0;
}

void VideoView::upload(int plane, const AVFrame *frame, int width, int height, bool deep)
{
    glActiveTexture(GL_TEXTURE0 + static_cast<GLenum>(plane));
    const GLenum type = deep ? GL_UNSIGNED_SHORT : GL_UNSIGNED_BYTE;
    if (planes_[plane] == 0 || plane_width_[plane] != width || plane_height_[plane] != height ||
        plane_deep_[plane] != deep)
    {
        if (planes_[plane] != 0)
            glDeleteTextures(1, &planes_[plane]);
        glGenTextures(1, &planes_[plane]);
        glBindTexture(GL_TEXTURE_2D, planes_[plane]);
        glTexImage2D(GL_TEXTURE_2D, 0, deep ? GL_R16 : GL_R8, width, height, 0, GL_RED, type, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        plane_width_[plane] = width;
        plane_height_[plane] = height;
        plane_deep_[plane] = deep;
    }
    else
        glBindTexture(GL_TEXTURE_2D, planes_[plane]);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, frame->linesize[plane] / (deep ? 2 : 1));
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, height, GL_RED, type, frame->data[plane]);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
}

bool VideoView::write_buffer(const AVFrame *frame, const int (&widths)[3], const int (&heights)[3], bool deep)
{
    if (buffer_program_ == 0)
        return false;
    const std::size_t sample = deep ? 2 : 1;
    // Upper luma, lower luma, U, V.
    const int upper = (heights[0] + 1) / 2;
    const int planes[kParts] = {0, 0, 1, 2};
    const int firsts[kParts] = {0, upper, 0, 0};
    const int counts[kParts] = {upper, std::max(1, heights[0] - upper), heights[1], heights[2]};
    std::size_t rows[kParts];
    for (int part = 0; part < kParts; ++part)
    {
        const std::size_t texels = (static_cast<std::size_t>(widths[planes[part]]) + 3) / 4;
        if (texels * static_cast<std::size_t>(counts[part]) > static_cast<std::size_t>(buffer_limit_))
            return false;
        rows[part] = texels * 4 * sample;
    }
    if (buffer_width_ != widths[0] || buffer_height_ != heights[0] || buffer_chroma_width_ != widths[1] ||
        buffer_chroma_height_ != heights[1] || buffer_deep_ != deep)
    {
        drop_buffers();
        const GLbitfield flags = GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT;
        glActiveTexture(GL_TEXTURE0);
        for (Slot &slot : slots_)
            for (int part = 0; part < kParts; ++part)
            {
                const auto bytes = static_cast<GLsizeiptr>(rows[part] * static_cast<std::size_t>(counts[part]));
                glGenBuffers(1, &slot.buffers[part]);
                glBindBuffer(GL_TEXTURE_BUFFER, slot.buffers[part]);
                glBufferStorage(GL_TEXTURE_BUFFER, bytes, nullptr, flags);
                slot.memory[part] = static_cast<std::uint8_t *>(glMapBufferRange(GL_TEXTURE_BUFFER, 0, bytes, flags));
                glGenTextures(1, &slot.textures[part]);
                glBindTexture(GL_TEXTURE_BUFFER, slot.textures[part]);
                glTexBuffer(GL_TEXTURE_BUFFER, deep ? GL_RGBA16 : GL_RGBA8, slot.buffers[part]);
                if (slot.memory[part] == nullptr)
                {
                    hui::sys::log("[TV] no mapped buffers, using textures");
                    drop_buffers();
                    use_buffer_ = false;
                    return false;
                }
            }
        glBindBuffer(GL_TEXTURE_BUFFER, 0);
        buffer_width_ = widths[0];
        buffer_height_ = heights[0];
        buffer_chroma_width_ = widths[1];
        buffer_chroma_height_ = heights[1];
        buffer_deep_ = deep;
    }
    // Several buffers in turn: the GPU may still be reading the last ones.
    slot_ = (slot_ + 1) % kSlots;
    const Slot &slot = slots_[slot_];
    for (int part = 0; part < kParts; ++part)
    {
        const int plane = planes[part];
        const int last = std::min(heights[plane], firsts[part] + counts[part]);
        const std::size_t bytes = static_cast<std::size_t>(widths[plane]) * sample;
        std::uint8_t *to = slot.memory[part];
        for (int y = firsts[part]; y < last; ++y, to += rows[part])
            std::memcpy(to, frame->data[plane] + static_cast<std::ptrdiff_t>(y) * frame->linesize[plane], bytes);
        glActiveTexture(GL_TEXTURE0 + static_cast<GLenum>(part));
        glBindTexture(GL_TEXTURE_BUFFER, slot.textures[part]);
    }
    glUseProgram(buffer_program_);
    glUniform4i(glGetUniformLocation(buffer_program_, "u_luma"), widths[0], heights[0],
                static_cast<GLint>(rows[0] / sample / 4), upper);
    glUniform4i(glGetUniformLocation(buffer_program_, "u_chroma"), widths[1], heights[1],
                static_cast<GLint>(rows[2] / sample / 4), 0);
    return true;
}

void VideoView::drop_buffers()
{
    for (Slot &slot : slots_)
    {
        glDeleteTextures(kParts, slot.textures);
        glDeleteBuffers(kParts, slot.buffers);
        slot = {};
    }
    buffer_width_ = 0;
}

void VideoView::show(const AVFrame *frame)
{
    const AVPixFmtDescriptor *format = av_pix_fmt_desc_get(static_cast<AVPixelFormat>(frame->format));
    if (format == nullptr || frame->width <= 0 || frame->height <= 0)
        return;
    const bool deep = format->comp[0].depth > 8;
    if (canvas_.width() != frame->width || canvas_.height() != frame->height)
    {
        if (!canvas_.create(frame->width, frame->height, 1))
            return;
    }
    const int chroma_width = AV_CEIL_RSHIFT(frame->width, format->log2_chroma_w);
    const int chroma_height = AV_CEIL_RSHIFT(frame->height, format->log2_chroma_h);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_BLEND);
    const int widths[3] = {frame->width, chroma_width, chroma_width};
    const int heights[3] = {frame->height, chroma_height, chroma_height};
    GLuint program = buffer_program_;
    if (!use_buffer_ || !write_buffer(frame, widths, heights, deep))
    {
        program = program_;
        for (int plane = 0; plane < 3; ++plane)
            upload(plane, frame, widths[plane], heights[plane], deep);
    }

    const bool full = frame->color_range == AVCOL_RANGE_JPEG || frame->format == AV_PIX_FMT_YUVJ420P ||
                      frame->format == AV_PIX_FMT_YUVJ422P || frame->format == AV_PIX_FMT_YUVJ444P;
    // Red and blue weights of luma: BT.2020, BT.601 or BT.709.
    float kr = 0.2126f;
    float kb = 0.0722f;
    const bool unknown = frame->colorspace == AVCOL_SPC_UNSPECIFIED;
    if (frame->colorspace == AVCOL_SPC_BT2020_NCL || frame->colorspace == AVCOL_SPC_BT2020_CL)
    {
        kr = 0.2627f;
        kb = 0.0593f;
    }
    else if (frame->colorspace == AVCOL_SPC_BT470BG || frame->colorspace == AVCOL_SPC_SMPTE170M ||
             (unknown && frame->height < 720))
    {
        kr = 0.299f;
        kb = 0.114f;
    }
    const float kg = 1.0f - kr - kb;

    drew_buffer_ = program == buffer_program_;
    canvas_.bind();
    glUseProgram(program);
    glUniform1i(glGetUniformLocation(program, "u_y"), 0);
    const int chroma_unit = program == program_ ? 1 : 2;
    glUniform1i(glGetUniformLocation(program, "u_y2"), 1); // only the buffer program has it
    glUniform1i(glGetUniformLocation(program, "u_u"), chroma_unit);
    glUniform1i(glGetUniformLocation(program, "u_v"), chroma_unit + 1);
    const float scale = deep ? 65535.0f / static_cast<float>((1 << format->comp[0].depth) - 1) : 1.0f;
    glUniform4f(glGetUniformLocation(program, "u_range"), scale, full ? 0.0f : 16.0f / 255.0f,
                full ? 1.0f : 255.0f / 219.0f, full ? 1.0f : 255.0f / 224.0f);
    glUniform4f(glGetUniformLocation(program, "u_matrix"), 2.0f * (1.0f - kr), 2.0f * kb * (1.0f - kb) / kg,
                2.0f * kr * (1.0f - kr) / kg, 2.0f * (1.0f - kb));
    const bool interlaced = (frame->flags & AV_FRAME_FLAG_INTERLACED) != 0;
    glUniform1f(glGetUniformLocation(program, "u_line"), interlaced ? 1.0f / static_cast<float>(frame->height) : 0.0f);
    glBindVertexArray(vao_);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindVertexArray(0);
    canvas_.resolve();
    canvas_.unbind(0);
    glActiveTexture(GL_TEXTURE0);

    const AVRational shape = frame->sample_aspect_ratio;
    const float pixel = shape.num > 0 && shape.den > 0 ? static_cast<float>(av_q2d(shape)) : 1.0f;
    aspect_ = pixel * static_cast<float>(frame->width) / static_cast<float>(frame->height);
    if (aspect_ < 0.3f || aspect_ > 4.0f)
        aspect_ = static_cast<float>(frame->width) / static_cast<float>(frame->height);
    ready_ = true;
}

} // namespace tv
