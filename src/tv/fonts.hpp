// PS5Tv - Loads the baked fonts. Used by the console app and the PC preview.
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "core/save_file.hpp"
#include "gfx/renderer.hpp"
#include "platform/ps5/system.hpp"
#include "ui/fonts.hpp"

#include <string>

namespace tv
{

struct FontSet
{
    hui::gfx::Font regular, semibold, display, rtl_regular, rtl_semibold, asian;
    hui::ui::Fonts fonts;

    bool load(hui::gfx::Renderer &renderer, const std::string &folder)
    {
        hui::ui::FontRef fallback, right_to_left, right_to_left_bold;
        if (!load_one(renderer, folder + "inter-regular.huifont", &regular, &fonts.regular) ||
            !load_one(renderer, folder + "inter-semibold.huifont", &semibold, &fonts.semibold) ||
            !load_one(renderer, folder + "montserrat-medium.huifont", &display, &fonts.display) ||
            !load_one(renderer, folder + "hebrew-arabic-regular.huifont", &rtl_regular, &right_to_left) ||
            !load_one(renderer, folder + "hebrew-arabic-semibold.huifont", &rtl_semibold, &right_to_left_bold) ||
            !load_one(renderer, folder + "asian.huifont", &asian, &fallback))
            return false;
        // The controller glyphs ask for these two as well; this app has one style.
        fonts.mono = fonts.pixel = fonts.hand = fonts.regular;
        regular.add_fallback(&rtl_regular, right_to_left.texture);
        semibold.add_fallback(&rtl_semibold, right_to_left_bold.texture);
        display.add_fallback(&rtl_semibold, right_to_left_bold.texture);
        for (hui::gfx::Font *font : {&regular, &semibold, &display})
            font->add_fallback(&asian, fallback.texture);
        return true;
    }

  private:
    static bool load_one(hui::gfx::Renderer &renderer, const std::string &path, hui::gfx::Font *font,
                         hui::ui::FontRef *ref)
    {
        std::string data;
        if (!hui::save::read_file(path, &data, 32u << 20) || !font->load(data))
        {
            hui::sys::log("[TV] font %s failed: %s", path.c_str(), font->error().c_str());
            return false;
        }
        ref->font = font;
        ref->texture = renderer.batch().create_font_texture(*font);
        return true;
    }
};

} // namespace tv
