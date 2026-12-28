// PS5Tv - The app's texts in the viewer's language (assets/languages).
// SPDX-License-Identifier: GPL-3.0-or-later

#include "tv/texts.hpp"

#include "core/save_file.hpp"
#include "gfx/bidi.hpp"

#include <unordered_map>
#include <unordered_set>

namespace tv
{

namespace
{

std::unordered_map<std::string, std::string> g_texts;
const Language *g_language = &kLanguages[0];

bool read_texts(const std::string &path)
{
    std::string data;
    if (!hui::save::read_file(path, &data, 1u << 20))
        return false;
    for (std::size_t at = 0; at < data.size();)
    {
        const std::size_t end = std::min(data.find('\n', at), data.size());
        const std::string_view line = std::string_view(data).substr(at, end - at);
        at = end + 1;
        const std::size_t equals = line.find(" = ");
        if (!line.empty() && line[0] != '#' && equals != std::string_view::npos)
            g_texts[std::string(line.substr(0, equals))] = line.substr(equals + 3);
    }
    return true;
}

} // namespace

const Language &language(std::string_view code)
{
    for (const Language &item : kLanguages)
    {
        if (code == item.code)
            return item;
    }
    return kLanguages[0];
}

bool load_texts(const std::string &folder, std::string_view code)
{
    g_texts.clear();
    g_language = &language(code);
    bool good = read_texts(folder + "/en.txt");
    if (g_language != &kLanguages[0])
    {
        good = read_texts(folder + "/" + g_language->code + ".txt") && good;
        good = read_texts(folder + "/" + g_language->code + ".names.txt") && good;
    }
    return good;
}

const Language &texts_language()
{
    return *g_language;
}

const std::string *find_text(std::string_view key)
{
    const auto found = g_texts.find(std::string(key));
    return found != g_texts.end() ? &found->second : nullptr;
}

const std::string &tr(std::string_view key)
{
    if (const std::string *text = find_text(key); text != nullptr)
        return *text;
    static std::unordered_set<std::string> missing; // elements never move
    return *missing.emplace(key).first;
}

std::string tr(std::string_view key, std::initializer_list<std::string> values)
{
    const std::string &pattern = tr(key);
    std::string out;
    for (std::size_t at = 0; at < pattern.size(); ++at)
    {
        const std::size_t number = pattern[at] == '{' && at + 2 < pattern.size() && pattern[at + 2] == '}'
                                       ? static_cast<std::size_t>(pattern[at + 1] - '1')
                                       : values.size();
        if (number >= values.size())
        {
            out += pattern[at];
            continue;
        }
        const std::string &value = values.begin()[number];
        out += g_language->rtl || hui::gfx::bidi::needed(value) ? hui::gfx::bidi::isolate(value) : value;
        at += 2;
    }
    return out;
}

} // namespace tv
