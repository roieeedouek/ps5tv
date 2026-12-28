// PS5Tv - Which channels a list shows and in what order.
// SPDX-License-Identifier: GPL-3.0-or-later

#include "tv/lists.hpp"

#include <algorithm>
#include <unordered_map>
#include <unordered_set>

namespace tv
{

namespace
{
const Channel &at(const Catalog &catalog, int channel)
{
    return catalog.channels[static_cast<std::size_t>(channel)];
}
} // namespace

const std::vector<Group> &groups_of(const Catalog &catalog, Kind kind)
{
    return kind == Kind::country ? catalog.countries : kind == Kind::category ? catalog.categories : catalog.languages;
}

const GroupNames &names_of(const Names &names, Kind kind)
{
    return kind == Kind::country ? names.countries : kind == Kind::category ? names.categories : names.languages;
}

std::string list_id(Kind kind, const std::string &code)
{
    return (kind == Kind::country ? "country:" : kind == Kind::category ? "category:" : "language:") + code;
}

Filter::Filter(const Catalog &catalog, const State &state) : state_(state)
{
    const auto hidden = [&](Kind kind, const Group &group) { return state.hidden_lists.count(list_id(kind, group.code)) != 0; };
    for (const Group &group : catalog.countries)
        countries_.push_back(hidden(Kind::country, group));
    for (const Group &group : catalog.languages)
        languages_.push_back(hidden(Kind::language, group));
    for (std::size_t i = 0; i < catalog.categories.size(); ++i)
        categories_ |= hidden(Kind::category, catalog.categories[i]) ? 1u << i : 0u;
}

bool Filter::channel_hidden(const Channel &channel) const
{
    return state_.hidden.count(channel.id) != 0 || (state_.settings.hide_geo && channel.geo_blocked);
}

bool Filter::shows(const Channel &channel, Kind kind) const
{
    if (channel_hidden(channel))
        return false;
    if (kind != Kind::country && countries_[channel.country])
        return false;
    if (kind != Kind::category && channel.categories != 0 && (channel.categories & ~categories_) == 0)
        return false;
    return kind == Kind::language || channel.languages.empty() ||
           !std::all_of(channel.languages.begin(), channel.languages.end(),
                        [&](std::uint16_t language) { return languages_[language]; });
}

bool in_group(const Channel &channel, Kind kind, int group)
{
    if (group < 0)
        return false;
    if (kind == Kind::country)
        return channel.country == group;
    if (kind == Kind::category)
        return (channel.categories >> group & 1u) != 0;
    return std::find(channel.languages.begin(), channel.languages.end(), group) != channel.languages.end();
}

std::vector<int> group_channels(const Catalog &catalog, const Filter &filter, Kind kind, int group)
{
    std::vector<int> out;
    for (std::size_t i = 0; i < catalog.channels.size(); ++i)
    {
        const Channel &channel = catalog.channels[i];
        if ((kind == Kind::none || in_group(channel, kind, group)) && filter.shows(channel, kind))
            out.push_back(static_cast<int>(i));
    }
    return out;
}

void sort_by_country(const Catalog &catalog, const Names &names, std::vector<int> *channels)
{
    std::sort(channels->begin(), channels->end(),
              [&](int a, int b)
              {
                  const int first = names.countries.rank[at(catalog, a).country];
                  const int second = names.countries.rank[at(catalog, b).country];
                  return first != second ? first < second : a < b; // the catalog is by name
              });
}

std::vector<int> arrange(const Catalog &catalog, const Names &names, std::vector<int> channels, const Order &order)
{
    if (order.by_country)
        sort_by_country(catalog, names, &channels);
    if (order.places.empty())
        return channels;
    std::vector<std::pair<int, int>> placed;
    std::vector<int> out;
    for (const int channel : channels)
    {
        const auto found = order.places.find(at(catalog, channel).id);
        if (found != order.places.end())
            placed.emplace_back(found->second, channel);
        else
            out.push_back(channel);
    }
    std::stable_sort(placed.begin(), placed.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
    for (const auto &[place, channel] : placed)
        out.insert(out.begin() + std::min<std::ptrdiff_t>(place, static_cast<std::ptrdiff_t>(out.size())), channel);
    return out;
}

std::vector<int> moved(const std::vector<int> &channels, const std::vector<int> &block, int to)
{
    const std::unordered_set<int> taken(block.begin(), block.end());
    std::vector<int> out;
    for (const int channel : channels)
    {
        if (taken.count(channel) == 0)
            out.push_back(channel);
    }
    to = std::clamp(to, 0, static_cast<int>(out.size()));
    out.insert(out.begin() + to, block.begin(), block.end());
    return out;
}

void remember(const Catalog &catalog, const std::vector<int> &channels, const std::vector<int> &block, Order *order)
{
    // Channels moved earlier shift too: their places become what is seen now,
    // so the list comes back exactly like this.
    for (std::size_t i = 0; i < channels.size(); ++i)
    {
        const std::string &id = at(catalog, channels[i]).id;
        if (order->places.count(id) != 0 || std::find(block.begin(), block.end(), channels[i]) != block.end())
            order->places[id] = static_cast<int>(i);
    }
}

void reorder(const Catalog &catalog, const std::vector<int> &channels, std::vector<std::string> *ids)
{
    std::unordered_set<std::string> known;
    for (const int channel : channels)
        known.insert(at(catalog, channel).id);
    std::size_t next = 0;
    for (std::string &id : *ids)
    {
        if (known.count(id) != 0 && next < channels.size())
            id = at(catalog, channels[next++]).id;
    }
}

} // namespace tv
