// PS5Tv - The interface: the settings, and the options of channels and lists.
// SPDX-License-Identifier: GPL-3.0-or-later

#include "tv/app.hpp"

#include "tv/console.hpp"
#include "tv/texts.hpp"
#include "tv/version.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>

namespace tv
{

using hui::Action;
using hui::InputFrame;
using hui::audio::Cue;

namespace
{

const int kSleepSteps[] = {0, 15, 30, 45, 60, 90, 120};
const int kQualitySteps[] = {480, 720, 1080, 2160};
const char *const kShapes[] = {"shape_fit", "shape_zoom", "shape_stretch"};

const std::string &on_off(bool on)
{
    return tr(on ? "on" : "off");
}

template <std::size_t N> int step_through(const int (&steps)[N], int value, int direction)
{
    int at = 0;
    for (std::size_t i = 0; i < N; ++i)
    {
        if (steps[i] <= value)
            at = static_cast<int>(i);
    }
    const int count = static_cast<int>(N);
    return steps[(at + (direction == 0 ? 1 : direction) + count) % count];
}

} // namespace

// ---- settings ----

void App::open_settings_page(SettingsPage page)
{
    settings_back_ = list_;
    settings_page_ = page;
    list_ = Scroller{};
}

std::vector<App::Option> App::settings_options()
{
    std::vector<Option> out;
    if (catalog_ == nullptr)
        return out;
    const auto shown_again = [this](const std::string &what)
    {
        toast(what);
        run_search();
        list_.clamp(static_cast<int>(settings_options().size()));
    };
    switch (settings_page_)
    {
    case SettingsPage::main:
        return main_settings();
    case SettingsPage::language:
    {
        const auto add = [&](const std::string &label, const std::string &code)
        {
            Option option{label, "", tr("help_language"), [this, code](int)
                          {
                              state_.settings.language = code;
                              load_language();
                              run_search();
                          }};
            option.checked = state_.settings.language == code;
            out.push_back(std::move(option));
        };
        add(tr("like_console"), "");
        for (const Language &item : kLanguages)
            add(item.name, item.code);
        break;
    }
    case SettingsPage::side_menu:
        for (int i = 0; i < static_cast<int>(Section::search); ++i)
        {
            const std::string code = menu_code(static_cast<Section>(i));
            const bool hidden = state_.hidden_menu.count(code) != 0;
            out.push_back({section_name(static_cast<Section>(i)), tr(hidden ? "hidden" : "shown"), "",
                           [this, code, hidden](int)
                           {
                               if (hidden)
                                   state_.hidden_menu.erase(code);
                               else
                                   state_.hidden_menu.insert(code);
                               const std::vector<Section> entries = menu();
                               nav_.focus = static_cast<int>(
                                   std::find(entries.begin(), entries.end(), Section::settings) - entries.begin());
                           }});
        }
        break;
    case SettingsPage::hidden_channels:
    {
        std::vector<int> channels;
        for (const std::string &id : state_.hidden)
        {
            if (const int channel = catalog_->find(id); channel >= 0)
                channels.push_back(channel);
        }
        std::sort(channels.begin(), channels.end());
        if (!state_.hidden.empty())
            out.push_back({tr("show_all"), "", "", [this, shown_again](int)
                           {
                               state_.hidden.clear();
                               shown_again(tr("say_all_shown"));
                           }});
        for (const int channel : channels)
        {
            const Channel &item = catalog_->channels[static_cast<std::size_t>(channel)];
            out.push_back({item.name, "", meta(item), [this, shown_again, id = item.id, name = item.name](int)
                           {
                               state_.hidden.erase(id);
                               shown_again(tr("say_shown", {name}));
                           }});
        }
        break;
    }
    case SettingsPage::hidden_lists:
        if (!state_.hidden_lists.empty())
            out.push_back({tr("show_all"), "", "", [this, shown_again](int)
                           {
                               state_.hidden_lists.clear();
                               shown_again(tr("say_all_shown"));
                           }});
        for (const Kind kind : {Kind::country, Kind::category, Kind::language})
        {
            const std::vector<Group> &source = groups_of(*catalog_, kind);
            for (const int i : names_of(names_, kind).order)
            {
                const std::string id = tv::list_id(kind, source[static_cast<std::size_t>(i)].code);
                if (state_.hidden_lists.count(id) == 0)
                    continue;
                const std::string name = names_of(names_, kind).names[static_cast<std::size_t>(i)];
                out.push_back({name, "",
                               tr(kind == Kind::country    ? "nav_countries"
                                  : kind == Kind::category ? "nav_categories"
                                                           : "nav_languages"),
                               [this, shown_again, id, name](int)
                               {
                                   state_.hidden_lists.erase(id);
                                   shown_again(tr("say_shown", {name}));
                               }});
            }
        }
        break;
    }
    return out;
}

std::vector<App::Option> App::main_settings()
{
    std::vector<Option> out;
    Settings &s = state_.settings;
    const auto page = [&](const char *label, std::string value, const char *help, SettingsPage target)
    {
        Option option{tr(label), std::move(value), tr(help), [this, target](int) { open_settings_page(target); }};
        option.opens = true;
        out.push_back(std::move(option));
    };
    const auto toggle = [&](const char *label, bool *value, const char *help, std::function<void()> then = nullptr)
    {
        out.push_back({tr(label), on_off(*value), help != nullptr ? tr(help) : "", [value, then](int)
                       {
                           *value = !*value;
                           if (then)
                               then();
                       }});
    };
    const auto count = [](std::size_t number) { return number == 0 ? std::string() : std::to_string(number); };

    page("set_language", s.language.empty() ? tr("like_console") : language(s.language).name, "help_language",
         SettingsPage::language);
    const int theme = theme_index(s.theme);
    out.push_back({tr("set_colors"), tr(std::string("theme_") + kThemes[theme].code), tr("help_colors"),
                   [&s, theme](int direction)
                   {
                       const int all = static_cast<int>(std::size(kThemes));
                       s.theme = kThemes[(theme + (direction == 0 ? 1 : direction) + all) % all].code;
                   }});
    toggle("set_colorful", &s.colorful, "help_colorful");
    toggle("set_black", &s.pure_black, "help_black");

    const int country = catalog_->country(s.country);
    Option home{tr("set_country"), country >= 0 ? country_name(country) : tr("not_set"), tr("help_country"),
                [this, country](int)
                {
                    screen_ = Screen::welcome;
                    list_ = Scroller{};
                    list_.focus = country >= 0 ? names_.countries.rank[static_cast<std::size_t>(country)] : 0;
                    list_.settle(static_cast<int>(catalog_->countries.size()), 10);
                }};
    home.opens = true;
    out.push_back(std::move(home));
    page("set_side_menu", "", "help_side_menu", SettingsPage::side_menu);
    page("set_hidden", count(state_.hidden.size()), "help_hidden", SettingsPage::hidden_channels);
    page("set_hidden_lists", count(state_.hidden_lists.size()), "help_hidden_lists", SettingsPage::hidden_lists);
    toggle("set_hide_locked", &s.hide_geo, "help_locked", [this] { run_search(); });

    toggle("set_resume", &s.resume_last, "help_resume");
    toggle("set_skip", &s.skip_dead, "help_skip");
    out.push_back({tr("set_up"), tr(s.up_is_next ? "next_channel" : "menu_previous"), tr("help_up"),
                   [&s](int) { s.up_is_next = !s.up_is_next; }});
    toggle("set_clock", &s.clock_on_picture, nullptr);
    out.push_back({tr("set_quality"), tr("up_to", {s.max_height >= 2160 ? "4K" : std::to_string(s.max_height) + "p"}),
                   tr("help_quality"),
                   [&s](int direction) { s.max_height = step_through(kQualitySteps, s.max_height, direction); }});
    toggle("set_volume", &s.level_volume, "help_volume", [this, &s] { player_.set_level_volume(s.level_volume); });
    toggle("set_sounds", &s.interface_sounds, nullptr);

    bool refreshing = false;
    float progress = 0.0f;
    {
        std::lock_guard<std::mutex> lock(delivery_->mutex);
        refreshing = delivery_->refreshing;
        progress = delivery_->progress;
    }
    const std::int64_t hours = std::max<std::int64_t>(0, (console::unix_time() - catalog_->fetched) / 3600);
    const std::string age = hours < 1    ? tr("age_hour")
                            : hours < 48 ? tr("age_hours", {std::to_string(hours)})
                                         : tr("age_days", {std::to_string(hours / 24)});
    out.push_back({refreshing ? tr("updating_percent", {std::to_string(static_cast<int>(progress * 100.0f))})
                              : tr("set_update"),
                   "", tr("help_update", {std::to_string(catalog_->channels.size()), age}),
                   [this](int) { refresh_catalog(); }});
    if (!state_.recents.empty())
        out.push_back({tr("set_clear_recent"), "", "", [this](int)
                       {
                           state_.recents.clear();
                           toast(tr("say_recent_cleared"));
                       }});
    out.push_back({tr("set_version") + " " + kVersion, "", "github.com/roieeedouek/ps5tv", nullptr});
    return out;
}

// ---- the options drawer ----

void App::open_options(Page page)
{
    pages_.clear();
    push_page(page);
    open_drawer(Drawer::options);
}

void App::push_page(Page page)
{
    if (!pages_.empty())
        pages_.back().second = drawer_list_;
    pages_.emplace_back(page, Scroller{});
    drawer_list_ = Scroller{};
}

void App::close_options()
{
    if (drawer_ == Drawer::options)
        open_drawer(Drawer::none);
}

void App::update_drawer(const InputFrame &input)
{
    if (input.is_pressed(Action::menu))
        return close_options();
    if (input.is_pressed(Action::back))
    {
        if (pages_.size() < 2)
            return close_options();
        pages_.pop_back();
        drawer_list_ = pages_.back().second;
        cue(Cue::back);
        return;
    }
    update_options(input, drawer_options(), &drawer_list_);
}

std::string App::drawer_title() const
{
    const Page page = pages_.empty() ? Page::channel : pages_.back().first;
    if (page == Page::confirm)
        return ask_.question;
    if (page == Page::selected)
        return tr("selected", {std::to_string(selected_.size())});
    if (page == Page::list)
        return section_ == Section::search ? tr("nav_search") : list_title();
    if (page == Page::group && list_.focus < static_cast<int>(group_rows_.size()))
        return names_of(names_, section_kind())
            .names[static_cast<std::size_t>(group_rows_[static_cast<std::size_t>(list_.focus)])];
    return tr("menu_options");
}

std::vector<App::Option> App::drawer_options()
{
    if (catalog_ == nullptr || pages_.empty())
        return {};
    switch (pages_.back().first)
    {
    case Page::channel:
        return screen_ == Screen::watch ? watch_options() : channel_options();
    case Page::group:
        return group_options();
    case Page::list:
        return list_options();
    case Page::selected:
        return selected_options();
    case Page::confirm:
        break;
    }
    return {{tr("cancel"), "", "", [this](int) { close_options(); }},
            {tr("yes"), "", "", [this](int)
             {
                 close_options();
                 ask_.act();
             }}};
}

void App::confirm(std::size_t count, const char *question, std::function<void()> act)
{
    if (count <= 20)
    {
        close_options();
        act();
        return;
    }
    ask_.question = tr(question, {std::to_string(count)});
    ask_.act = std::move(act);
    push_page(Page::confirm);
}

std::vector<App::Option> App::channel_options()
{
    std::vector<Option> out;
    const std::vector<int> &list = shown();
    if (showing_groups() || list_.focus >= static_cast<int>(list.size()))
        return out;
    const int channel = list[static_cast<std::size_t>(list_.focus)];
    const Channel &item = catalog_->channels[static_cast<std::size_t>(channel)];
    out.push_back({tr(state_.is_favorite(item.id) ? "menu_unfavorite" : "menu_favorite"), "", "", [this, channel](int)
                   {
                       close_options();
                       toggle_favorite(channel);
                   }});
    if (can_order())
        out.push_back({tr("menu_move"), "", "", [this, channel](int)
                       {
                           close_options();
                           start_move({channel});
                       }});
    out.push_back({tr("menu_select"), "", "", [this, channel](int)
                   {
                       close_options();
                       start_select(channel);
                   }});
    Option whole{tr("menu_list"), "", "", [this](int) { push_page(Page::list); }};
    whole.opens = true;
    out.push_back(std::move(whole));
    const int country = item.country;
    if (list_id() != tv::list_id(Kind::country, catalog_->countries[item.country].code))
        out.push_back({tr("menu_more_from", {country_name(country)}), "", "", [this, country](int)
                       {
                           close_options();
                           positions_[list_key()] = list_;
                           go_to(Section::countries);
                           if (section_ != Section::countries)
                               section_ = Section::countries; // works with that entry hidden, too
                           group_ = country;
                           focus_ = Focus::list;
                           rebuild_list();
                       }});
    out.push_back({tr("menu_random"), "", "", [this](int)
                   {
                       close_options();
                       surprise(shown());
                   }});
    out.push_back({tr("menu_hide"), "", "", [this, channel](int)
                   {
                       close_options();
                       hide({channel});
                   }});
    return out;
}

std::vector<App::Option> App::group_options()
{
    std::vector<Option> out;
    if (!showing_groups() || list_.focus >= static_cast<int>(group_rows_.size()))
        return out;
    const Kind kind = section_kind();
    const int group = group_rows_[static_cast<std::size_t>(list_.focus)];
    out.push_back({tr("list_favorite"), "", "", [this, kind, group](int)
                   {
                       const std::vector<int> all = channels_of(kind, group);
                       confirm(all.size(), "ask_favorite", [this, all] { favor(all, true); });
                   }});
    const bool some = std::any_of(state_.favorites.begin(), state_.favorites.end(),
                                  [&](const std::string &id)
                                  {
                                      const int channel = catalog_->find(id);
                                      return channel >= 0 &&
                                             in_group(catalog_->channels[static_cast<std::size_t>(channel)], kind, group);
                                  });
    if (some)
        out.push_back({tr("list_unfavorite"), "", "", [this, kind, group](int)
                   {
                       const std::vector<int> all = channels_of(kind, group);
                       confirm(static_cast<std::size_t>(any_favorite(all)), "ask_unfavorite",
                               [this, all] { favor(all, false); });
                   }});
    if (kind == Kind::country)
        out.push_back({tr("list_my_country"), "", "", [this, group](int)
                       {
                           close_options();
                           set_country(group);
                       }});
    out.push_back({tr("menu_random"), "", "", [this, kind, group](int)
                   {
                       close_options();
                       surprise(channels_of(kind, group));
                   }});
    out.push_back({tr("list_hide"), "", "", [this, kind, group](int)
                   {
                       close_options();
                       hide_group(kind, group);
                   }});
    return out;
}

std::vector<App::Option> App::list_options()
{
    std::vector<Option> out;
    const std::vector<int> all = shown();
    if (section_ != Section::favorites)
        out.push_back({tr("list_favorite"), "", "",
                       [this, all](int) { confirm(all.size(), "ask_favorite", [this, all] { favor(all, true); }); }});
    if (const int favorites = any_favorite(all); favorites > 0)
        out.push_back({tr("list_unfavorite"), "", "", [this, all, favorites](int)
                       {
                           confirm(static_cast<std::size_t>(favorites), "ask_unfavorite",
                                   [this, all] { favor(all, false); });
                       }});
    if (can_order())
    {
        for (const bool by_country : {false, true})
        {
            if (by_country && section_kind() == Kind::country)
                continue;
            out.push_back({tr(by_country ? "sort_country" : "sort_name"), "", "", [this, by_country](int)
                           {
                               close_options();
                               sort_list(by_country);
                           }});
        }
        if (state_.orders.count(list_id()) != 0)
            out.push_back({tr("sort_reset"), "", "", [this](int)
                           {
                               close_options();
                               reset_order();
                           }});
    }
    if (all.size() > 9)
        out.push_back({tr("do_number"), "", "", [this](int)
                       {
                           close_options();
                           open_number(static_cast<int>(shown().size()), list_.focus, [this](int place)
                                       {
                                           list_.focus = place;
                                           list_.settle(static_cast<int>(shown().size()), 10);
                                       });
                       }});
    if (section_ == Section::recent)
        out.push_back({tr("set_clear_recent"), "", "", [this](int)
                       {
                           close_options();
                           state_.recents.clear();
                           toast(tr("say_recent_cleared"));
                           rebuild_list();
                       }});
    if (groups() != nullptr && group_ >= 0)
    {
        const Kind kind = section_kind();
        const int group = group_;
        if (kind == Kind::country)
            out.push_back({tr("list_my_country"), "", "", [this, group](int)
                           {
                               close_options();
                               set_country(group);
                           }});
        out.push_back({tr("list_hide"), "", "", [this, kind, group](int)
                       {
                           close_options();
                           hide_group(kind, group);
                       }});
    }
    return out;
}

std::vector<App::Option> App::selected_options()
{
    std::vector<Option> out;
    const std::vector<int> all = selected_channels();
    if (!all.empty())
    {
        const int favorites = any_favorite(all);
        if (favorites < static_cast<int>(all.size()))
            out.push_back({tr("menu_favorite"), "", "",
                           [this, all](int) { confirm(all.size(), "ask_favorite", [this, all] { favor(all, true); }); }});
        if (favorites > 0)
            out.push_back({tr("menu_unfavorite"), "", "", [this, all, favorites](int)
                           {
                               confirm(static_cast<std::size_t>(favorites), "ask_unfavorite",
                                       [this, all] { favor(all, false); });
                           }});
        if (can_order())
            out.push_back({tr("menu_move"), "", "", [this, all](int)
                           {
                               close_options();
                               start_move(all);
                           }});
        out.push_back({tr("menu_hide"), "", "",
                       [this, all](int) { confirm(all.size(), "ask_hide", [this, all] { hide(all); }); }});
    }
    if (all.size() < shown().size())
        out.push_back({tr("select_all"), "", "", [this](int)
                       {
                           selected_.insert(shown().begin(), shown().end());
                           close_options();
                       }});
    if (!all.empty())
        out.push_back({tr("select_none"), "", "", [this](int)
                       {
                           selected_.clear();
                           close_options();
                       }});
    out.push_back({tr("select_done"), "", "", [this](int)
                   {
                       close_options();
                       end_mode();
                   }});
    return out;
}

std::vector<App::Option> App::watch_options()
{
    std::vector<Option> out;
    const int channel = current_;
    if (channel < 0)
        return out;
    const std::string id = catalog_->channels[static_cast<std::size_t>(channel)].id;
    out.push_back({tr(state_.is_favorite(id) ? "menu_unfavorite" : "menu_favorite"), "", "",
                   [this, channel](int) { toggle_favorite(channel); }});
    out.push_back({tr("set_shape"), tr(kShapes[static_cast<int>(state_.settings.aspect)]), "", [this](int direction)
                   {
                       const int step = direction == 0 ? 1 : direction;
                       state_.settings.aspect =
                           static_cast<Aspect>((static_cast<int>(state_.settings.aspect) + step + 3) % 3);
                   }});
    if (info_.heights.size() > 1)
    {
        // Automatic, then every height offered.
        std::vector<int> choices = {0};
        choices.insert(choices.end(), info_.heights.begin(), info_.heights.end());
        const auto found = std::find(choices.begin(), choices.end(), quality_);
        const int at = found != choices.end() ? static_cast<int>(found - choices.begin()) : 0;
        const std::string now = quality_ > 0 ? std::to_string(quality_) + "p" : tr("automatic");
        out.push_back({tr("quality"), now, "", [this, choices, at](int direction)
                       {
                           const int count = static_cast<int>(choices.size());
                           const int next = (at + (direction == 0 ? 1 : direction) + count) % count;
                           quality_ = choices[static_cast<std::size_t>(next)];
                           restart_stream();
                       }});
    }
    if (info_.audio_tracks.size() > 1)
    {
        const int count = static_cast<int>(info_.audio_tracks.size());
        const int at = std::clamp(info_.audio_track, 0, count - 1);
        std::string name = info_.audio_tracks[static_cast<std::size_t>(at)];
        // Often only a language code, or nothing.
        for (std::size_t i = 0; i < catalog_->languages.size(); ++i)
        {
            if (catalog_->languages[i].code == name)
                name = names_.languages.names[i];
        }
        out.push_back({tr("audio_track"), name.empty() ? tr("track", {std::to_string(at + 1)}) : name, "",
                       [this, at, count](int direction)
                       {
                           audio_track_ = (at + (direction == 0 ? 1 : direction) + count) % count;
                           restart_stream();
                       }});
    }
    if (info_.sources > 1)
    {
        const int count = info_.sources;
        const int at = info_.source;
        out.push_back({tr("menu_source"), tr("one_of", {std::to_string(at + 1), std::to_string(count)}), "",
                       [this, at, count](int direction)
                       {
                           source_ = (at + (direction == 0 ? 1 : direction) + count) % count;
                           restart_stream();
                       }});
    }
    out.push_back({tr("menu_sleep"),
                   sleep_minutes_ > 0
                       ? tr("sleep_left", {std::to_string(static_cast<int>(std::ceil(sleep_left_ / 60.0f)))})
                       : tr("off"),
                   "", [this](int direction)
                   {
                       sleep_minutes_ = step_through(kSleepSteps, sleep_minutes_, direction);
                       sleep_left_ = static_cast<float>(sleep_minutes_) * 60.0f;
                   }});
    out.push_back({tr("set_volume"), on_off(state_.settings.level_volume), "", [this](int)
                   {
                       state_.settings.level_volume = !state_.settings.level_volume;
                       player_.set_level_volume(state_.settings.level_volume);
                   }});
    out.push_back({tr("set_clock"), on_off(state_.settings.clock_on_picture), "",
                   [this](int) { state_.settings.clock_on_picture = !state_.settings.clock_on_picture; }});
    if (zap_list_.size() > 1)
    {
        out.push_back({tr("do_number"), "", "", [this](int)
                       {
                           close_options();
                           const auto found = std::find(zap_list_.begin(), zap_list_.end(), current_);
                           const int at = found != zap_list_.end() ? static_cast<int>(found - zap_list_.begin()) : 0;
                           open_number(static_cast<int>(zap_list_.size()), at,
                                       [this](int place) { tune(zap_list_[static_cast<std::size_t>(place)], 0, false); });
                       }});
        out.push_back({tr("menu_random"), "", "", [this](int)
                       {
                           close_options();
                           const std::vector<int> from = zap_list_;
                           surprise(from);
                       }});
    }
    out.push_back({tr("menu_reload"), "", "", [this](int)
                   {
                       close_options();
                       restart_stream();
                   }});
    out.push_back({tr("menu_hide"), "", "", [this, channel](int)
                   {
                       close_options();
                       zap(1);
                       hide({channel});
                   }});
    return out;
}

} // namespace tv
