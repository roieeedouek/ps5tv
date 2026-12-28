// PS5Tv - Color themes.
// SPDX-License-Identifier: GPL-3.0-or-later

#include "tv/theme.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>

namespace tv
{

using hui::gfx::Color;

int theme_index(std::string_view code)
{
    for (std::size_t i = 0; i < std::size(kThemes); ++i)
    {
        if (code == kThemes[i].code)
            return static_cast<int>(i);
    }
    return 0;
}

float contrast(Color a, Color b)
{
    const auto light = [](Color c)
    {
        const auto linear = [](float v) { return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f); };
        return 0.2126f * linear(c.r) + 0.7152f * linear(c.g) + 0.0722f * linear(c.b) + 0.05f;
    };
    return std::max(light(a), light(b)) / std::min(light(a), light(b));
}

Palette palette(const Theme &theme, bool pure_black, bool colorful)
{
    const Color white = Color::rgb(0xffffff);
    const Color black = Color::rgb(0x000000);
    const Color base = Color::rgb(theme.base);
    Palette p;
    p.accent = Color::rgb(theme.accent);
    if (&theme == &kThemes[0])
    {
        p.ink = Color::rgb(0xf4f3f8);
        p.soft = Color::rgb(0xb3b0c2);
        p.faint = Color::rgb(0x7d7990);
        p.plate_ink = Color::rgb(0x17131f);
        p.plate_soft = Color::rgb(0x5d5670);
        p.toast = Color::rgb(0x2a2438);
        p.backdrop[0] = Color::rgb(0x1a1426);
        p.backdrop[1] = Color::rgb(0x0b0911);
        p.backdrop[2] = Color::rgb(0x3a1836);
        p.shade = Color::rgb(0x07060b);
    }
    else
    {
        const Color light = mix(white, Color::rgb(theme.plate), 0.5f);
        p.ink = light;
        p.soft = mix(light, base, 0.3f);
        p.faint = mix(light, base, 0.52f);
        p.plate_ink = base;
        p.plate_soft = mix(Color::rgb(theme.plate), base, 0.68f);
        p.toast = mix(base, light, 0.12f);
        p.backdrop[0] = mix(base, light, 0.035f);
        p.backdrop[1] = mix(base, black, 0.45f);
        p.backdrop[2] = mix(base, p.accent, 0.17f);
        p.shade = mix(base, black, 0.6f);
    }
    p.plate = colorful ? p.accent : Color::rgb(theme.plate);
    p.panel = base;
    if (colorful)
        p.plate_soft = mix(p.plate_ink, p.accent, 0.18f);
    p.plate_mark = contrast(p.accent, p.plate) < 2.4f ? p.plate_ink : p.accent;
    if (pure_black)
    {
        p.panel = Color::rgb(0x080808);
        p.toast = Color::rgb(0x1c1c1c);
        p.shade = black;
        for (Color &color : p.backdrop)
            color = black;
    }
    return p;
}

} // namespace tv
