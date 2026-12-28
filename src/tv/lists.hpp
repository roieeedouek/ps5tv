// PS5Tv - Which channels a list shows and in what order.
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "tv/catalog.hpp"
#include "tv/store.hpp"

#include <string>
#include <vector>

namespace tv
{

enum class Kind : int
{
    country,
    category,
    language,
    none,
};
const std::vector<Group> &groups_of(const Catalog &catalog, Kind kind);
const GroupNames &names_of(const Names &names, Kind kind);
// "country:il", as in State::hidden_lists and State::orders.
std::string list_id(Kind kind, const std::string &code);

// Answers for every channel at once what is hidden.
class Filter
{
  public:
    Filter(const Catalog &catalog, const State &state);
    // Hidden by itself, or region-locked while those are left out.
    bool channel_hidden(const Channel &channel) const;
    // Whether a list of this kind shows the channel. It is gone when its
    // country is hidden, or all of its categories, or all of its languages;
    // but a list that was opened is not thinned out by others of its kind.
    bool shows(const Channel &channel, Kind kind) const;

  private:
    const State &state_;
    std::vector<bool> countries_, languages_;
    std::uint32_t categories_ = 0;
};

// The channels of one group that are shown, by name.
std::vector<int> group_channels(const Catalog &catalog, const Filter &filter, Kind kind, int group);
bool in_group(const Channel &channel, Kind kind, int group);

// Channels by name, sorted and with moved channels at their places.
std::vector<int> arrange(const Catalog &catalog, const Names &names, std::vector<int> channels, const Order &order);
void sort_by_country(const Catalog &catalog, const Names &names, std::vector<int> *channels);

// The list with the block of channels taken out and put back, the first of
// them at index `to`.
std::vector<int> moved(const std::vector<int> &channels, const std::vector<int> &block, int to);
// Keeps the arrangement of a list after `block` was moved in it.
void remember(const Catalog &catalog, const std::vector<int> &channels, const std::vector<int> &block, Order *order);
// Puts the ids that are in `channels` in that order; the others stay where they are.
void reorder(const Catalog &catalog, const std::vector<int> &channels, std::vector<std::string> *ids);

} // namespace tv
