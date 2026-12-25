// PS5Tv - The interface: state, input and playback decisions (drawing is in app_draw.cpp).
// SPDX-License-Identifier: GPL-3.0-or-later

#include "tv/app.hpp"

#include "core/save_file.hpp"
#include "platform/ps5/system.hpp"
#include "tv/console.hpp"
#include "tv/keys.hpp"

#include <algorithm>
#include <cmath>
#include <mutex>

namespace tv
{

using hui::Action;
using hui::Direction;
using hui::InputFrame;
using hui::audio::Cue;

namespace
{

constexpr std::int64_t kRefreshAfter = 12 * 3600;
constexpr int kPage = 9;
constexpr float kSkipAfter = 3.5f;
constexpr int kMaxSkips = 8;
const int kSleepSteps[] = {0, 15, 30, 45, 60, 90, 120};
const int kQualitySteps[] = {480, 720, 1080, 2160};

const char *on_off(bool on)
{
    return on ? "On" : "Off";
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

// What the background thread hands over.
struct App::Delivery
{
    std::mutex mutex;
    std::shared_ptr<const Catalog> catalog;
    std::string note;
    bool refreshing = false;
    float progress = 0.0f;
};

// ---- Scroller ----

void App::Scroller::clamp(int count)
{
    focus = std::clamp(focus, 0, std::max(0, count - 1));
}

bool App::Scroller::move(int delta, int count, bool wrap)
{
    if (count <= 0)
        return false;
    int target = focus + delta;
    if (wrap && (target < 0 || target >= count) && (delta == 1 || delta == -1))
        target = (target + count) % count;
    target = std::clamp(target, 0, count - 1);
    const bool moved = target != focus;
    focus = target;
    return moved;
}

void App::Scroller::follow(int count, int visible, float dt)
{
    const float last = static_cast<float>(std::max(0, count - visible));
    // Keep two rows in view beyond the focus, where there are any.
    float target = top;
    const float row = static_cast<float>(focus);
    target = std::min(target, row - 2.0f);
    target = std::max(target, row + 3.0f - static_cast<float>(visible));
    target = std::clamp(target, 0.0f, last);
    const float distance = target - top;
    if (std::fabs(distance) > static_cast<float>(visible) * 2.0f || std::fabs(distance) < 0.004f)
        top = target;
    else
        top += distance * std::min(1.0f, dt * 18.0f);
}

void App::Scroller::settle(int count, int visible)
{
    top = std::clamp(static_cast<float>(focus) - static_cast<float>(visible / 2), 0.0f,
                     static_cast<float>(std::max(0, count - visible)));
}

// ---- data ----

App::App(const hui::ui::Fonts &fonts, Player &player, VideoView &video, Background &background, Paths paths)
    : fonts_(fonts), player_(player), video_(video), background_(background), paths_(std::move(paths)),
      delivery_(std::make_shared<Delivery>())
{
    std::string text;
    if (hui::save::read_file(paths_.data + "/state.json", &text) && !parse_state(text, &state_))
        hui::sys::log("[TV] the saved state is damaged; starting fresh");
    player_.set_level_volume(state_.settings.level_volume);
    if (!state_.settings.welcomed)
        screen_ = Screen::welcome;
    nav_.focus = static_cast<int>(section_);

    const std::shared_ptr<Delivery> delivery = delivery_;
    const Paths where = paths_;
    background_.post(
        [delivery, where]
        {
            // The saved download when it is good, the list built in otherwise.
            Catalog best;
            for (const std::string &path : {where.data + "/catalog.json", where.bundled_catalog})
            {
                std::string data;
                std::string error;
                Catalog catalog;
                if (!hui::save::read_file(path, &data, 32u << 20) || !parse_catalog(data, &catalog, &error))
                    continue;
                if (catalog.fetched > best.fetched || best.channels.empty())
                    best = std::move(catalog);
            }
            hui::sys::log("[TV] channel list: %d channels", static_cast<int>(best.channels.size()));
            std::lock_guard<std::mutex> lock(delivery->mutex);
            delivery->catalog = std::make_shared<const Catalog>(std::move(best));
        });
}

void App::take_catalog()
{
    std::shared_ptr<const Catalog> fresh;
    std::string note;
    {
        std::lock_guard<std::mutex> lock(delivery_->mutex);
        fresh.swap(delivery_->catalog);
        note.swap(delivery_->note);
    }
    if (!note.empty())
        toast(note);
    if (fresh == nullptr)
        return;
    const bool first = catalog_ == nullptr;
    // Everything on screen refers to channels by index: carry it over by id.
    const auto id_of = [&](int channel)
    { return catalog_ != nullptr && channel >= 0 ? catalog_->channels[static_cast<std::size_t>(channel)].id : ""; };
    const std::string current = id_of(current_);
    const std::string previous = id_of(previous_);
    std::vector<std::string> zap_ids;
    for (const int channel : zap_list_)
        zap_ids.push_back(id_of(channel));
    const std::vector<Group> *old_groups = groups();
    const std::string group_code =
        old_groups != nullptr && group_ >= 0 ? (*old_groups)[static_cast<std::size_t>(group_)].code : "";

    catalog_ = fresh;
    current_ = catalog_->find(current);
    previous_ = catalog_->find(previous);
    zap_list_.clear();
    for (const std::string &id : zap_ids)
    {
        if (const int channel = catalog_->find(id); channel >= 0)
            zap_list_.push_back(channel);
    }
    group_ = -1;
    if (const std::vector<Group> *now = groups(); now != nullptr && !group_code.empty())
    {
        for (std::size_t i = 0; i < now->size(); ++i)
        {
            if ((*now)[i].code == group_code)
                group_ = static_cast<int>(i);
        }
    }
    rebuild_list();
    run_search();
    if (first)
    {
        const int last = catalog_->find(state_.last_channel);
        if (screen_ != Screen::welcome && state_.settings.resume_last && last >= 0)
        {
            const Channel &channel = catalog_->channels[static_cast<std::size_t>(last)];
            section_ = state_.is_favorite(channel.id) ? Section::favorites : Section::country;
            if (section_ == Section::country &&
                catalog_->countries[channel.country].code != state_.settings.country)
                section_ = Section::all;
            nav_.focus = static_cast<int>(section_);
            rebuild_list();
            adopt_list(channels_);
            tune(last, 0, false);
            screen_ = Screen::watch;
        }
        if (console::unix_time() - catalog_->fetched > kRefreshAfter)
            refresh_catalog();
    }
}

void App::refresh_catalog()
{
    {
        std::lock_guard<std::mutex> lock(delivery_->mutex);
        if (delivery_->refreshing)
            return;
        delivery_->refreshing = true;
        delivery_->progress = 0.0f;
    }
    const std::shared_ptr<Delivery> delivery = delivery_;
    const std::string path = paths_.data + "/catalog.json";
    // A thread of its own: saving favourites must not wait for a slow site.
    const bool started = start_detached(
        [delivery, path]
        {
            Catalog catalog;
            std::string error;
            const bool good = fetch_catalog(
                console::unix_time(), {},
                [&](float amount)
                {
                    std::lock_guard<std::mutex> lock(delivery->mutex);
                    delivery->progress = amount;
                },
                &catalog, &error);
            const std::size_t count = catalog.channels.size();
            hui::sys::log("[TV] list refresh %s: %d channels %s", good ? "ok" : "failed", static_cast<int>(count),
                          error.c_str());
            if (good)
                hui::save::write_atomic(path, write_catalog(catalog));
            std::lock_guard<std::mutex> lock(delivery->mutex);
            delivery->refreshing = false;
            if (good)
                delivery->catalog = std::make_shared<const Catalog>(std::move(catalog));
            delivery->note = good ? "Channel list updated: " + std::to_string(count) + " channels"
                                  : "Couldn't update the channel list. Using the saved one.";
        });
    if (!started)
    {
        std::lock_guard<std::mutex> lock(delivery_->mutex);
        delivery_->refreshing = false;
    }
}

void App::save()
{
    save_wanted_ = true;
    save_wait_ = 1.0f;
}

bool App::listed(int channel) const
{
    const Channel &item = catalog_->channels[static_cast<std::size_t>(channel)];
    return state_.hidden.count(item.id) == 0 && !(state_.settings.hide_geo && item.geo_blocked);
}

std::vector<int> App::all_channels(const std::function<bool(const Channel &)> &keep) const
{
    std::vector<int> out;
    for (int i = 0; i < static_cast<int>(catalog_->channels.size()); ++i)
    {
        if (keep(catalog_->channels[static_cast<std::size_t>(i)]) && listed(i))
            out.push_back(i);
    }
    return out;
}

const std::vector<Group> *App::groups() const
{
    if (catalog_ == nullptr)
        return nullptr;
    switch (section_)
    {
    case Section::categories:
        return &catalog_->categories;
    case Section::countries:
        return &catalog_->countries;
    case Section::languages:
        return &catalog_->languages;
    default:
        return nullptr;
    }
}

bool App::showing_groups() const
{
    return groups() != nullptr && group_ < 0;
}

int App::list_count() const
{
    return static_cast<int>(showing_groups() ? group_rows_.size() : channels_.size());
}

std::string App::list_key() const
{
    return std::to_string(static_cast<int>(section_)) + "/" + std::to_string(group_);
}

std::string App::list_title() const
{
    switch (section_)
    {
    case Section::favorites:
        return "Favorites";
    case Section::recent:
        return "Recently watched";
    case Section::country:
    {
        const int country = catalog_ != nullptr ? catalog_->country(state_.settings.country) : -1;
        return country >= 0 ? catalog_->countries[static_cast<std::size_t>(country)].name : "My country";
    }
    case Section::all:
        return "All channels";
    case Section::search:
        return "Search";
    case Section::settings:
        return "Settings";
    default:
        break;
    }
    if (const std::vector<Group> *source = groups(); source != nullptr && group_ >= 0)
        return (*source)[static_cast<std::size_t>(group_)].name;
    return section_ == Section::categories ? "Categories" : section_ == Section::countries ? "Countries" : "Languages";
}

void App::rebuild_list()
{
    channels_.clear();
    group_rows_.clear();
    if (catalog_ == nullptr)
        return;
    const auto by_ids = [&](const std::vector<std::string> &ids)
    {
        for (const std::string &id : ids)
        {
            if (const int channel = catalog_->find(id); channel >= 0)
                channels_.push_back(channel);
        }
    };
    if (section_ == Section::favorites)
        by_ids(state_.favorites);
    else if (section_ == Section::recent)
        by_ids(state_.recents);
    else if (section_ == Section::country)
    {
        const int country = catalog_->country(state_.settings.country);
        channels_ = all_channels([&](const Channel &channel) { return channel.country == country; });
    }
    else if (section_ == Section::all)
        channels_ = all_channels([](const Channel &) { return true; });
    else if (const std::vector<Group> *source = groups(); source != nullptr)
    {
        if (group_ < 0)
        {
            for (int i = 0; i < static_cast<int>(source->size()); ++i)
            {
                if ((*source)[static_cast<std::size_t>(i)].count > 0)
                    group_rows_.push_back(i);
            }
        }
        else if (section_ == Section::categories)
            channels_ = all_channels([&](const Channel &channel) { return (channel.categories >> group_ & 1u) != 0; });
        else if (section_ == Section::countries)
            channels_ = all_channels([&](const Channel &channel) { return channel.country == group_; });
        else
            channels_ = all_channels(
                [&](const Channel &channel)
                {
                    return std::find(channel.languages.begin(), channel.languages.end(), group_) !=
                           channel.languages.end();
                });
    }
    const auto known = positions_.find(list_key());
    list_ = known != positions_.end() ? known->second : Scroller{};
    list_.clamp(list_count());
}

std::string App::meta(const Channel &channel) const
{
    std::string out = catalog_->countries[channel.country].name;
    const std::string categories = catalog_->category_names(channel);
    if (!categories.empty())
        out += "  \xC2\xB7  " + categories;
    return out;
}

void App::run_search()
{
    results_.clear();
    if (catalog_ == nullptr)
        return;
    for (const int channel : search(*catalog_, query_))
    {
        if (listed(channel))
            results_.push_back(channel);
    }
}

// ---- playing ----

void App::adopt_list(const std::vector<int> &channels)
{
    zap_list_ = channels;
}

void App::tune(int channel, int direction, bool settle)
{
    if (catalog_ == nullptr || channel < 0 || channel >= static_cast<int>(catalog_->channels.size()))
        return;
    if (channel != current_)
    {
        // The channel being left, unless it was only passed through.
        if (current_ >= 0 && (counted_ || watched_for_ > 2.0f))
            previous_ = current_;
        current_ = channel;
        const auto good = good_source_.find(catalog_->channels[static_cast<std::size_t>(channel)].id);
        source_ = good != good_source_.end() ? good->second : 0;
        audio_track_ = -1;
        quality_ = 0;
    }
    zap_direction_ = direction;
    if (direction == 0)
        skips_ = 0;
    counted_ = false;
    watched_for_ = failed_for_ = 0.0f;
    asleep_ = false;
    show_banner();
    // While the viewer flicks through channels, only the last one is opened.
    if (settle)
        tune_wait_ = 0.35f;
    else
        start_playing();
}

void App::start_playing()
{
    tune_wait_ = -1.0f;
    const Channel &channel = catalog_->channels[static_cast<std::size_t>(current_)];
    PlayRequest request;
    request.urls = channel.urls;
    request.first_source = source_;
    request.max_height = quality_ > 0 ? quality_ : state_.settings.max_height;
    request.fixed_quality = quality_ > 0;
    request.audio_track = audio_track_;
    hui::sys::log("[TV] tune %s \"%s\" source %d", channel.id.c_str(), channel.name.c_str(), source_);
    video_.clear();
    player_.play(request);
    info_ = player_.info();
}

// The same channel again, after a choice in its options.
void App::restart_stream()
{
    if (current_ < 0)
        return;
    failed_for_ = 0.0f;
    zap_direction_ = 0;
    start_playing();
}

void App::zap(int direction)
{
    if (zap_list_.empty())
        return;
    const int count = static_cast<int>(zap_list_.size());
    const auto found = std::find(zap_list_.begin(), zap_list_.end(), current_);
    int at = found != zap_list_.end() ? static_cast<int>(found - zap_list_.begin()) : (direction > 0 ? -1 : count);
    const std::int64_t now = console::unix_time();
    for (int tries = 0; tries < count; ++tries)
    {
        at = (at + direction + count) % count;
        const int channel = zap_list_[static_cast<std::size_t>(at)];
        const std::string &id = catalog_->channels[static_cast<std::size_t>(channel)].id;
        if (state_.hidden.count(id) != 0 || (state_.settings.skip_dead && state_.recently_failed(id, now)))
            continue;
        tune(channel, direction, true);
        return;
    }
    toast("No other channel in this list is playing");
}

void App::follow_player(std::int64_t now_us, float dt)
{
    if (tune_wait_ >= 0.0f)
    {
        tune_wait_ -= dt;
        if (tune_wait_ < 0.0f)
            start_playing();
    }
    if (AVFrame *frame = player_.next_frame(now_us); frame != nullptr)
    {
        if (tune_wait_ < 0.0f)
            video_.show(frame);
        Player::free_frame(frame);
    }
    if (current_ < 0 || tune_wait_ >= 0.0f)
        return;
    const PlayState before = info_.state;
    info_ = player_.info();
    const std::string &id = catalog_->channels[static_cast<std::size_t>(current_)].id;
    if (info_.state == PlayState::playing)
    {
        if (before != PlayState::playing && watched_for_ == 0.0f)
        {
            state_.failed.erase(id);
            state_.last_channel = id;
            good_source_[id] = info_.source;
            skips_ = 0;
            show_banner(4.0f);
            save();
        }
        watched_for_ += dt;
        if (!counted_ && watched_for_ > 8.0f)
        {
            counted_ = true;
            state_.watched(id);
            save();
            if (section_ == Section::recent)
                rebuild_list();
        }
    }
    if (info_.state != PlayState::failed)
        return;
    if (before != PlayState::failed)
    {
        video_.clear();
        state_.failed[id] = console::unix_time();
        save();
        cue(Cue::error);
    }
    failed_for_ += dt;
    const bool move_on = state_.settings.skip_dead && zap_direction_ != 0 && screen_ == Screen::watch &&
                         drawer_ == Drawer::none && skips_ < kMaxSkips;
    if (move_on && failed_for_ > kSkipAfter)
    {
        ++skips_;
        zap(zap_direction_);
    }
}

void App::toggle_favorite(int channel)
{
    if (channel < 0)
        return;
    const Channel &item = catalog_->channels[static_cast<std::size_t>(channel)];
    const bool now = state_.toggle_favorite(item.id);
    cue(now ? Cue::favorite_on : Cue::favorite_off);
    toast(now ? item.name + " added to Favorites" : item.name + " removed from Favorites");
    save();
    if (section_ == Section::favorites)
    {
        positions_[list_key()] = list_;
        rebuild_list();
    }
}

void App::change_volume(int direction)
{
    muted_ = false;
    state_.settings.volume =
        std::clamp(std::round(state_.settings.volume * 20.0f + static_cast<float>(direction)) / 20.0f, 0.0f, 1.0f);
    volume_left_ = 2.0f;
    save();
}

void App::hide_channel(int channel)
{
    if (channel < 0)
        return;
    const Channel &item = catalog_->channels[static_cast<std::size_t>(channel)];
    state_.hidden.insert(item.id);
    toast(item.name + " is hidden. Settings can bring it back.");
    save();
    positions_[list_key()] = list_;
    rebuild_list();
    run_search();
    zap_list_.erase(std::remove(zap_list_.begin(), zap_list_.end(), channel), zap_list_.end());
}

// ---- small helpers ----

void App::cue(Cue sound)
{
    if (state_.settings.interface_sounds && cues_.size() < 4)
        cues_.push_back(sound);
}

std::vector<Cue> App::take_cues()
{
    std::vector<Cue> out;
    out.swap(cues_);
    return out;
}

void App::toast(std::string text)
{
    toast_ = std::move(text);
    toast_left_ = 3.5f;
}

void App::show_banner(float seconds)
{
    banner_left_ = std::max(banner_left_, seconds);
}

// ---- update ----

void App::update(const InputFrame &input, float dt, std::int64_t now_us)
{
    time_ += dt;
    toast_left_ = std::max(0.0f, toast_left_ - dt);
    volume_left_ = std::max(0.0f, volume_left_ - dt);
    take_catalog();
    if (sleep_minutes_ > 0)
    {
        const float before = sleep_left_;
        sleep_left_ -= dt;
        if (before > 60.0f && sleep_left_ <= 60.0f)
            toast("The TV turns off in a minute. Press any button to stay.");
        if (sleep_left_ < 60.0f && input.pressed != 0)
        {
            sleep_left_ = static_cast<float>(sleep_minutes_) * 60.0f;
            toast("Sleep timer restarted");
        }
        if (sleep_left_ <= 0.0f)
        {
            sleep_minutes_ = 0;
            asleep_ = true;
            player_.stop();
            video_.clear();
            info_ = PlayInfo{};
        }
    }

    if (asleep_)
    {
        if (input.pressed != 0 && current_ >= 0)
            tune(current_, 0, false);
        asleep_ = asleep_ && input.pressed == 0;
    }
    else if (catalog_ != nullptr)
    {
        if (screen_ == Screen::welcome)
            update_welcome(input);
        else if (screen_ == Screen::guide)
            update_guide(input);
        else
            update_watch(input);
    }
    if (!asleep_)
        follow_player(now_us, dt);

    nav_.follow(static_cast<int>(Section::count), 12, dt);
    list_.follow(screen_ == Screen::welcome ? static_cast<int>(catalog_ != nullptr ? catalog_->countries.size() : 0)
                 : section_ == Section::settings ? static_cast<int>(settings_options().size())
                 : section_ == Section::search   ? static_cast<int>(results_.size())
                                                 : list_count(),
                 10, dt);
    drawer_list_.follow(
        drawer_ == Drawer::channels ? static_cast<int>(zap_list_.size()) : static_cast<int>(channel_options().size()), 10,
        dt);
    const auto glide = [&](float *amount, bool open)
    { *amount += ((open ? 1.0f : 0.0f) - *amount) * std::min(1.0f, dt * 14.0f); };
    glide(&drawer_amount_, drawer_ != Drawer::none);
    if (drawer_ != Drawer::none)
        drawer_shown_ = drawer_;
    banner_left_ = std::max(0.0f, banner_left_ - dt);
    const bool trouble = info_.state != PlayState::playing;
    glide(&banner_amount_, (banner_left_ > 0.0f || trouble) && drawer_ == Drawer::none);

    tick_wait_ -= dt;
    if (tick_wait_ <= 0.0f)
    {
        tick_wait_ = 5.0f;
        console::local_time(&hour_, &minute_);
        if (playing())
            console::tick_video();
    }
    save_wait_ -= dt;
    if (save_wanted_ && save_wait_ <= 0.0f)
    {
        save_wanted_ = false;
        background_.post(
            [path = paths_.data + "/state.json", text = write_state(state_)]
            {
                const std::string error = hui::save::write_atomic(path, text);
                if (!error.empty())
                    hui::sys::log("[TV] saving failed: %s", error.c_str());
            });
    }
}

// The first row starting with another letter.
int App::next_letter(int direction) const
{
    const int count = list_count();
    const auto letter = [&](int row) -> std::string_view
    {
        const auto at = static_cast<std::size_t>(row);
        const std::string &key = showing_groups()
                                     ? (*groups())[static_cast<std::size_t>(group_rows_[at])].key
                                     : catalog_->channels[static_cast<std::size_t>(channels_[at])].key;
        const char first = key.empty() ? ' ' : key[0];
        // Digits and symbols count as one letter.
        return first >= 'a' && first <= 'z' ? std::string_view(key).substr(0, 1) : std::string_view("#");
    };
    int at = list_.focus;
    if (count == 0)
        return 0;
    if (direction > 0)
    {
        while (at < count - 1 && letter(at) == letter(list_.focus))
            ++at;
        return at;
    }
    // Back to the start of this letter, or of the one before it.
    if (at > 0 && letter(at - 1) != letter(at))
        --at;
    while (at > 0 && letter(at - 1) == letter(at))
        --at;
    return at;
}

bool App::scroll_list(const InputFrame &input, Scroller *scroller, int count, int page, bool wrap)
{
    int delta = 0;
    if (input.nav == Direction::up)
        delta = -1;
    else if (input.nav == Direction::down)
        delta = 1;
    else if (input.is_pressed(Action::page_prev))
        delta = -page;
    else if (input.is_pressed(Action::page_next))
        delta = page;
    if (delta == 0)
        return false;
    // Holding a direction stops at the end; a fresh press goes round.
    if (scroller->move(delta, count, wrap && !input.nav_repeat))
        cue(Cue::focus);
    return true;
}

void App::update_welcome(const InputFrame &input)
{
    const int count = static_cast<int>(catalog_->countries.size());
    list_.clamp(count);
    scroll_list(input, &list_, count, kPage, true);
    const bool chosen = input.is_pressed(Action::confirm);
    if (!chosen && !input.is_pressed(Action::back))
        return;
    if (chosen)
        state_.settings.country = catalog_->countries[static_cast<std::size_t>(list_.focus)].code;
    state_.settings.welcomed = true;
    save();
    cue(Cue::welcome);
    screen_ = Screen::guide;
    section_ = chosen ? Section::country : Section::all;
    nav_.focus = static_cast<int>(section_);
    focus_ = Focus::list;
    rebuild_list();
}

void App::open_section(Section section)
{
    positions_[list_key()] = list_;
    section_ = section;
    group_ = -1;
    rebuild_list();
}

void App::leave_group()
{
    positions_[list_key()] = list_;
    group_ = -1;
    rebuild_list();
    cue(Cue::back);
}

void App::update_guide(const InputFrame &input)
{
    if (drawer_ == Drawer::options)
    {
        if (input.is_pressed(Action::back) || input.is_pressed(Action::menu))
            open_drawer(Drawer::none);
        else
            update_options(input, channel_options(), &drawer_list_);
        return;
    }
    if (input.is_pressed(Action::touch) && current_ >= 0)
    {
        screen_ = Screen::watch;
        show_banner();
        cue(Cue::open);
        return;
    }
    if (focus_ == Focus::keys)
    {
        update_keys(input);
        return;
    }
    if (focus_ == Focus::nav)
    {
        if (scroll_list(input, &nav_, static_cast<int>(Section::count), 3, true))
        {
            open_section(static_cast<Section>(nav_.focus));
            return;
        }
        if (input.nav == Direction::right || input.is_pressed(Action::confirm))
        {
            if (section_ == Section::search)
                focus_ = Focus::keys;
            else if (section_ == Section::settings || list_count() > 0)
                focus_ = Focus::list;
            cue(Cue::tab);
        }
        else if (input.is_pressed(Action::back) && current_ >= 0)
        {
            screen_ = Screen::watch;
            show_banner();
            cue(Cue::open);
        }
        return;
    }

    const bool back = input.is_pressed(Action::back) || input.nav == Direction::left;
    if (section_ == Section::settings)
    {
        if (input.is_pressed(Action::back))
        {
            focus_ = Focus::nav;
            cue(Cue::back);
            return;
        }
        update_options(input, settings_options(), &list_);
        return;
    }
    if (section_ == Section::search)
    {
        if (back)
        {
            focus_ = Focus::keys;
            cue(Cue::back);
            return;
        }
    }
    else if (back)
    {
        if (group_ >= 0 && groups() != nullptr)
            leave_group();
        else
        {
            focus_ = Focus::nav;
            cue(Cue::back);
        }
        return;
    }

    const std::vector<int> &shown = section_ == Section::search ? results_ : channels_;
    const int count = showing_groups() ? static_cast<int>(group_rows_.size()) : static_cast<int>(shown.size());
    list_.clamp(count);
    if (count == 0)
    {
        focus_ = section_ == Section::search ? Focus::keys : Focus::nav;
        return;
    }
    if (scroll_list(input, &list_, count, kPage, true))
        return;
    const bool lettered = section_ != Section::favorites && section_ != Section::recent && section_ != Section::search;
    if (lettered && (input.is_pressed(Action::jump_prev) || input.is_pressed(Action::jump_next)))
    {
        list_.focus = next_letter(input.is_pressed(Action::jump_next) ? 1 : -1);
        cue(Cue::tab);
        return;
    }
    if (showing_groups())
    {
        if (input.is_pressed(Action::confirm) || input.nav == Direction::right)
        {
            const int group = group_rows_[static_cast<std::size_t>(list_.focus)];
            positions_[list_key()] = list_;
            group_ = group;
            rebuild_list();
            cue(Cue::open);
        }
        return;
    }
    const int channel = shown[static_cast<std::size_t>(list_.focus)];
    if (input.is_pressed(Action::confirm))
    {
        adopt_list(shown);
        // A second press on the channel that is on goes to full screen without a reload.
        if (channel != current_ || info_.state == PlayState::failed)
            tune(channel, 0, false);
        screen_ = Screen::watch;
        show_banner();
        cue(Cue::launch);
    }
    else if (input.is_pressed(Action::west))
    {
        adopt_list(shown);
        tune(channel, 0, false);
        cue(Cue::select);
    }
    else if (input.is_pressed(Action::north))
        toggle_favorite(channel);
    else if (input.is_pressed(Action::menu))
        open_drawer(Drawer::options);
}

void App::update_keys(const InputFrame &input)
{
    const auto type = [&](const std::string &text)
    {
        if (query_.size() < 40)
            query_ += text;
        list_ = Scroller{};
        run_search();
        cue(Cue::type);
    };
    const auto erase = [&]
    {
        if (query_.empty())
            return;
        query_.pop_back();
        list_ = Scroller{};
        run_search();
        cue(Cue::erase);
    };
    if (input.is_pressed(Action::back))
    {
        focus_ = Focus::nav;
        cue(Cue::back);
        return;
    }
    if (input.is_pressed(Action::west))
        return erase();
    if (input.is_pressed(Action::north))
        return type(" ");
    if (input.is_pressed(Action::confirm))
    {
        const std::string &label = keys::kLabels[key_];
        if (key_ == keys::kSpace)
            type(" ");
        else if (key_ == keys::kErase)
            erase();
        else if (key_ == keys::kClear)
        {
            query_.clear();
            run_search();
            cue(Cue::erase);
        }
        else
            type(label);
        return;
    }
    const int row = key_ / keys::kColumns;
    const int column = key_ % keys::kColumns;
    int target = key_;
    if (input.nav == Direction::left && column == 0)
    {
        focus_ = Focus::nav;
        cue(Cue::back);
        return;
    }
    if (input.nav == Direction::right && (column == keys::kColumns - 1 || key_ == keys::kCount - 1))
    {
        if (!results_.empty())
        {
            focus_ = Focus::list;
            list_.clamp(static_cast<int>(results_.size()));
            cue(Cue::tab);
        }
        return;
    }
    if (input.nav == Direction::left)
        target = key_ - 1;
    else if (input.nav == Direction::right)
        target = key_ + 1;
    else if (input.nav == Direction::up)
        target = row > 0 ? key_ - keys::kColumns : key_;
    else if (input.nav == Direction::down)
        target = row < keys::kRows - 1 ? std::min(key_ + keys::kColumns, keys::kCount - 1) : key_;
    if (target != key_)
        cue(Cue::tick);
    key_ = target;
}

void App::open_drawer(Drawer drawer)
{
    cue(drawer == Drawer::none ? Cue::modal_close : Cue::modal_open);
    drawer_ = drawer;
    drawer_list_ = Scroller{};
    if (drawer != Drawer::channels)
        return;
    const auto found = std::find(zap_list_.begin(), zap_list_.end(), current_);
    if (found != zap_list_.end())
        drawer_list_.focus = static_cast<int>(found - zap_list_.begin());
    drawer_list_.settle(static_cast<int>(zap_list_.size()), 10);
}

void App::update_watch(const InputFrame &input)
{
    if (input.is_pressed(Action::jump_prev) || input.is_pressed(Action::jump_next))
    {
        change_volume(input.is_pressed(Action::jump_next) ? 1 : -1);
        return;
    }
    if (input.is_pressed(Action::l3))
    {
        muted_ = !muted_;
        volume_left_ = 2.0f;
        return;
    }
    if (drawer_ == Drawer::options)
    {
        if (input.is_pressed(Action::back) || input.is_pressed(Action::menu))
            open_drawer(Drawer::none);
        else
            update_options(input, channel_options(), &drawer_list_);
        return;
    }
    if (drawer_ == Drawer::channels)
    {
        const int count = static_cast<int>(zap_list_.size());
        if (input.is_pressed(Action::back) || input.nav == Direction::right || count == 0)
            open_drawer(Drawer::none);
        else if (input.nav == Direction::left)
        {
            drawer_ = Drawer::none;
            screen_ = Screen::guide;
            focus_ = section_ == Section::search ? Focus::keys : Focus::list;
            cue(Cue::back);
        }
        else if (scroll_list(input, &drawer_list_, count, kPage, true))
            return;
        else if (input.is_pressed(Action::north))
            toggle_favorite(zap_list_[static_cast<std::size_t>(drawer_list_.focus)]);
        else if (input.is_pressed(Action::confirm))
        {
            const int channel = zap_list_[static_cast<std::size_t>(drawer_list_.focus)];
            if (channel != current_ || info_.state == PlayState::failed)
                tune(channel, 0, false);
            open_drawer(Drawer::none);
        }
        return;
    }
    if (input.is_pressed(Action::back))
    {
        screen_ = Screen::guide;
        // Back in the list, on the channel being watched.
        const std::vector<int> &shown = section_ == Section::search ? results_ : channels_;
        const auto found = std::find(shown.begin(), shown.end(), current_);
        if (found != shown.end() && !showing_groups())
        {
            list_.focus = static_cast<int>(found - shown.begin());
            list_.settle(static_cast<int>(shown.size()), 10);
            focus_ = Focus::list;
        }
        cue(Cue::back);
        return;
    }
    if (input.is_pressed(Action::menu) || input.nav == Direction::right)
        open_drawer(Drawer::options);
    else if (input.nav == Direction::left)
        open_drawer(Drawer::channels);
    else if (input.nav == Direction::up || input.is_pressed(Action::page_next))
        zap(1);
    else if (input.nav == Direction::down || input.is_pressed(Action::page_prev))
        zap(-1);
    else if (input.is_pressed(Action::north))
    {
        toggle_favorite(current_);
        show_banner(3.0f);
    }
    else if (input.is_pressed(Action::west) && previous_ >= 0)
        tune(previous_, 0, false);
    else if (input.is_pressed(Action::r3))
    {
        state_.settings.aspect = static_cast<Aspect>((static_cast<int>(state_.settings.aspect) + 1) % 3);
        const char *const names[] = {"Original picture", "Zoomed to fill", "Stretched to fill"};
        toast(names[static_cast<int>(state_.settings.aspect)]);
        save();
    }
    else if (input.is_pressed(Action::confirm))
    {
        if (info_.state == PlayState::failed)
            restart_stream();
        else if (banner_left_ > 0.0f)
            banner_left_ = 0.0f;
        else
            show_banner(8.0f);
    }
}

void App::update_options(const InputFrame &input, std::vector<Option> options, Scroller *scroller)
{
    const int count = static_cast<int>(options.size());
    scroller->clamp(count);
    if (count == 0 || scroll_list(input, scroller, count, kPage, true))
        return;
    int direction = 2;
    if (input.is_pressed(Action::confirm))
        direction = 0;
    else if (input.nav == Direction::left)
        direction = -1;
    else if (input.nav == Direction::right)
        direction = 1;
    const Option &option = options[static_cast<std::size_t>(scroller->focus)];
    // Rows without a value are buttons: only Cross presses them.
    if (direction == 2 || (direction != 0 && option.value.empty()))
        return;
    cue(option.value.empty() ? Cue::select : Cue::toggle);
    option.change(direction);
    save();
}

std::vector<App::Option> App::settings_options()
{
    std::vector<Option> out;
    if (catalog_ == nullptr)
        return out;
    Settings &s = state_.settings;
    const int country = catalog_->country(s.country);
    out.push_back({"My country", country >= 0 ? catalog_->countries[static_cast<std::size_t>(country)].name : "Not set",
                   "The list at the top of the guide.", [this, country](int direction)
                   {
                       if (direction == 0)
                       {
                           screen_ = Screen::welcome;
                           list_ = Scroller{};
                           list_.focus = std::max(0, country);
                           list_.settle(static_cast<int>(catalog_->countries.size()), 10);
                           return;
                       }
                       const int count = static_cast<int>(catalog_->countries.size());
                       const int next = (country + direction + count) % count;
                       state_.settings.country = catalog_->countries[static_cast<std::size_t>(next)].code;
                   }});
    out.push_back({"Picture quality", s.max_height >= 2160 ? "Up to 4K" : "Up to " + std::to_string(s.max_height) + "p",
                   "Lower it if channels keep stopping. The app also lowers it by itself on a slow connection.",
                   [&s](int direction) { s.max_height = step_through(kQualitySteps, s.max_height, direction); }});
    out.push_back({"Start with the last channel", on_off(s.resume_last), "Opening the app goes straight to TV.",
                   [&s](int) { s.resume_last = !s.resume_last; }});
    out.push_back({"Skip channels that don't play", on_off(s.skip_dead),
                   "Changing channel moves past the ones that are off the air.", [&s](int) { s.skip_dead = !s.skip_dead; }});
    out.push_back({"Hide region-locked channels", on_off(s.hide_geo),
                   "Leaves out channels marked as limited to their own country.", [this, &s](int)
                   {
                       s.hide_geo = !s.hide_geo;
                       run_search();
                   }});
    out.push_back({"Even out volume", on_off(s.level_volume), "Brings loud and quiet channels to the same level.",
                   [this, &s](int)
                   {
                       s.level_volume = !s.level_volume;
                       player_.set_level_volume(s.level_volume);
                   }});
    out.push_back({"Interface sounds", on_off(s.interface_sounds), "", [&s](int) { s.interface_sounds = !s.interface_sounds; }});
    bool refreshing = false;
    float progress = 0.0f;
    {
        std::lock_guard<std::mutex> lock(delivery_->mutex);
        refreshing = delivery_->refreshing;
        progress = delivery_->progress;
    }
    const std::int64_t hours = std::max<std::int64_t>(0, (console::unix_time() - catalog_->fetched) / 3600);
    const std::string age = hours < 1 ? "less than an hour" : hours < 48 ? std::to_string(hours) + " hours" : std::to_string(hours / 24) + " days";
    out.push_back({refreshing ? "Updating channels: " + std::to_string(static_cast<int>(progress * 100.0f)) + "%"
                              : "Update the channel list now",
                   "",
                   std::to_string(catalog_->channels.size()) + " channels from tvgarden.world, " + age +
                       " old. Updates by itself twice a day.",
                   [this](int) { refresh_catalog(); }});
    if (!state_.hidden.empty())
        out.push_back({"Bring back hidden channels", "", std::to_string(state_.hidden.size()) + " hidden.", [this](int)
                       {
                           state_.hidden.clear();
                           toast("Hidden channels are back");
                           run_search();
                       }});
    if (!state_.recents.empty())
        out.push_back({"Clear recently watched", "", "", [this](int)
                       {
                           state_.recents.clear();
                           toast("Recently watched is empty now");
                       }});
    return out;
}

std::vector<App::Option> App::channel_options()
{
    std::vector<Option> out;
    if (catalog_ == nullptr)
        return out;
    const bool watching = screen_ == Screen::watch;
    int channel = current_;
    if (!watching)
    {
        const std::vector<int> &shown = section_ == Section::search ? results_ : channels_;
        channel = list_.focus < static_cast<int>(shown.size()) ? shown[static_cast<std::size_t>(list_.focus)] : -1;
    }
    if (channel < 0)
        return out;
    const std::string id = catalog_->channels[static_cast<std::size_t>(channel)].id;
    const bool favorite = state_.is_favorite(id);
    out.push_back({favorite ? "Remove from Favorites" : "Add to Favorites", "", "", [this, channel](int)
                   {
                       toggle_favorite(channel);
                       if (screen_ == Screen::guide)
                           open_drawer(Drawer::none);
                   }});
    if (watching)
    {
        const char *const shapes[] = {"Original", "Zoom", "Stretch"};
        out.push_back({"Picture shape", shapes[static_cast<int>(state_.settings.aspect)], "", [this](int direction)
                       {
                           const int step = direction == 0 ? 1 : direction;
                           state_.settings.aspect =
                               static_cast<Aspect>((static_cast<int>(state_.settings.aspect) + step + 3) % 3);
                       }});
        if (info_.heights.size() > 1)
        {
            // Auto, then every height offered.
            std::vector<int> choices = {0};
            choices.insert(choices.end(), info_.heights.begin(), info_.heights.end());
            const auto found = std::find(choices.begin(), choices.end(), quality_);
            const int at = found != choices.end() ? static_cast<int>(found - choices.begin()) : 0;
            const std::string now = quality_ > 0 ? std::to_string(quality_) + "p" : "Auto";
            out.push_back({"Quality", now, "", [this, choices, at](int direction)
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
            out.push_back({"Audio", info_.audio_tracks[static_cast<std::size_t>(at)], "", [this, at, count](int direction)
                           {
                               audio_track_ = (at + (direction == 0 ? 1 : direction) + count) % count;
                               restart_stream();
                           }});
        }
        if (info_.sources > 1)
        {
            const int count = info_.sources;
            const int at = info_.source;
            out.push_back({"Source", std::to_string(at + 1) + " of " + std::to_string(count), "",
                           [this, at, count](int direction)
                           {
                               source_ = (at + (direction == 0 ? 1 : direction) + count) % count;
                               restart_stream();
                           }});
        }
        std::string sleep = "Off";
        if (sleep_minutes_ > 0)
            sleep = std::to_string(static_cast<int>(std::ceil(sleep_left_ / 60.0f))) + " min left";
        out.push_back({"Sleep timer", sleep, "", [this](int direction)
                       {
                           sleep_minutes_ = step_through(kSleepSteps, sleep_minutes_, direction);
                           sleep_left_ = static_cast<float>(sleep_minutes_) * 60.0f;
                       }});
        out.push_back({"Even out volume", on_off(state_.settings.level_volume), "", [this](int)
                       {
                           state_.settings.level_volume = !state_.settings.level_volume;
                           player_.set_level_volume(state_.settings.level_volume);
                       }});
        out.push_back({"Reload channel", "", "", [this](int)
                       {
                           restart_stream();
                           open_drawer(Drawer::none);
                       }});
    }
    else if (section_ == Section::favorites)
    {
        const auto shift = [this, id](int step)
        {
            auto &all = state_.favorites;
            const auto found = std::find(all.begin(), all.end(), id);
            const auto at = found - all.begin();
            const auto target = at + step;
            if (found == all.end() || target < 0 || target >= static_cast<std::ptrdiff_t>(all.size()))
                return;
            std::swap(all[static_cast<std::size_t>(at)], all[static_cast<std::size_t>(target)]);
            positions_[list_key()] = list_;
            rebuild_list();
            list_.move(step, list_count(), false);
        };
        out.push_back({"Move up", "", "", [shift](int) { shift(-1); }});
        out.push_back({"Move down", "", "", [shift](int) { shift(1); }});
    }
    out.push_back({"Hide this channel", "", "", [this, channel, watching](int)
                   {
                       open_drawer(Drawer::none);
                       if (watching)
                           zap(1);
                       hide_channel(channel);
                   }});
    return out;
}

// ---- developer requests ----

bool App::dev_tune(const std::string &what)
{
    if (catalog_ == nullptr)
        return false;
    int channel = catalog_->find(what);
    if (channel < 0)
    {
        const std::vector<int> found = search(*catalog_, what, 1);
        channel = found.empty() ? -1 : found[0];
    }
    if (channel < 0)
        return false;
    state_.settings.welcomed = true;
    adopt_list(all_channels([](const Channel &) { return true; }));
    tune(channel, 0, false);
    screen_ = Screen::watch;
    return true;
}

std::string App::dev_status() const
{
    char text[320];
    std::snprintf(text, sizeof(text),
                  "channel=\"%s\" state=%d source=%d/%d %dx%d@%.2f %s/%s buffered=%.1f stalls=%d error=\"%s\"",
                  current_ >= 0 ? catalog_->channels[static_cast<std::size_t>(current_)].name.c_str() : "",
                  static_cast<int>(info_.state), info_.source + 1, info_.sources, info_.width, info_.height,
                  static_cast<double>(info_.fps), info_.video_codec.c_str(), info_.audio_codec.c_str(),
                  static_cast<double>(info_.buffered), info_.stalls, info_.error.c_str());
    return text;
}

} // namespace tv
