// PS5Tv - What the app remembers: settings, favourites, recents, dead channels.
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstdint>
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
};

struct State
{
    Settings settings;
    std::vector<std::string> favorites; // in the viewer's order
    std::vector<std::string> recents;   // newest first
    std::unordered_set<std::string> hidden;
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
