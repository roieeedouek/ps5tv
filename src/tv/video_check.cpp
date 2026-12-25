// PS5Tv - Draws made-up pictures and compares the pixels that come out.
// SPDX-License-Identifier: GPL-3.0-or-later

#include "tv/video_check.hpp"

#include "platform/ps5/system.hpp"
#include "tv/video_view.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>

extern "C"
{
#include <libavutil/frame.h>
#include <libavutil/pixdesc.h>
}

namespace tv
{

int check_video()
{
    struct Case
    {
        int width;
        int height;
        AVPixelFormat format;
    };
    const Case cases[] = {
        {720, 576, AV_PIX_FMT_YUV420P},      {854, 480, AV_PIX_FMT_YUV420P},     {1280, 720, AV_PIX_FMT_YUV420P},
        {1920, 1080, AV_PIX_FMT_YUV420P},    {2560, 1440, AV_PIX_FMT_YUV420P},   {3840, 2160, AV_PIX_FMT_YUV420P},
        {1920, 1080, AV_PIX_FMT_YUV420P10LE}, {3840, 2160, AV_PIX_FMT_YUV420P10LE}, {1920, 1080, AV_PIX_FMT_YUV422P},
    };
    int wrong = 0;
    VideoView view;
    if (!view.init())
        return 1;
    GLuint framebuffer = 0;
    glGenFramebuffers(1, &framebuffer);
    for (const Case &one : cases)
    {
        const AVPixFmtDescriptor *format = av_pix_fmt_desc_get(one.format);
        const int shift = format->comp[0].depth - 8;
        AVFrame *frame = av_frame_alloc();
        frame->width = one.width;
        frame->height = one.height;
        frame->format = one.format;
        frame->colorspace = AVCOL_SPC_BT709;
        frame->color_range = AVCOL_RANGE_MPEG;
        if (av_frame_get_buffer(frame, 0) < 0)
        {
            av_frame_free(&frame);
            ++wrong;
            continue;
        }
        // Slow ramps in different directions, so that a shifted, swapped or
        // missing part shows.
        const auto value = [](int plane, float x, float y)
        {
            return plane == 0 ? 60.0f + 80.0f * x + 60.0f * y : plane == 1 ? 100.0f + 50.0f * y : 150.0f - 50.0f * x;
        };
        for (int plane = 0; plane < 3; ++plane)
        {
            const int width = plane == 0 ? one.width : AV_CEIL_RSHIFT(one.width, format->log2_chroma_w);
            const int height = plane == 0 ? one.height : AV_CEIL_RSHIFT(one.height, format->log2_chroma_h);
            for (int y = 0; y < height; ++y)
            {
                std::uint8_t *row = frame->data[plane] + static_cast<std::ptrdiff_t>(y) * frame->linesize[plane];
                for (int x = 0; x < width; ++x)
                {
                    const float v = value(plane, (static_cast<float>(x) + 0.5f) / static_cast<float>(width),
                                          (static_cast<float>(y) + 0.5f) / static_cast<float>(height));
                    const int code = static_cast<int>(std::lround(v * static_cast<float>(1 << shift)));
                    if (shift > 0)
                        reinterpret_cast<std::uint16_t *>(row)[x] = static_cast<std::uint16_t>(code);
                    else
                        row[x] = static_cast<std::uint8_t>(code);
                }
            }
        }
        for (int turn = 0; turn < 5; ++turn) // every buffer of the ring
            view.show(frame);
        glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, view.texture(), 0);
        int worst = 0;
        for (int i = 0; i < 25; ++i)
        {
            const int x = (one.width - 1) * (i % 5) / 4;
            const int y = (one.height - 1) * (i / 5) / 4;
            const float fx = (static_cast<float>(x) + 0.5f) / static_cast<float>(one.width);
            const float fy = (static_cast<float>(y) + 0.5f) / static_cast<float>(one.height);
            const float luma = (value(0, fx, fy) - 16.0f) * 255.0f / 219.0f;
            const float u = (value(1, fx, fy) - 128.0f) * 255.0f / 224.0f;
            const float v = (value(2, fx, fy) - 128.0f) * 255.0f / 224.0f;
            const float expected[3] = {luma + 1.5748f * v, luma - 0.1873f * u - 0.4681f * v, luma + 1.8556f * u};
            std::uint8_t pixel[4] = {};
            glReadPixels(x, y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
            for (int c = 0; c < 3; ++c)
                worst = std::max(worst, std::abs(static_cast<int>(pixel[c]) -
                                                 static_cast<int>(std::lround(std::clamp(expected[c], 0.0f, 255.0f)))));
        }
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        const bool good = worst <= 4;
        wrong += good ? 0 : 1;
        hui::sys::log("[CHECK] %dx%d %s through %s: off by at most %d of 255, %s", one.width, one.height, format->name,
                      view.uses_buffer() ? "buffers" : "textures", worst, good ? "ok" : "WRONG");
        av_frame_free(&frame);
    }
    glDeleteFramebuffers(1, &framebuffer);
    hui::sys::log("[CHECK] video: %d wrong", wrong);
    return wrong;
}

} // namespace tv
