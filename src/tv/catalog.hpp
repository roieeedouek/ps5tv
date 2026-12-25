// PS5Tv - The channel list: tvgarden.world's channels, countries and categories.
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "tv/http.hpp"

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace tv
{

struct Channel
{
    std::string id;
    std::string name;
    std::string key; // the name in lower case without accents, for search and sorting
    std::vector<std::string> urls;
    std::vector<std::uint16_t> languages; // indexes into Catalog::languages
    std::uint16_t country = 0;            // index into Catalog::countries
    std::uint32_t categories = 0;         // one bit per Catalog::categories entry
    bool geo_blocked = false;
};

struct Group
{
    std::string code;
    std::string name;
    std::string key;
    int count = 0;
};

struct Catalog
{
    std::vector<Channel> channels; // by name
    std::vector<Group> countries;  // by name
    std::vector<Group> languages;  // by name
    std::vector<Group> categories; // by name
    std::unordered_map<std::string, int> by_id;
    std::int64_t fetched = 0; // seconds since 1970

    int find(const std::string &id) const;
    int country(std::string_view code) const;
    // "News, Business"
    std::string category_names(const Channel &channel, int limit = 2) const;
    std::string language_names(const Channel &channel, int limit = 2) const;
};

// Lower case, Latin accents removed, other scripts left as they are.
std::string fold(std::string_view text);

// The app's own compact file (assets/catalog.json, or the saved download).
bool parse_catalog(std::string_view text, Catalog *out, std::string *error);
std::string write_catalog(const Catalog &catalog);

// Downloads every list from tvgarden.world and joins them.
bool fetch_catalog(std::int64_t now, const std::function<bool()> &cancelled,
                   const std::function<void(float)> &progress, Catalog *out, std::string *error);

// Channels whose name, country, language or category matches every word, best first.
std::vector<int> search(const Catalog &catalog, std::string_view query, std::size_t limit = 300);

} // namespace tv
