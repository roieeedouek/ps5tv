// PS5Tv - Right-to-left text: the order glyphs are drawn in, and joined Arabic letters.
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace hui::gfx::bidi
{

// True when text needs visual(): it has right-to-left letters or direction marks.
bool needed(std::string_view text);
// True when the first strong letter (outside isolates) is right-to-left.
bool rtl(std::string_view text);

// The code points of one line from left to right, as drawn: the Unicode
// bidirectional algorithm (UAX #9) with isolates but without the older
// embedding and override controls, brackets mirrored. Direction marks and
// vowel signs are left out. Arabic letters come in their joined forms (with
// join = false they stay as written).
std::vector<std::uint32_t> visual(std::string_view text, bool join = true);

// First-strong isolate around text, so its direction does not disturb the
// sentence it is put into.
std::string isolate(std::string_view text);

} // namespace hui::gfx::bidi
