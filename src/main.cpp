// PS5Tv - Entry point on the console.
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Opens the display, controller and sound, then every frame: read input,
// update, take the newest video picture, draw, present.

#include "audio/cues.hpp"
#include "audio/mixer.hpp"
#include "core/input.hpp"
#include "core/save_file.hpp"
#include "gfx/canvas.hpp"
#include "gfx/gl_program.hpp"
#include "gfx/renderer.hpp"
#include "platform/ps5/audio_out.hpp"
#include "platform/ps5/display_egl.hpp"
#include "platform/ps5/pad.hpp"
#include "platform/ps5/system.hpp"
#include "tv/app.hpp"
#include "tv/fonts.hpp"
#include "tv/video_check.hpp"
#include "tv/http.hpp"

#include <GL/glcorearb.h>

#include <cstdio>
#include <cstring>
#include <span>
#include <string>
#include <vector>

extern "C" void hui_heap_stats(std::size_t *live, std::size_t *peak, std::size_t *blocks, std::size_t *failures);

namespace
{

// The title's own storage; over FTP it is
// /mnt/sandbox/<title>_000/download0/ps5tv while the app runs.
constexpr const char *kData = "/download0/ps5tv";

// The frame as drawn, as a 24-bit BMP (developer pictures).
bool save_picture(const std::string &path, int width, int height)
{
    std::vector<unsigned char> pixels(static_cast<std::size_t>(width) * height * 4);
    glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    const std::uint32_t row = (static_cast<std::uint32_t>(width) * 3 + 3) & ~3u;
    const std::uint32_t size = 54 + row * static_cast<std::uint32_t>(height);
    std::string out(size, '\0');
    const auto put = [&](std::size_t at, std::uint32_t value)
    {
        for (std::size_t i = 0; i < 4; ++i)
            out[at + i] = static_cast<char>(value >> (8 * i));
    };
    out[0] = 'B';
    out[1] = 'M';
    put(2, size);
    put(10, 54);
    put(14, 40);
    put(18, static_cast<std::uint32_t>(width));
    put(22, static_cast<std::uint32_t>(height));
    out[26] = 1;
    out[28] = 24;
    for (int y = 0; y < height; ++y)
    {
        const unsigned char *in = pixels.data() + static_cast<std::size_t>(y) * width * 4;
        char *line = out.data() + 54 + static_cast<std::size_t>(y) * row;
        for (int x = 0; x < width; ++x)
        {
            for (int c = 0; c < 3; ++c)
                line[x * 3 + c] = static_cast<char>(in[x * 4 + 2 - c]);
        }
    }
    return hui::save::write_atomic(path, out).empty();
}

// Buttons a developer request may press.
hui::PadSample press(const std::string &name)
{
    using namespace hui::pad_bits;
    const std::pair<const char *, std::uint32_t> buttons[] = {
        {"up", kUp},         {"down", kDown},   {"left", kLeft},         {"right", kRight},   {"cross", kCross},
        {"circle", kCircle}, {"square", kSquare}, {"triangle", kTriangle}, {"l1", kL1},         {"r1", kR1},
        {"l2", kL2},         {"r2", kR2},       {"options", kOptions},   {"touchpad", kTouchpad}, {"l3", kL3}, {"r3", kR3}};
    hui::PadSample sample;
    sample.connected = true;
    for (const auto &[label, bit] : buttons)
    {
        if (name == label)
            sample.buttons = bit;
    }
    return sample;
}

} // namespace

int main()
{
    using namespace hui;
    sys::log("[TV] entry");
    save::ensure_directory(kData);

    ps5::Display display;
    if (!display.open(3840, 2160))
    {
        sys::log("[TV] no 4K display mode; trying 1080p");
        if (!display.open(1920, 1080))
        {
            sys::log("[TV] fatal: display open failed");
            sys::park();
        }
    }
    gfx::Renderer renderer;
    tv::FontSet fonts;
    tv::VideoView video;
    if (!renderer.init() || !fonts.load(renderer, "/app0/assets/fonts/") || !video.init())
    {
        sys::log("[TV] fatal: renderer or fonts failed");
        sys::park();
    }

    ps5::Pad pad;
    pad.open();
    pad.set_light_bar(0xff, 0x2d, 0x7a);
    InputTracker tracker;
    static audio::Mixer mixer;
    static audio::StreamRing ring(48000);
    mixer.attach_stream(0, &ring);
    ps5::AudioOut audio_out;
    audio_out.start(mixer);
    audio::SoundBank sounds;
    sounds.load("/app0/assets/audio/sfx");
    mixer.set_bus_gain(audio::Bus::ui, 0.5f);

    tv::http::init();
    tv::Player player(ring);
    tv::Background background;
    tv::App app(fonts.fonts, player, video, background, {"/app0/assets/catalog.json", kData, "/app0/assets/languages"});
    tv::Frame frame;

    // Developer requests: a PC writes "<verb> <argument> <token>" over FTP to
    // /data/homebrew/<title>/dev/request.txt, honoured once per token.
    // Verbs: tune <id or name, + for spaces>, press <button>, shot <name>, upload <buffer|texture>, check video.
    std::string handled;
    std::uint64_t frames = 0;
    std::string shot;
    PadSample injected;
    int injected_frames = 0;
    gfx::Canvas capture;
    const auto poll_request = [&]
    {
        std::string request;
        char verb[16] = {};
        char argument[160] = {};
        char token[64] = {};
        if (!save::read_file("/app0/dev/request.txt", &request, 256) ||
            std::sscanf(request.c_str(), "%15s %159s %63s", verb, argument, token) != 3 || handled == token)
            return;
        handled = token;
        if (frames < 60)
            return; // left over from an earlier run
        const std::string what = verb;
        std::string value = argument;
        for (char &c : value)
            c = c == '+' ? ' ' : c;
        if (what == "tune")
            app.dev_tune(value);
        else if (what == "press")
        {
            injected = press(value);
            injected_frames = 4;
        }
        else if (what == "check")
            tv::check_video();
        else if (what == "upload")
            video.use_buffer(value != "texture");
        else if (what == "shot")
            shot = value;
        sys::log("[TV] request %s %s %s", verb, argument, token);
    };

    PadSample samples[64];
    std::int64_t last = sys::monotonic_us();
    std::int64_t worst = 0;
    std::int64_t slow_frames = 0;
    std::int64_t spent[3] = {}; // update, draw, swap
    float volume = -1.0f;
    for (;;)
    {
        const std::int64_t now = sys::monotonic_us();
        const std::int64_t took = now - last;
        last = now;
        if (frames > 10)
        {
            worst = std::max(worst, took);
            slow_frames += took > 25000 ? 1 : 0;
        }
        const float dt = std::min(0.05f, static_cast<float>(took) / 1e6f);
        std::size_t count = pad.read(samples);
        if (injected_frames > 0)
        {
            samples[0] = injected;
            samples[0].timestamp_us = static_cast<std::uint64_t>(now);
            if (--injected_frames < 2)
                samples[0].buttons = 0;
            count = 1;
        }
        const InputFrame input = tracker.update(std::span<const PadSample>(samples, count), static_cast<std::uint64_t>(now));
        const std::int64_t t0 = sys::monotonic_us();
        app.update(input, dt, now);
        const std::int64_t t1 = sys::monotonic_us();
        for (const audio::Cue cue : app.take_cues())
        {
            audio::CueEvent event;
            event.cue = cue;
            sounds.play(mixer, audio::SoundSet::glass, event);
        }
        if (app.volume() != volume)
        {
            volume = app.volume();
            mixer.set_stream_gain(0, volume * volume, 0.05f);
        }
        pad.tick(dt);

        app.draw(frame);
        renderer.begin();
        renderer.backdrop(frame.backdrop);
        renderer.draw(frame.scene);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glDisable(GL_SCISSOR_TEST);
        glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        renderer.present(0, display.width(), display.height());
        if (!shot.empty())
        {
            // Drawn once more into a small target: reading the display back is slow.
            constexpr int kWidth = 1280;
            constexpr int kHeight = 720;
            if (capture.texture() == 0)
                capture.create(kWidth, kHeight, 1);
            capture.bind();
            glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
            glClear(GL_COLOR_BUFFER_BIT);
            renderer.present(capture.framebuffer(), kWidth, kHeight);
            glBindFramebuffer(GL_FRAMEBUFFER, capture.framebuffer());
            const bool saved = save_picture(std::string(kData) + "/" + shot + ".bmp", kWidth, kHeight);
            glBindFramebuffer(GL_FRAMEBUFFER, 0);
            sys::log("[TV] picture %s %s", shot.c_str(), saved ? "saved" : "failed");
            shot.clear();
        }
        const std::int64_t t2 = sys::monotonic_us();
        spent[0] += t1 - t0;
        spent[1] += t2 - t1;
        const bool swapped = display.swap();
        spent[2] += sys::monotonic_us() - t2;
        if (!swapped)
        {
            sys::log("[TV] fatal: swap failed");
            sys::park();
        }
        ++frames;
        if (frames == 1)
            sys::log("[TV] ready, splash hidden=%d", sys::hide_splash_screen() ? 1 : 0);
        if (frames % 30 == 0)
            poll_request();
        if (frames % 600 == 0)
        {
            std::size_t live = 0;
            std::size_t peak = 0;
            hui_heap_stats(&live, &peak, nullptr, nullptr);
            sys::log("[TV] %s | worst frame %.1f ms, slow %lld/600, update/draw/swap %.1f/%.1f/%.1f ms, heap %zu MB (peak %zu), dry %llu",
                     app.dev_status().c_str(), static_cast<double>(worst) / 1000.0, static_cast<long long>(slow_frames),
                     static_cast<double>(spent[0]) / 6e5, static_cast<double>(spent[1]) / 6e5, static_cast<double>(spent[2]) / 6e5,
                     live >> 20, peak >> 20, static_cast<unsigned long long>(mixer.stream_underruns()));
            worst = slow_frames = 0;
            spent[0] = spent[1] = spent[2] = 0;
        }
    }
}
