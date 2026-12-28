// PS5Tv - The app on a PC, without a window: scripted buttons, PNG pictures.
// SPDX-License-Identifier: GPL-3.0-or-later
//
// usage: preview <assets dir> <data dir> <output dir> <script>
//
// The script is words separated by spaces: a button name presses it, a number
// waits that many seconds, "shot:<name>" saves <name>.png, "tune:<text>"
// tunes ("+" for spaces), "status" prints the player's state, and
// "check" compares drawn test pictures, "until:<seconds>" waits until a channel plays or fails, at most that long.
// Streams are real, and sound is consumed in real time so sync is too.

#include "audio/mixer.hpp"
#include "core/save_file.hpp"
#include "gfx/gl_program.hpp"
#include "gfx/renderer.hpp"
#include "platform/ps5/system.hpp"
#include "tv/app.hpp"
#include "tv/fonts.hpp"
#include "tv/video_check.hpp"

#include <EGL/egl.h>
#include <EGL/eglext.h>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBI_WRITE_NO_STDIO
#include "../third_party/stb/stb_image_write.h"

#include <atomic>
#include <cstdio>
#include <map>
#include <sstream>
#include <string>
#include <vector>

namespace
{

bool open_context()
{
    auto get_display = reinterpret_cast<PFNEGLGETPLATFORMDISPLAYEXTPROC>(eglGetProcAddress("eglGetPlatformDisplayEXT"));
    EGLDisplay display = get_display(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
    EGLint major = 0;
    EGLint minor = 0;
    if (display == EGL_NO_DISPLAY || !eglInitialize(display, &major, &minor) || !eglBindAPI(EGL_OPENGL_API))
        return false;
    const EGLint attributes[] = {EGL_CONTEXT_MAJOR_VERSION, 4, EGL_CONTEXT_MINOR_VERSION, 5,
                                 EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE};
    EGLContext context = eglCreateContext(display, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, attributes);
    return context != EGL_NO_CONTEXT && eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, context);
}

void append(void *context, void *data, int size)
{
    static_cast<std::string *>(context)->append(static_cast<const char *>(data), static_cast<std::size_t>(size));
}

} // namespace

int main(int argc, char **argv)
{
    using namespace hui;
    if (argc < 5 || !open_context())
    {
        std::fprintf(stderr, "usage: preview <assets> <data> <output> <script> (needs EGL with OpenGL 4.5)\n");
        return 2;
    }
    const std::string assets = argv[1];
    const std::string output = argv[3];
    constexpr int kWidth = 1920;
    constexpr int kHeight = 1080;
    gfx::set_glsl_prefix("#version 450 core\n");
    gfx::Renderer renderer;
    tv::FontSet fonts;
    tv::VideoView video;
    if (!renderer.init() || !fonts.load(renderer, assets + "/fonts/") || !video.init())
        return 1;
    gfx::Canvas screen;
    screen.create(kWidth, kHeight, 1);

    static audio::Mixer mixer;
    static audio::StreamRing ring(48000);
    mixer.attach_stream(0, &ring);
    mixer.set_stream_gain(0, 1.0f, 0.0f);
    std::atomic<bool> stop{false};
    tv::Thread speaker;
    speaker.start(
        [&]
        {
            std::vector<std::int16_t> grain(512);
            const std::int64_t start = sys::monotonic_us();
            for (std::int64_t played = 0; !stop; played += 256)
            {
                mixer.render(grain.data(), 256);
                const std::int64_t due = start + played * 1000000 / 48000;
                if (const std::int64_t left = due - sys::monotonic_us(); left > 0)
                    sys::sleep_us(static_cast<std::uint32_t>(left));
            }
        });

    tv::http::init();
    int code = 0;
    {
        tv::Player player(ring);
        tv::Background background;
        tv::App app(fonts.fonts, player, video, background, {assets + "/catalog.json", argv[2], assets + "/languages"});
        tv::Frame frame;
        const std::map<std::string, std::pair<Action, Direction>> buttons = {
            {"up", {Action::up, Direction::up}},          {"down", {Action::down, Direction::down}},
            {"left", {Action::left, Direction::left}},    {"right", {Action::right, Direction::right}},
            {"cross", {Action::confirm, Direction::none}}, {"circle", {Action::back, Direction::none}},
            {"triangle", {Action::north, Direction::none}}, {"square", {Action::west, Direction::none}},
            {"l1", {Action::page_prev, Direction::none}}, {"r1", {Action::page_next, Direction::none}},
            {"l2", {Action::jump_prev, Direction::none}}, {"r2", {Action::jump_next, Direction::none}},
            {"options", {Action::menu, Direction::none}}, {"touchpad", {Action::touch, Direction::none}},
            {"l3", {Action::l3, Direction::none}},        {"r3", {Action::r3, Direction::none}}};
        std::int64_t last = sys::monotonic_us();
        const auto step = [&](const InputFrame &input)
        {
            const std::int64_t now = sys::monotonic_us();
            app.update(input, std::min(0.05f, static_cast<float>(now - last) / 1e6f), now);
            last = now;
            app.take_cues();
            app.draw(frame);
            const std::int64_t left = now + 16667 - sys::monotonic_us();
            if (left > 0)
                sys::sleep_us(static_cast<std::uint32_t>(left));
        };
        InputFrame idle;
        idle.connected = true;
        const auto wait = [&](double seconds)
        {
            const std::int64_t end = sys::monotonic_us() + static_cast<std::int64_t>(seconds * 1e6);
            while (sys::monotonic_us() < end)
                step(idle);
        };
        wait(0.7);
        std::istringstream script(argv[4]);
        std::string word;
        while (script >> word)
        {
            if (word.rfind("shot:", 0) == 0)
            {
                step(idle);
                renderer.begin();
                renderer.backdrop(frame.backdrop);
                renderer.draw(frame.scene);
                screen.bind();
                glDisable(GL_SCISSOR_TEST);
                glClearColor(0, 0, 0, 1);
                glClear(GL_COLOR_BUFFER_BIT);
                renderer.present(screen.framebuffer(), kWidth, kHeight);
                glBindFramebuffer(GL_FRAMEBUFFER, screen.framebuffer());
                std::vector<unsigned char> pixels(static_cast<std::size_t>(kWidth) * kHeight * 4);
                glReadPixels(0, 0, kWidth, kHeight, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
                for (std::size_t i = 3; i < pixels.size(); i += 4)
                    pixels[i] = 255;
                stbi_flip_vertically_on_write(1);
                std::string png;
                stbi_write_png_to_func(append, &png, kWidth, kHeight, 4, pixels.data(), kWidth * 4);
                save::write_atomic(output + "/" + word.substr(5) + ".png", png);
            }
            else if (word.rfind("tune:", 0) == 0)
            {
                std::string what = word.substr(5);
                for (char &c : what)
                    c = c == '+' ? ' ' : c;
                if (!app.dev_tune(what))
                {
                    std::fprintf(stderr, "no channel \"%s\"\n", what.c_str());
                    code = 1;
                }
            }
            else if (word.rfind("until:", 0) == 0)
            {
                const std::int64_t end = sys::monotonic_us() + static_cast<std::int64_t>(std::atof(word.c_str() + 6) * 1e6);
                const std::int64_t start = sys::monotonic_us();
                while (sys::monotonic_us() < end && !app.playing() && app.dev_status().find("state=4") == std::string::npos)
                    step(idle);
                std::printf("%.1fs ", static_cast<double>(sys::monotonic_us() - start) / 1e6);
            }
            else if (word == "check")
            {
                if (tv::check_video() != 0)
                    return 1;
            }
            else if (word == "status")
            {
                std::printf("%s dry=%llu\n", app.dev_status().c_str(),
                            static_cast<unsigned long long>(mixer.stream_underruns()));
                std::fflush(stdout);
            }
            else if (const auto found = buttons.find(word); found != buttons.end())
            {
                InputFrame input = idle;
                input.pressed = input.held = action_bit(found->second.first);
                input.nav = found->second.second;
                step(input);
                wait(0.15);
            }
            else
                wait(std::atof(word.c_str()));
        }
        wait(1.2); // let a pending save go out
    }
    stop = true;
    return code;
}
