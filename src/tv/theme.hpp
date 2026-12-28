// PS5Tv - Color themes.
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "gfx/draw_list.hpp"

#include <string_view>

namespace tv
{

struct Theme
{
    const char *code; // its name is the text "theme_<code>"
    std::uint32_t base;
    std::uint32_t accent;
    std::uint32_t plate; // the focused row
};
// The first one is the default: the colors of the app's icon.
inline constexpr Theme kThemes[] = {
    {"magenta", 0x15121d, 0xff4f93, 0xf6f3fa}, {"sunset", 0x15101c, 0xff7350, 0xffe9e1},
    {"ember", 0x0f1014, 0xff7a33, 0xfff1e4},   {"violet", 0x120f1e, 0xa58bff, 0xefeaff},
    {"ocean", 0x0a131d, 0x3db8f5, 0xe3f4fd},   {"forest", 0x0c1612, 0x45cf92, 0xe3f8ee},
    {"gold", 0x15120c, 0xf2c14e, 0xfff6dc},    {"mono", 0x111111, 0xffffff, 0xf2f2f2},
};
int theme_index(std::string_view code); // 0 when unknown

// Every color the interface draws with.
struct Palette
{
    using Color = hui::gfx::Color;
    Color ink, soft, faint;       // text: main, second, least
    Color accent;                 // marks on the background
    Color plate, plate_ink, plate_soft, plate_mark; // the focused row and what is on it
    Color panel, toast;
    Color backdrop[3];
    Color shade; // behind text over the picture
};
Palette palette(const Theme &theme, bool pure_black, bool colorful);

// WCAG contrast of two opaque colors, 1 to 21.
float contrast(hui::gfx::Color a, hui::gfx::Color b);

} // namespace tv
