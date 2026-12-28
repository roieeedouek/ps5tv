// PS5Tv - The app's texts in the viewer's language (assets/languages).
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Used by the thread that draws only.

#pragma once

#include <initializer_list>
#include <string>
#include <string_view>

namespace tv
{

struct Language
{
    const char *code;
    const char *name; // in the language itself
    bool rtl;
};
inline constexpr Language kLanguages[] = {
    {"en", "English", false},
    {"he", "\xD7\xA2\xD7\x91\xD7\xA8\xD7\x99\xD7\xAA", true},
    {"ar", "\xD8\xA7\xD9\x84\xD8\xB9\xD8\xB1\xD8\xA8\xD9\x8A\xD8\xA9", true},
    {"ru", "\xD0\xA0\xD1\x83\xD1\x81\xD1\x81\xD0\xBA\xD0\xB8\xD0\xB9", false},
    {"es", "Espa\xC3\xB1ol", false},
    {"fr", "Fran\xC3\xA7\x61is", false},
    {"de", "Deutsch", false},
    {"pt", "Portugu\xC3\xAAs", false},
};
// The entry for a code; English when there is none.
const Language &language(std::string_view code);

// Reads <folder>/<code>.txt and its names; texts it lacks stay English.
bool load_texts(const std::string &folder, std::string_view code);
// The language loaded.
const Language &texts_language();

// The text for a key, or the key itself when there is none. The result stays
// valid until the next load_texts.
const std::string &tr(std::string_view key);
// The same with {1}, {2} filled in. A name keeps its own reading direction
// inside a sentence of the other one.
std::string tr(std::string_view key, std::initializer_list<std::string> values);
// The text for a key, or null.
const std::string *find_text(std::string_view key);

} // namespace tv
