// PS5Tv - The channel list: tvgarden.world's channels, countries and categories.
// SPDX-License-Identifier: GPL-3.0-or-later

#include "tv/catalog.hpp"

#include "gfx/font.hpp"
#include "tv/json.hpp"

#include <algorithm>
#include <unordered_set>

namespace tv
{

namespace
{

constexpr const char *kRoot = "https://tvgarden.world/api/tv/";
constexpr int kFormat = 1;

// The site's category files, with the names shown. "adult" is fetched only to
// leave its channels out.
struct CategoryName
{
    const char *slug;
    const char *name;
};
constexpr CategoryName kCategories[] = {
    {"animation", "Animation"},   {"auto", "Auto"},
    {"business", "Business"},     {"classic", "Classic TV"},
    {"comedy", "Comedy"},         {"cooking", "Cooking"},
    {"culture", "Culture"},       {"documentary", "Documentary"},
    {"education", "Education"},   {"entertainment", "Entertainment"},
    {"family", "Family"},         {"general", "General"},
    {"kids", "Kids"},             {"legislative", "Parliament"},
    {"lifestyle", "Lifestyle"},   {"movies", "Movies"},
    {"music", "Music"},           {"news", "News"},
    {"outdoor", "Outdoor"},       {"public", "Public"},
    {"relax", "Relax"},           {"religious", "Religious"},
    {"science", "Science"},       {"series", "Series"},
    {"shop", "Shopping"},         {"sports", "Sports"},
    {"top-news", "Top news"},     {"travel", "Travel"},
    {"weather", "Weather"},
};
static_assert(std::size(kCategories) <= 32);

// The base letter of U+00C0..U+017F, one per code point ('*': two letters or none).
constexpr std::string_view kLatin =
    "aaaaaaaceeeeiiiidnooooo*ouuuuyts" // C0-DF
    "aaaaaaaceeeeiiiidnooooo*ouuuuyty" // E0-FF
    "aaaaaaccccccccddddeeeeeeeeeegggg" // 100-11F
    "gggghhhhiiiiiiiiiiiijjkkklllllll" // 120-13F
    "lllnnnnnnnnnoooooooorrrrrrssssss" // 140-15F
    "ssttttttuuuuuuuuuuuuwwyyyzzzzzzs"; // 160-17F
static_assert(kLatin.size() == 0x180 - 0xC0);

void append_utf8(std::string *out, std::uint32_t c)
{
    if (c < 0x80)
        out->push_back(static_cast<char>(c));
    else if (c < 0x800)
    {
        out->push_back(static_cast<char>(0xC0 | (c >> 6)));
        out->push_back(static_cast<char>(0x80 | (c & 63)));
    }
    else if (c < 0x10000)
    {
        out->push_back(static_cast<char>(0xE0 | (c >> 12)));
        out->push_back(static_cast<char>(0x80 | ((c >> 6) & 63)));
        out->push_back(static_cast<char>(0x80 | (c & 63)));
    }
    else
    {
        out->push_back(static_cast<char>(0xF0 | (c >> 18)));
        out->push_back(static_cast<char>(0x80 | ((c >> 12) & 63)));
        out->push_back(static_cast<char>(0x80 | ((c >> 6) & 63)));
        out->push_back(static_cast<char>(0x80 | (c & 63)));
    }
}

std::string lower(std::string_view text)
{
    std::string out(text);
    for (char &c : out)
        c = c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c;
    return out;
}

std::string upper(std::string text)
{
    for (char &c : text)
        c = c >= 'a' && c <= 'z' ? static_cast<char>(c - 32) : c;
    return text;
}

// Sorts groups and channels by name, renumbers what refers to them, counts.
void finish(Catalog *catalog)
{
    const auto sort_groups = [](std::vector<Group> *groups)
    {
        std::vector<std::uint16_t> order(groups->size());
        for (std::size_t i = 0; i < order.size(); ++i)
        {
            order[i] = static_cast<std::uint16_t>(i);
            (*groups)[i].key = fold((*groups)[i].name);
            (*groups)[i].count = 0;
        }
        std::sort(order.begin(), order.end(),
                  [&](std::uint16_t a, std::uint16_t b) { return (*groups)[a].key < (*groups)[b].key; });
        std::vector<Group> sorted;
        std::vector<std::uint16_t> moved(groups->size());
        for (std::size_t i = 0; i < order.size(); ++i)
        {
            moved[order[i]] = static_cast<std::uint16_t>(i);
            sorted.push_back((*groups)[order[i]]);
        }
        *groups = std::move(sorted);
        return moved;
    };
    const auto countries = sort_groups(&catalog->countries);
    const auto languages = sort_groups(&catalog->languages);
    const auto categories = sort_groups(&catalog->categories);
    for (Channel &channel : catalog->channels)
    {
        channel.key = fold(channel.name);
        channel.country = countries[channel.country];
        ++catalog->countries[channel.country].count;
        for (std::uint16_t &language : channel.languages)
        {
            language = languages[language];
            ++catalog->languages[language].count;
        }
        std::uint32_t bits = 0;
        for (std::size_t i = 0; i < categories.size(); ++i)
        {
            if ((channel.categories >> i & 1u) == 0)
                continue;
            bits |= 1u << categories[i];
            ++catalog->categories[categories[i]].count;
        }
        channel.categories = bits;
    }
    std::sort(catalog->channels.begin(), catalog->channels.end(),
              [](const Channel &a, const Channel &b) { return a.key != b.key ? a.key < b.key : a.id < b.id; });
    catalog->by_id.clear();
    for (std::size_t i = 0; i < catalog->channels.size(); ++i)
        catalog->by_id[catalog->channels[i].id] = static_cast<int>(i);
}

std::uint16_t intern(std::vector<Group> *groups, std::unordered_map<std::string, std::uint16_t> *known,
                     const std::string &code, const std::function<std::string()> &name)
{
    const auto found = known->find(code);
    if (found != known->end())
        return found->second;
    const auto index = static_cast<std::uint16_t>(groups->size());
    Group group;
    group.code = code;
    group.name = name();
    if (group.name.empty())
        group.name = code;
    groups->push_back(group);
    (*known)[code] = index;
    return index;
}

} // namespace

std::string fold(std::string_view text)
{
    std::string out;
    std::size_t at = 0;
    while (at < text.size())
    {
        std::uint32_t c = hui::gfx::next_codepoint(text, &at);
        if (c >= 'A' && c <= 'Z')
            c += 32;
        else if (c >= 0xC0 && c < 0x180 && kLatin[c - 0xC0] != '*')
            c = static_cast<unsigned char>(kLatin[c - 0xC0]);
        else if (c >= 0x410 && c <= 0x42F) // Cyrillic capitals
            c += 32;
        else if ((c >= 0x591 && c <= 0x5C7 && c != 0x5BE) || (c >= 0x64B && c <= 0x65F) || c == 0x640)
            continue;
        if (c == 0x401 || c == 0x451) // yo is mostly written as ye
            c = 0x435;
        else if (c == 0x622 || c == 0x623 || c == 0x625) // alef with anything on it
            c = 0x627;
        else if (c == 0x629)
            c = 0x647;
        else if (c == 0x649)
            c = 0x64A;
        append_utf8(&out, c);
    }
    return out;
}

int Catalog::find(const std::string &id) const
{
    const auto found = by_id.find(id);
    return found == by_id.end() ? -1 : found->second;
}

int Catalog::country(std::string_view code) const
{
    for (std::size_t i = 0; i < countries.size(); ++i)
    {
        if (countries[i].code == code)
            return static_cast<int>(i);
    }
    return -1;
}

std::string Catalog::category_names(const Channel &channel, int limit) const
{
    std::string out;
    for (std::size_t i = 0; i < categories.size() && limit > 0; ++i)
    {
        if ((channel.categories >> i & 1u) == 0)
            continue;
        out += (out.empty() ? "" : ", ") + categories[i].name;
        --limit;
    }
    return out;
}

std::string Catalog::language_names(const Channel &channel, int limit) const
{
    std::string out;
    for (const std::uint16_t language : channel.languages)
    {
        if (limit-- <= 0)
            break;
        out += (out.empty() ? "" : ", ") + languages[language].name;
    }
    return out;
}

bool parse_catalog(std::string_view text, Catalog *out, std::string *error)
{
    *out = Catalog{};
    json::Value root;
    if (!json::parse(text, &root, error))
        return false;
    if (static_cast<int>(root["format"].num()) != kFormat)
    {
        *error = "The saved list is from another version";
        return false;
    }
    out->fetched = static_cast<std::int64_t>(root["fetched"].num());
    const auto read_groups = [&](const char *name, std::vector<Group> *groups)
    {
        for (const json::Value &item : root[name].items())
        {
            Group group;
            group.code = item.at(0).str();
            group.name = item.at(1).str();
            groups->push_back(group);
        }
    };
    read_groups("countries", &out->countries);
    read_groups("languages", &out->languages);
    read_groups("categories", &out->categories);
    if (out->categories.size() > 32)
        return false;
    // [id, name, country, category bits, geo-blocked, [languages], [urls]]
    for (const json::Value &item : root["channels"].items())
    {
        Channel channel;
        channel.id = item.at(0).str();
        channel.name = item.at(1).str();
        const auto country = static_cast<std::size_t>(item.at(2).num());
        channel.country = static_cast<std::uint16_t>(country);
        channel.categories = static_cast<std::uint32_t>(item.at(3).num());
        channel.geo_blocked = item.at(4).num() != 0.0;
        for (const json::Value &language : item.at(5).items())
        {
            const auto index = static_cast<std::size_t>(language.num());
            if (index < out->languages.size())
                channel.languages.push_back(static_cast<std::uint16_t>(index));
        }
        for (const json::Value &url : item.at(6).items())
            channel.urls.emplace_back(url.str());
        if (country < out->countries.size() && !channel.id.empty() && !channel.urls.empty())
            out->channels.push_back(std::move(channel));
    }
    if (out->channels.empty())
    {
        *error = "The channel list is empty";
        return false;
    }
    finish(out);
    return true;
}

std::string write_catalog(const Catalog &catalog)
{
    std::string out = "{\"format\":" + std::to_string(kFormat) + ",\"fetched\":" + std::to_string(catalog.fetched);
    const auto write_groups = [&](const char *name, const std::vector<Group> &groups)
    {
        out += std::string(",\"") + name + "\":[";
        for (std::size_t i = 0; i < groups.size(); ++i)
            out += (i ? "," : "") + ("[" + json::quote(groups[i].code)) + "," + json::quote(groups[i].name) + "]";
        out += "]";
    };
    write_groups("countries", catalog.countries);
    write_groups("languages", catalog.languages);
    write_groups("categories", catalog.categories);
    out += ",\"channels\":[";
    bool first = true;
    for (const Channel &channel : catalog.channels)
    {
        out += first ? "\n[" : ",\n[";
        first = false;
        out += json::quote(channel.id) + "," + json::quote(channel.name) + "," + std::to_string(channel.country) + "," +
               std::to_string(channel.categories) + "," + (channel.geo_blocked ? "1" : "0") + ",[";
        for (std::size_t i = 0; i < channel.languages.size(); ++i)
            out += (i ? "," : "") + std::to_string(channel.languages[i]);
        out += "],[";
        for (std::size_t i = 0; i < channel.urls.size(); ++i)
            out += (i ? "," : "") + json::quote(channel.urls[i]);
        out += "]]";
    }
    return out + "]}\n";
}

bool fetch_catalog(std::int64_t now, const std::function<bool()> &cancelled,
                   const std::function<void(float)> &progress, Catalog *out, std::string *error)
{
    *out = Catalog{};
    out->fetched = now;
    http::Client client;
    http::Options options;
    options.timeout_seconds = 60;
    options.cancelled = cancelled;
    const float steps = static_cast<float>(std::size(kCategories)) + 4.0f;
    float done = 0.0f;
    const auto load = [&](const std::string &file, json::Value *value)
    {
        std::string body;
        if (!client.get(kRoot + file + ".json", options, &body, error))
            return false;
        if (progress)
            progress(++done / steps);
        return json::parse(body, value, error);
    };

    json::Value countries, languages, all, adult;
    if (!load("countries_metadata", &countries) || !load("languages_metadata", &languages) ||
        !load("categories/all", &all) || !load("categories/adult", &adult))
        return false;
    std::unordered_set<std::string> left_out;
    for (const json::Value &item : adult.items())
        left_out.emplace(item["nanoid"].str());

    std::unordered_map<std::string, std::uint16_t> known_countries, known_languages;
    std::unordered_map<std::string, std::size_t> index;
    for (const json::Value &item : all.items())
    {
        Channel channel;
        channel.id = item["nanoid"].str();
        channel.name = item["name"].str();
        // Channels that are only on YouTube have no stream to play.
        for (const json::Value &url : item["stream_urls"].items())
        {
            if (url.str().substr(0, 4) == "http")
                channel.urls.emplace_back(url.str());
        }
        if (channel.id.empty() || channel.name.empty() || channel.urls.empty() || left_out.count(channel.id) != 0 ||
            index.count(channel.id) != 0)
            continue;
        channel.geo_blocked = item["isGeoBlocked"].boolean();
        const std::string country = lower(item["country"].str());
        channel.country = intern(&out->countries, &known_countries, country,
                                 [&] { return std::string(countries[upper(country)]["country"].str()); });
        for (const json::Value &language : item["languages"].items())
        {
            const std::string code = lower(language.str());
            const std::uint16_t number = intern(&out->languages, &known_languages, code,
                                                [&] { return std::string(languages[code]["name"].str()); });
            if (std::find(channel.languages.begin(), channel.languages.end(), number) == channel.languages.end())
                channel.languages.push_back(number);
        }
        index[channel.id] = out->channels.size();
        out->channels.push_back(std::move(channel));
    }
    for (std::size_t i = 0; i < std::size(kCategories); ++i)
    {
        Group group;
        group.code = kCategories[i].slug;
        group.name = kCategories[i].name;
        out->categories.push_back(group);
        json::Value members;
        if (!load(std::string("categories/") + kCategories[i].slug, &members))
        {
            // One category gone from the site must not lose the whole list.
            if (cancelled && cancelled())
                return false;
            continue;
        }
        for (const json::Value &item : members.items())
        {
            const auto found = index.find(std::string(item["nanoid"].str()));
            if (found != index.end())
                out->channels[found->second].categories |= 1u << i;
        }
    }
    if (out->channels.size() < 100)
    {
        *error = "The site's channel list looks incomplete";
        return false;
    }
    finish(out);
    return true;
}

Names translate(const Catalog &catalog, const std::function<const std::string *(const std::string &)> &text)
{
    const auto make = [&](const std::vector<Group> &groups, const std::string &kind)
    {
        GroupNames out;
        std::vector<bool> foreign; // no translation: after the ones that have one
        for (const Group &group : groups)
        {
            const std::string *found = text(kind + group.code);
            foreign.push_back(found == nullptr);
            out.names.push_back(found != nullptr ? *found : group.name);
            out.keys.push_back(fold(out.names.back()));
            out.order.push_back(static_cast<int>(out.order.size()));
        }
        std::stable_sort(out.order.begin(), out.order.end(), [&](int first, int second)
                         {
                             const auto a = static_cast<std::size_t>(first);
                             const auto b = static_cast<std::size_t>(second);
                             return foreign[a] != foreign[b] ? foreign[b] : out.keys[a] < out.keys[b];
                         });
        out.rank.resize(out.order.size());
        for (std::size_t i = 0; i < out.order.size(); ++i)
            out.rank[static_cast<std::size_t>(out.order[i])] = static_cast<int>(i);
        return out;
    };
    return {make(catalog.countries, "country."), make(catalog.languages, "language."),
            make(catalog.categories, "category.")};
}

std::vector<int> search(const Catalog &catalog, std::string_view query, std::size_t limit, const Names *names)
{
    std::vector<std::string> words;
    const std::string folded = fold(query);
    std::size_t at = 0;
    while (at < folded.size())
    {
        const std::size_t end = std::min(folded.find(' ', at), folded.size());
        if (end > at)
            words.push_back(folded.substr(at, end - at));
        at = end + 1;
    }
    std::vector<std::pair<int, int>> scored;
    if (words.empty())
        return {};
    // 0 no match, 1 a match in the group's name, 2 inside the channel's name,
    // 3 at the start of a word of it, 4 at its start.
    const auto score = [&](const Channel &channel, const std::string &word)
    {
        const std::size_t found = channel.key.find(word);
        if (found == 0)
            return 4;
        if (channel.key.find(" " + word) != std::string::npos)
            return 3;
        if (found != std::string::npos)
            return 2;
        const auto starts = [&](const std::vector<Group> &groups, const GroupNames *translated, std::size_t index)
        {
            const auto matches = [&](const std::string &key)
            { return key.rfind(word, 0) == 0 || key.find(" " + word) != std::string::npos; };
            return matches(groups[index].key) || (translated != nullptr && matches(translated->keys[index]));
        };
        if (word.size() < 3)
            return 0;
        if (starts(catalog.countries, names != nullptr ? &names->countries : nullptr, channel.country))
            return 1;
        for (const std::uint16_t language : channel.languages)
        {
            if (starts(catalog.languages, names != nullptr ? &names->languages : nullptr, language))
                return 1;
        }
        for (std::size_t i = 0; i < catalog.categories.size(); ++i)
        {
            if ((channel.categories >> i & 1u) != 0 && starts(catalog.categories, names != nullptr ? &names->categories : nullptr, i))
                return 1;
        }
        return 0;
    };
    for (std::size_t i = 0; i < catalog.channels.size(); ++i)
    {
        int total = 0;
        for (const std::string &word : words)
        {
            const int points = score(catalog.channels[i], word);
            total = points == 0 ? -1000 : total + points;
        }
        if (total > 0)
            scored.emplace_back(-total, static_cast<int>(i));
    }
    std::sort(scored.begin(), scored.end());
    std::vector<int> out;
    for (std::size_t i = 0; i < scored.size() && i < limit; ++i)
        out.push_back(scored[i].second);
    return out;
}

} // namespace tv
