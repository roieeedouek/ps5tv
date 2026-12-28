// PS5Tv - What the app remembers: settings, favourites, recents, dead channels.
// SPDX-License-Identifier: GPL-3.0-or-later

#include "tv/store.hpp"

#include "tv/json.hpp"

#include <algorithm>

namespace tv
{

namespace
{
constexpr std::size_t kRecents = 40;
constexpr std::int64_t kFailedFor = 6 * 3600;
} // namespace

bool State::is_favorite(const std::string &id) const
{
    return std::find(favorites.begin(), favorites.end(), id) != favorites.end();
}

bool State::toggle_favorite(const std::string &id)
{
    const auto found = std::find(favorites.begin(), favorites.end(), id);
    if (found != favorites.end())
    {
        favorites.erase(found);
        return false;
    }
    favorites.push_back(id);
    return true;
}

void State::watched(const std::string &id)
{
    recents.erase(std::remove(recents.begin(), recents.end(), id), recents.end());
    recents.insert(recents.begin(), id);
    if (recents.size() > kRecents)
        recents.resize(kRecents);
    last_channel = id;
}

bool State::recently_failed(const std::string &id, std::int64_t now) const
{
    const auto found = failed.find(id);
    return found != failed.end() && now - found->second < kFailedFor;
}

std::string write_state(const State &state)
{
    const Settings &s = state.settings;
    const auto flag = [](bool value) { return value ? "true" : "false"; };
    const auto list = [](const auto &ids)
    {
        std::string out = "[";
        for (const std::string &id : ids)
            out += (out.size() > 1 ? "," : "") + json::quote(id);
        return out + "]";
    };
    std::string out = "{\n\"country\":" + json::quote(s.country);
    out += std::string(",\n\"welcomed\":") + flag(s.welcomed);
    out += std::string(",\n\"resume_last\":") + flag(s.resume_last);
    out += std::string(",\n\"hide_geo\":") + flag(s.hide_geo);
    out += std::string(",\n\"skip_dead\":") + flag(s.skip_dead);
    out += std::string(",\n\"level_volume\":") + flag(s.level_volume);
    out += std::string(",\n\"interface_sounds\":") + flag(s.interface_sounds);
    out += ",\n\"max_height\":" + std::to_string(s.max_height);
    out += ",\n\"aspect\":" + std::to_string(static_cast<int>(s.aspect));
    out += ",\n\"volume\":" + std::to_string(static_cast<int>(s.volume * 100.0f + 0.5f));
    out += ",\n\"language\":" + json::quote(s.language);
    out += ",\n\"theme\":" + json::quote(s.theme);
    out += std::string(",\n\"pure_black\":") + flag(s.pure_black);
    out += std::string(",\n\"colorful\":") + flag(s.colorful);
    out += std::string(",\n\"up_is_next\":") + flag(s.up_is_next);
    out += std::string(",\n\"clock_on_picture\":") + flag(s.clock_on_picture);
    out += ",\n\"last_channel\":" + json::quote(state.last_channel);
    out += ",\n\"favorites\":" + list(state.favorites);
    out += ",\n\"recents\":" + list(state.recents);
    out += ",\n\"hidden\":" + list(state.hidden);
    out += ",\n\"hidden_lists\":" + list(state.hidden_lists);
    out += ",\n\"hidden_menu\":" + list(state.hidden_menu);
    out += ",\n\"orders\":{";
    bool first = true;
    for (const auto &[id, order] : state.orders)
    {
        if (order.empty())
            continue;
        out += (first ? "" : ",") + json::quote(id) + ":{\"by_country\":" + flag(order.by_country) + ",\"places\":{";
        first = false;
        bool first_place = true;
        for (const auto &[channel, place] : order.places)
        {
            out += (first_place ? "" : ",") + json::quote(channel) + ":" + std::to_string(place);
            first_place = false;
        }
        out += "}}";
    }
    out += "},\n\"failed\":{";
    first = true;
    for (const auto &[id, when] : state.failed)
    {
        out += (first ? "" : ",") + json::quote(id) + ":" + std::to_string(when);
        first = false;
    }
    return out + "}\n}\n";
}

bool parse_state(const std::string &text, State *state)
{
    json::Value root;
    if (!json::parse(text, &root) || !root.is_object())
        return false;
    *state = State{};
    Settings &s = state->settings;
    s.country = root["country"].str();
    s.welcomed = root["welcomed"].boolean(s.welcomed);
    s.resume_last = root["resume_last"].boolean(s.resume_last);
    s.hide_geo = root["hide_geo"].boolean(s.hide_geo);
    s.skip_dead = root["skip_dead"].boolean(s.skip_dead);
    s.level_volume = root["level_volume"].boolean(s.level_volume);
    s.interface_sounds = root["interface_sounds"].boolean(s.interface_sounds);
    s.max_height = std::clamp(static_cast<int>(root["max_height"].num(1080)), 240, 2160);
    s.aspect = static_cast<Aspect>(std::clamp(static_cast<int>(root["aspect"].num()), 0, 2));
    s.volume = std::clamp(static_cast<float>(root["volume"].num(100)) / 100.0f, 0.0f, 1.0f);
    s.language = root["language"].str();
    s.theme = root["theme"].str();
    s.pure_black = root["pure_black"].boolean(s.pure_black);
    s.colorful = root["colorful"].boolean(s.colorful);
    s.up_is_next = root["up_is_next"].boolean(s.up_is_next);
    s.clock_on_picture = root["clock_on_picture"].boolean(s.clock_on_picture);
    state->last_channel = root["last_channel"].str();
    for (const json::Value &id : root["favorites"].items())
        state->favorites.emplace_back(id.str());
    for (const json::Value &id : root["recents"].items())
        state->recents.emplace_back(id.str());
    for (const json::Value &id : root["hidden"].items())
        state->hidden.emplace(id.str());
    for (const json::Value &id : root["hidden_lists"].items())
        state->hidden_lists.emplace(id.str());
    for (const json::Value &id : root["hidden_menu"].items())
        state->hidden_menu.emplace(id.str());
    for (const auto &[id, value] : root["orders"].members())
    {
        Order order;
        order.by_country = value["by_country"].boolean(false);
        for (const auto &[channel, place] : value["places"].members())
            order.places[channel] = std::clamp(static_cast<int>(place.num()), 0, 99999);
        if (!order.empty())
            state->orders[id] = std::move(order);
    }
    for (const auto &[id, when] : root["failed"].members())
        state->failed[id] = static_cast<std::int64_t>(when.num());
    return true;
}

} // namespace tv
