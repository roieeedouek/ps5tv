// PS5Tv - The interface: many channels at once, and the order of lists.
// SPDX-License-Identifier: GPL-3.0-or-later

#include "tv/app.hpp"

#include "tv/console.hpp"
#include "tv/texts.hpp"

#include <algorithm>
#include <unordered_set>

namespace tv
{

using hui::Action;
using hui::Direction;
using hui::InputFrame;
using hui::audio::Cue;

const std::vector<int> &App::shown() const
{
    return section_ == Section::search ? results_ : channels_;
}

std::vector<int> App::selected_channels() const
{
    std::vector<int> out;
    for (const int channel : shown())
    {
        if (selected_.count(channel) != 0)
            out.push_back(channel);
    }
    return out;
}

int App::any_favorite(const std::vector<int> &channels) const
{
    const std::unordered_set<std::string> favorites(state_.favorites.begin(), state_.favorites.end());
    return static_cast<int>(std::count_if(
        channels.begin(), channels.end(),
        [&](int channel) { return favorites.count(catalog_->channels[static_cast<std::size_t>(channel)].id) != 0; }));
}

void App::favor(const std::vector<int> &channels, bool add)
{
    std::unordered_set<std::string> ids;
    if (add)
        ids.insert(state_.favorites.begin(), state_.favorites.end());
    int changed = 0;
    std::string name;
    for (const int channel : channels)
    {
        const Channel &item = catalog_->channels[static_cast<std::size_t>(channel)];
        if (!ids.insert(item.id).second)
            continue;
        name = item.name;
        if (add)
        {
            state_.favorites.push_back(item.id);
            ++changed;
        }
    }
    if (!add)
    {
        const std::size_t before = state_.favorites.size();
        state_.favorites.erase(std::remove_if(state_.favorites.begin(), state_.favorites.end(),
                                              [&](const std::string &id) { return ids.count(id) != 0; }),
                               state_.favorites.end());
        changed = static_cast<int>(before - state_.favorites.size());
    }
    toast(tr(add ? "say_favorite" : "say_unfavorite", {changed == 1 && channels.size() == 1 ? name : std::to_string(changed)}));
    cue(add ? Cue::favorite_on : Cue::favorite_off);
    save();
    end_mode();
    if (section_ == Section::favorites)
    {
        positions_[list_key()] = list_;
        rebuild_list();
    }
}

void App::hide(const std::vector<int> &channels)
{
    if (channels.empty())
        return;
    for (const int channel : channels)
        state_.hidden.insert(catalog_->channels[static_cast<std::size_t>(channel)].id);
    toast(channels.size() == 1
              ? tr("say_hidden", {catalog_->channels[static_cast<std::size_t>(channels[0])].name})
              : tr("say_hidden_many", {std::to_string(channels.size())}));
    after_hiding();
}

void App::hide_group(Kind kind, int group)
{
    state_.hidden_lists.insert(tv::list_id(kind, groups_of(*catalog_, kind)[static_cast<std::size_t>(group)].code));
    toast(tr("say_hidden", {names_of(names_, kind).names[static_cast<std::size_t>(group)]}));
    if (group_ == group && groups() != nullptr)
        leave_group();
    after_hiding();
}

void App::after_hiding()
{
    save();
    positions_[list_key()] = list_;
    rebuild_list();
    run_search();
    if (section_ == Section::search)
        list_.clamp(static_cast<int>(results_.size()));
    zap_list_.erase(std::remove_if(zap_list_.begin(), zap_list_.end(),
                                   [&](int channel) {
                                       return state_.hidden.count(
                                                  catalog_->channels[static_cast<std::size_t>(channel)].id) != 0;
                                   }),
                    zap_list_.end());
}

void App::set_country(int country)
{
    state_.settings.country = catalog_->countries[static_cast<std::size_t>(country)].code;
    toast(tr("say_country_set", {country_name(country)}));
    save();
}

void App::surprise(const std::vector<int> &from)
{
    std::vector<int> choices;
    const std::int64_t now = console::unix_time();
    for (const int channel : from)
    {
        const std::string &id = catalog_->channels[static_cast<std::size_t>(channel)].id;
        if (channel != current_ && state_.hidden.count(id) == 0 && !state_.recently_failed(id, now))
            choices.push_back(channel);
    }
    if (choices.empty())
        return toast(tr("no_other"));
    if (screen_ != Screen::watch)
        adopt_list(from);
    const std::size_t pick = std::uniform_int_distribution<std::size_t>(0, choices.size() - 1)(random_);
    tune(choices[pick], 1, false); // moves on if it doesn't play
    skips_ = 0;
    screen_ = Screen::watch;
    cue(Cue::launch);
}

// ---- order ----

bool App::can_order() const
{
    return section_ != Section::search && section_ != Section::recent && !list_id().empty() && channels_.size() > 1;
}

void App::sort_list(bool by_country)
{
    if (section_ == Section::favorites)
    {
        std::vector<int> all = channels_;
        std::sort(all.begin(), all.end()); // the catalog is by name
        if (by_country)
            sort_by_country(*catalog_, names_, &all);
        reorder(*catalog_, all, &state_.favorites);
    }
    else
    {
        Order order;
        order.by_country = by_country;
        if (order.empty())
            state_.orders.erase(list_id());
        else
            state_.orders[list_id()] = order;
    }
    toast(tr("say_sorted"));
    list_ = Scroller{};
    order_changed();
}

void App::reset_order()
{
    state_.orders.erase(list_id());
    toast(tr("say_sorted"));
    list_ = Scroller{};
    order_changed();
}

void App::order_changed()
{
    save();
    positions_[list_key()] = list_;
    rebuild_list();
    if (zap_id_ == list_id()) // the numbers while watching follow
        zap_list_ = channels_;
}

void App::start_move(const std::vector<int> &block)
{
    if (block.empty() || !can_order())
        return;
    before_move_ = channels_;
    moving_ = block;
    selected_.clear();
    mode_ = Mode::move;
    const auto first = std::find(channels_.begin(), channels_.end(), block[0]);
    move_to(static_cast<int>(first - channels_.begin()));
    list_.settle(static_cast<int>(channels_.size()), 10);
}

void App::move_to(int place)
{
    move_place_ = std::clamp(place, 0, static_cast<int>(before_move_.size() - moving_.size()));
    channels_ = moved(before_move_, moving_, move_place_);
    list_.focus = move_place_;
}

void App::end_move(bool keep)
{
    mode_ = Mode::browse;
    if (!keep)
    {
        channels_ = before_move_;
        const auto at = std::find(channels_.begin(), channels_.end(), moving_[0]);
        list_.focus = static_cast<int>(at - channels_.begin());
        cue(Cue::back);
    }
    else
    {
        if (section_ == Section::favorites)
            reorder(*catalog_, channels_, &state_.favorites);
        else
            remember(*catalog_, channels_, moving_, &state_.orders[list_id()]);
        if (moving_.size() == 1)
            toast(tr("say_moved", {catalog_->channels[static_cast<std::size_t>(moving_[0])].name,
                                   std::to_string(move_place_ + 1)}));
        cue(Cue::select);
        order_changed();
    }
    moving_.clear();
}

void App::update_move(const InputFrame &input)
{
    const int last = static_cast<int>(before_move_.size() - moving_.size());
    int to = move_place_;
    if (input.is_pressed(Action::confirm))
        return end_move(true);
    if (input.is_pressed(Action::back))
        return end_move(false);
    if (input.is_pressed(Action::north))
        return open_number(last + 1, move_place_, [this](int place)
                           {
                               move_to(place);
                               list_.settle(static_cast<int>(channels_.size()), 10);
                           });
    if (input.nav == Direction::up)
        --to;
    else if (input.nav == Direction::down)
        ++to;
    else if (input.is_pressed(Action::page_prev))
        to -= 9;
    else if (input.is_pressed(Action::page_next))
        to += 9;
    else if (input.is_pressed(Action::jump_prev))
        to = 0;
    else if (input.is_pressed(Action::jump_next))
        to = last;
    if (std::clamp(to, 0, last) == move_place_)
        return;
    move_to(to);
    cue(Cue::focus);
}

void App::start_select(int channel)
{
    mode_ = Mode::select;
    selected_ = {channel};
}

void App::end_mode()
{
    if (mode_ == Mode::move)
        end_move(false);
    mode_ = Mode::browse;
    selected_.clear();
}

// ---- choosing a number ----

void App::open_number(int count, int start, std::function<void(int)> go)
{
    number_.open = true;
    number_.count = count;
    number_.go = std::move(go);
    number_.digits.clear();
    const std::size_t length = std::to_string(count).size();
    const std::string now = std::to_string(start + 1);
    for (std::size_t i = 0; i < length; ++i)
        number_.digits.push_back(i + now.size() < length ? 0 : now[i + now.size() - length] - '0');
    number_.at = static_cast<int>(length) - 1;
}

void App::update_number(const InputFrame &input)
{
    int &digit = number_.digits[static_cast<std::size_t>(number_.at)];
    if (input.nav == Direction::up || input.nav == Direction::down)
    {
        digit = (digit + (input.nav == Direction::up ? 1 : 9)) % 10;
        cue(Cue::tick);
    }
    else if (input.nav == Direction::left || input.nav == Direction::right)
    {
        const int count = static_cast<int>(number_.digits.size());
        number_.at = (number_.at + (input.nav == Direction::right ? 1 : count - 1)) % count;
        cue(Cue::tick);
    }
    else if (input.is_pressed(Action::back))
    {
        number_.open = false;
        cue(Cue::back);
    }
    else if (input.is_pressed(Action::confirm))
    {
        int value = 0;
        for (const int one : number_.digits)
            value = value * 10 + one;
        if (value < 1 || value > number_.count)
        {
            toast(tr("say_no_number", {std::to_string(value)}));
            cue(Cue::error);
            return;
        }
        number_.open = false;
        cue(Cue::select);
        const std::function<void(int)> go = std::move(number_.go);
        go(value - 1);
    }
}

} // namespace tv
