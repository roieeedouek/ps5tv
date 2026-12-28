// PS5Tv - The search keyboard: a grid that the D-pad crosses quickly.
// SPDX-License-Identifier: GPL-3.0-or-later

#include "tv/keys.hpp"

#include "gfx/font.hpp"

#include <cmath>
#include <string_view>

namespace tv::keys
{

std::vector<Key> layout(int script, bool mirrored)
{
    std::vector<Key> out;
    const Script &chosen = kScripts[script];
    int row = 0;
    const auto add_row = [&](std::string_view letters, bool rtl)
    {
        int column = 0;
        for (std::size_t at = 0; at < letters.size();)
        {
            const std::size_t start = at;
            hui::gfx::next_codepoint(letters, &at);
            if (column == kColumns)
            {
                column = 0;
                ++row;
            }
            const int x = rtl != mirrored ? kColumns - 1 - column : column;
            out.push_back({Act::letter, std::string(letters.substr(start, at - start)), row, static_cast<float>(x), 1.0f});
            ++column;
        }
        ++row;
    };
    add_row(chosen.letters, chosen.rtl);
    add_row("1234567890", false);
    const Act acts[] = {Act::space, Act::erase, Act::clear, Act::script};
    for (int i = 0; i < 4; ++i)
        out.push_back({acts[i], acts[i] == Act::script ? kScripts[(script + 1) % kScriptCount].sample : "", row,
                       static_cast<float>(i) * 2.5f, 2.5f});
    return out;
}

int step(const std::vector<Key> &keys, int from, int dx, int dy)
{
    const Key &here = keys[static_cast<std::size_t>(from)];
    const float center = here.x + here.width * 0.5f;
    int best = -1;
    float nearest = 1e9f;
    for (std::size_t i = 0; i < keys.size(); ++i)
    {
        const Key &key = keys[i];
        const float distance = key.x + key.width * 0.5f - center;
        if (key.row != here.row + dy || (dx != 0 && distance * static_cast<float>(dx) <= 0.0f) ||
            std::fabs(distance) >= nearest)
            continue;
        nearest = std::fabs(distance);
        best = static_cast<int>(i);
    }
    return best;
}

int script_for(const std::string &language)
{
    for (int i = 0; i < kScriptCount; ++i)
    {
        if (language == kScripts[i].language)
            return i;
    }
    return 0;
}

} // namespace tv::keys
