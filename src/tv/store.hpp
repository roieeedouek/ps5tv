// PS5Tv - What the app remembers: settings, favourites, recents, dead channels.
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace tv
{

enum class Aspect : int
{
    fit,
    zoom,
    stretch,
};

struct Settings
{
    std::string country; // the viewer's own country code; empty until chosen
    bool welcomed = false;
    bool resume_last = true;   // start on the channel watched last
    bool hide_geo = false;     // hide channels marked as region-locked
    bool skip_dead = true;     // move on from channels that don't play
    bool level_volume = true;  // bring loud and quiet channels together
    bool interface_sounds = true;
    int max_height = 1080;
    Aspect aspect = Aspect::fit;
    float volume = 1.0f;
    std::string language; // empty: the console's
    std::string theme;    // empty: the default
    bool pure_black = false;
    bool colorful = false;       // the focused row in the theme's color
    bool up_is_next = true;      // while watching
    bool clock_on_picture = false;
};

// How the viewer rearranged one list. Lists are by name unless it says otherwise.
struct Order
{
    bool by_country = false;
    // Channels put at a fixed place, from 0, by id.
    std::map<std::string, int> places;

    bool empty() const
    {
        return !by_country && places.empty();
    }
};

struct State
{
    Settings settings;
    std::vector<std::string> favorites; // in the viewer's order
    std::vector<std::string> recents;   // newest first
    std::unordered_set<std::string> hidden;
    std::set<std::string> hidden_lists; // "country:il", "category:news", "language:heb"
    std::set<std::string> hidden_menu;  // entries of the side menu
    std::map<std::string, Order> orders; // by list: "all", or as in hidden_lists
    // When a channel last failed to play, in seconds since 1970.
    std::unordered_map<std::string, std::int64_t> failed;
    std::string last_channel;

    bool is_favorite(const std::string &id) const;
    bool toggle_favorite(const std::string &id); // true when it now is one
    void watched(const std::string &id);
    bool recently_failed(const std::string &id, std::int64_t now) const;
};

std::string write_state(const State &state);
bool parse_state(const std::string &text, State *state);

} // namespace tv
