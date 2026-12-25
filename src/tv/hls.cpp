// PS5Tv - Reading HLS master playlists: picture sizes and audio languages.
// SPDX-License-Identifier: GPL-3.0-or-later

#include "tv/hls.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <map>

namespace tv::hls
{

namespace
{

constexpr std::string_view kStreamTag = "#EXT-X-STREAM-INF:";
constexpr std::string_view kMediaTag = "#EXT-X-MEDIA:";

// NAME=value,NAME="quoted, value",...
std::map<std::string, std::string> attributes(std::string_view text)
{
    std::map<std::string, std::string> out;
    std::size_t at = 0;
    while (at < text.size())
    {
        const std::size_t equals = text.find('=', at);
        if (equals == std::string_view::npos)
            break;
        std::string name(text.substr(at, equals - at));
        name.erase(0, name.find_first_not_of(" \t,"));
        std::size_t end;
        std::string value;
        if (equals + 1 < text.size() && text[equals + 1] == '"')
        {
            const std::size_t close = text.find('"', equals + 2);
            const std::size_t stop = close == std::string_view::npos ? text.size() : close;
            value = std::string(text.substr(equals + 2, stop - equals - 2));
            end = text.find(',', stop);
        }
        else
        {
            end = text.find(',', equals);
            value = std::string(text.substr(equals + 1, end == std::string_view::npos ? end : end - equals - 1));
        }
        out[name] = value;
        if (end == std::string_view::npos)
            break;
        at = end + 1;
    }
    return out;
}

std::string clean(std::string value)
{
    std::replace(value.begin(), value.end(), '"', '\'');
    return value;
}

// Height, or a stand-in from the bandwidth when the playlist gives no size.
int rank_height(const Variant &variant)
{
    if (variant.height > 0)
        return variant.height;
    if (variant.bandwidth > 12000000)
        return 2160;
    if (variant.bandwidth > 3500000)
        return 1080;
    if (variant.bandwidth > 1500000)
        return 720;
    return 480;
}

} // namespace

bool is_playlist(std::string_view text)
{
    const std::size_t start = text.find("#EXTM3U");
    return start != std::string_view::npos && start < 16;
}

bool is_master(std::string_view text)
{
    return is_playlist(text) && text.find(kStreamTag) != std::string_view::npos;
}

std::string resolve(const std::string &base, const std::string &reference)
{
    const std::size_t scheme_end = base.find("://");
    if (reference.find("://") != std::string::npos || scheme_end == std::string::npos)
        return reference;
    if (reference.rfind("//", 0) == 0)
        return base.substr(0, scheme_end + 1) + reference;
    const std::size_t host_end = std::min(base.find_first_of("/?#", scheme_end + 3), base.size());
    const std::string origin = base.substr(0, host_end);
    std::string path = base.substr(host_end);
    path = path.substr(0, path.find_first_of("?#"));
    if (!reference.empty() && reference[0] == '?')
        return origin + path + reference;
    std::string target = reference;
    if (reference.empty() || reference[0] != '/')
        target = path.substr(0, path.rfind('/') == std::string::npos ? 0 : path.rfind('/')) + "/" + reference;
    // Take out "." and ".." steps, leaving the query alone.
    const std::size_t query_at = std::min(target.find('?'), target.size());
    const std::string query = target.substr(query_at);
    std::vector<std::string> parts;
    std::size_t at = 1;
    while (at <= query_at)
    {
        const std::size_t slash = std::min(target.find('/', at), query_at);
        const std::string part = target.substr(at, slash - at);
        const bool last = slash == query_at;
        if (part == ".." && !parts.empty())
            parts.pop_back();
        if (part != "." && part != "..")
            parts.push_back(part);
        else if (last)
            parts.emplace_back();
        at = slash + 1;
    }
    std::string out = origin;
    for (const std::string &part : parts)
        out += "/" + part;
    return out + query;
}

Master parse_master(std::string_view text, const std::string &base_url)
{
    Master master;
    bool pending = false;
    Variant variant;
    std::size_t at = 0;
    while (at < text.size())
    {
        const std::size_t end = std::min(text.find('\n', at), text.size());
        std::string_view line = text.substr(at, end - at);
        at = end + 1;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
            line.remove_suffix(1);
        if (line.empty())
            continue;
        if (line.substr(0, kStreamTag.size()) == kStreamTag)
        {
            auto found = attributes(line.substr(kStreamTag.size()));
            variant = Variant{};
            variant.bandwidth = std::atol(found["BANDWIDTH"].c_str());
            std::sscanf(found["RESOLUTION"].c_str(), "%dx%d", &variant.width, &variant.height);
            variant.codecs = found["CODECS"];
            variant.audio_group = found["AUDIO"];
            pending = true;
        }
        else if (line.substr(0, kMediaTag.size()) == kMediaTag)
        {
            auto found = attributes(line.substr(kMediaTag.size()));
            if (found["TYPE"] != "AUDIO")
                continue;
            Rendition rendition;
            rendition.group = found["GROUP-ID"];
            rendition.name = found["NAME"];
            rendition.language = found["LANGUAGE"];
            rendition.is_default = found["DEFAULT"] == "YES";
            if (!found["URI"].empty())
                rendition.url = resolve(base_url, found["URI"]);
            master.audio.push_back(rendition);
        }
        else if (line[0] != '#' && pending)
        {
            variant.url = resolve(base_url, std::string(line));
            master.variants.push_back(variant);
            pending = false;
        }
    }
    std::stable_sort(master.variants.begin(), master.variants.end(),
                     [](const Variant &a, const Variant &b)
                     {
                         if (rank_height(a) != rank_height(b))
                             return rank_height(a) > rank_height(b);
                         return a.bandwidth > b.bandwidth;
                     });
    return master;
}

int pick(const Master &master, int max_height)
{
    int smallest = -1;
    for (int i = 0; i < static_cast<int>(master.variants.size()); ++i)
    {
        const Variant &variant = master.variants[static_cast<std::size_t>(i)];
        // A sound-only variant is the last resort.
        const bool sound_only = variant.height == 0 && !variant.codecs.empty() &&
                                variant.codecs.find("avc") == std::string::npos &&
                                variant.codecs.find("hvc") == std::string::npos &&
                                variant.codecs.find("hev") == std::string::npos;
        if (sound_only && smallest >= 0)
            continue;
        if (!sound_only && rank_height(variant) <= max_height)
            return i;
        smallest = i;
    }
    return smallest;
}

std::vector<int> audio_choices(const Master &master, int variant)
{
    std::vector<int> out;
    const std::string &group = master.variants[static_cast<std::size_t>(variant)].audio_group;
    if (group.empty())
        return out;
    for (int i = 0; i < static_cast<int>(master.audio.size()); ++i)
    {
        if (master.audio[static_cast<std::size_t>(i)].group == group)
            out.push_back(i);
    }
    return out;
}

std::string single(const Master &master, int variant, int audio)
{
    const Variant &chosen = master.variants[static_cast<std::size_t>(variant)];
    std::string out = "#EXTM3U\n#EXT-X-VERSION:6\n";
    const bool separate = audio >= 0 && !master.audio[static_cast<std::size_t>(audio)].url.empty();
    if (separate)
    {
        const Rendition &rendition = master.audio[static_cast<std::size_t>(audio)];
        out += "#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"a\",NAME=\"" + clean(rendition.name) + "\",DEFAULT=YES,URI=\"" +
               rendition.url + "\"\n";
    }
    out += "#EXT-X-STREAM-INF:BANDWIDTH=" + std::to_string(std::max(1L, chosen.bandwidth));
    if (separate)
        out += ",AUDIO=\"a\"";
    return out + "\n" + chosen.url + "\n";
}

} // namespace tv::hls
