// PS5Tv - The interface: state, input and playback decisions (drawing is in app_draw.cpp).
// SPDX-License-Identifier: GPL-3.0-or-later

#include "tv/app.hpp"

#include "core/save_file.hpp"
#include "platform/ps5/system.hpp"
#include "tv/console.hpp"
#include "tv/texts.hpp"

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

} // namespace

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
    random_.seed(static_cast<std::uint32_t>(console::unix_time()));
    load_language();
    go_to(section_);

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
    std::string value;
    {
        std::lock_guard<std::mutex> lock(delivery_->mutex);
        fresh.swap(delivery_->catalog);
        note.swap(delivery_->note);
        value = delivery_->note_value;
    }
    if (!note.empty())
        toast(tr(note, {value}));
    if (fresh == nullptr)
        return;
    const bool first = catalog_ == nullptr;
    end_mode();
    close_options();
    number_.open = false;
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
    rename_groups();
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
            const bool home = catalog_->countries[channel.country].code == state_.settings.country;
            go_to(state_.is_favorite(channel.id) ? Section::favorites : home ? Section::country : Section::all);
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
            delivery->note = good ? "say_updated" : "say_update_failed";
            delivery->note_value = std::to_string(count);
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

void App::load_language()
{
    const std::string &chosen = state_.settings.language;
    if (!load_texts(paths_.languages, chosen.empty() ? console::system_language() : chosen.c_str()))
        hui::sys::log("[TV] some texts of language %s are missing", texts_language().code);
    script_ = keys::script_for(texts_language().code);
    key_ = 0;
    rename_groups();
}

void App::rename_groups()
{
    if (catalog_ != nullptr)
        names_ = translate(*catalog_, [](const std::string &key) { return find_text(key); });
}

std::string App::country_name(int country) const
{
    return country >= 0 ? names_.countries.names[static_cast<std::size_t>(country)] : tr("nav_country");
}

Kind App::section_kind() const
{
    switch (section_)
    {
    case Section::categories:
        return Kind::category;
    case Section::country:
    case Section::countries:
        return Kind::country;
    case Section::languages:
        return Kind::language;
    default:
        return Kind::none;
    }
}

std::string App::list_id() const
{
    if (section_ == Section::favorites)
        return "favorites";
    if (section_ == Section::recent)
        return "recents";
    if (section_ == Section::all)
        return "all";
    if (section_ == Section::country)
        return tv::list_id(Kind::country, state_.settings.country);
    if (const std::vector<Group> *source = groups(); source != nullptr && group_ >= 0)
        return tv::list_id(section_kind(), (*source)[static_cast<std::size_t>(group_)].code);
    return "";
}

std::vector<int> App::channels_of(Kind kind, int group) const
{
    std::vector<int> out = group_channels(*catalog_, Filter(*catalog_, state_), kind, group);
    const std::string id =
        kind == Kind::none ? "all" : tv::list_id(kind, groups_of(*catalog_, kind)[static_cast<std::size_t>(group)].code);
    const auto order = state_.orders.find(id);
    return order != state_.orders.end() ? arrange(*catalog_, names_, std::move(out), order->second) : out;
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

std::string App::section_name(Section section) const
{
    switch (section)
    {
    case Section::favorites:
        return tr("nav_favorites");
    case Section::recent:
        return tr("nav_recent");
    case Section::country:
        return country_name(catalog_ != nullptr ? catalog_->country(state_.settings.country) : -1);
    case Section::all:
        return tr("nav_all");
    case Section::categories:
        return tr("nav_categories");
    case Section::countries:
        return tr("nav_countries");
    case Section::languages:
        return tr("nav_languages");
    case Section::search:
        return tr("nav_search");
    default:
        return tr("nav_settings");
    }
}

std::string App::list_title() const
{
    if (section_ == Section::recent)
        return tr("list_recents");
    if (section_ == Section::settings && settings_page_ != SettingsPage::main)
        return tr(settings_page_ == SettingsPage::language          ? "set_language"
                  : settings_page_ == SettingsPage::side_menu       ? "set_side_menu"
                  : settings_page_ == SettingsPage::hidden_channels ? "set_hidden"
                                                                    : "set_hidden_lists");
    if (groups() != nullptr && group_ >= 0)
        return names_of(names_, section_kind()).names[static_cast<std::size_t>(group_)];
    return section_name(section_);
}

void App::rebuild_list()
{
    if (mode_ != Mode::browse)
    {
        mode_ = Mode::browse;
        moving_.clear();
        selected_.clear();
    }
    channels_.clear();
    group_rows_.clear();
    group_counts_.clear();
    if (catalog_ == nullptr)
        return;
    const auto by_ids = [&](const std::vector<std::string> &ids)
    {
        for (const std::string &id : ids)
        {
            if (const int channel = catalog_->find(id); channel >= 0 && state_.hidden.count(id) == 0)
                channels_.push_back(channel);
        }
    };
    if (section_ == Section::favorites)
        by_ids(state_.favorites);
    else if (section_ == Section::recent)
        by_ids(state_.recents);
    else if (section_ == Section::all)
        channels_ = channels_of(Kind::none, -1);
    else if (section_ == Section::country)
    {
        if (const int country = catalog_->country(state_.settings.country); country >= 0)
            channels_ = channels_of(Kind::country, country);
    }
    else if (const std::vector<Group> *source = groups(); source != nullptr && group_ >= 0)
        channels_ = channels_of(section_kind(), group_);
    else if (source != nullptr)
    {
        const Kind kind = section_kind();
        const Filter filter(*catalog_, state_);
        group_counts_.assign(source->size(), 0);
        for (const Channel &channel : catalog_->channels)
        {
            if (!filter.shows(channel, kind))
                continue;
            if (kind == Kind::country)
                ++group_counts_[channel.country];
            else if (kind == Kind::language)
            {
                for (const std::uint16_t language : channel.languages)
                    ++group_counts_[language];
            }
            else
            {
                for (std::size_t i = 0; i < source->size(); ++i)
                    group_counts_[i] += static_cast<int>(channel.categories >> i & 1u);
            }
        }
        for (const int i : names_of(names_, kind).order)
        {
            const auto index = static_cast<std::size_t>(i);
            if (group_counts_[index] > 0 && state_.hidden_lists.count(tv::list_id(kind, (*source)[index].code)) == 0)
                group_rows_.push_back(i);
        }
    }
    const auto known = positions_.find(list_key());
    list_ = known != positions_.end() ? known->second : Scroller{};
    list_.clamp(list_count());
}

std::string App::meta(const Channel &channel) const
{
    std::string out = country_name(channel.country);
    int shown = 0;
    for (std::size_t i = 0; i < catalog_->categories.size() && shown < 2; ++i)
    {
        if ((channel.categories >> i & 1u) != 0)
            out += (shown++ == 0 ? "  \xC2\xB7  " : ", ") + names_.categories.names[i];
    }
    return out;
}

void App::run_search()
{
    results_.clear();
    if (catalog_ == nullptr)
        return;
    const Filter filter(*catalog_, state_);
    for (const int channel : search(*catalog_, query_, 1000, &names_))
    {
        if (results_.size() < 300 && filter.shows(catalog_->channels[static_cast<std::size_t>(channel)], Kind::none))
            results_.push_back(channel);
    }
}

// ---- playing ----

void App::adopt_list(const std::vector<int> &channels)
{
    zap_list_ = channels;
    zap_id_ = list_id();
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
    toast(tr("no_other"));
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
            if (section_ == Section::recent && mode_ == Mode::browse)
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
    toast(tr(now ? "say_favorite" : "say_unfavorite", {item.name}));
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

void App::update(const InputFrame &pad, float dt, std::int64_t now_us)
{
    InputFrame input = pad;
    if (texts_language().rtl) // the screen is mirrored
        input.nav = pad.nav == Direction::left    ? Direction::right
                    : pad.nav == Direction::right ? Direction::left
                                                  : pad.nav;
    time_ += dt;
    toast_left_ = std::max(0.0f, toast_left_ - dt);
    volume_left_ = std::max(0.0f, volume_left_ - dt);
    take_catalog();
    if (sleep_minutes_ > 0)
    {
        const float before = sleep_left_;
        sleep_left_ -= dt;
        if (before > 60.0f && sleep_left_ <= 60.0f)
            toast(tr("sleep_warning"));
        if (sleep_left_ < 60.0f && input.pressed != 0)
        {
            sleep_left_ = static_cast<float>(sleep_minutes_) * 60.0f;
            toast(tr("sleep_restarted"));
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
        if (number_.open)
            update_number(pad); // digits run from left to right everywhere
        else if (screen_ == Screen::welcome)
            update_welcome(input);
        else if (screen_ == Screen::guide)
            update_guide(input);
        else
            update_watch(input);
    }
    if (!asleep_)
        follow_player(now_us, dt);

    nav_.follow(static_cast<int>(menu().size()), 12, dt);
    list_.follow(screen_ == Screen::welcome ? static_cast<int>(catalog_ != nullptr ? catalog_->countries.size() : 0)
                 : section_ == Section::settings ? static_cast<int>(settings_options().size())
                 : section_ == Section::search   ? static_cast<int>(results_.size())
                                                 : list_count(),
                 10, dt);
    drawer_list_.follow(
        drawer_ == Drawer::channels ? static_cast<int>(zap_list_.size()) : static_cast<int>(drawer_options().size()), 10,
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
    const auto order = state_.orders.find(list_id());
    const bool by_country = order != state_.orders.end() && order->second.by_country;
    const auto letter = [&](int row) -> std::uint32_t
    {
        const auto at = static_cast<std::size_t>(row);
        const std::string *key = nullptr;
        if (showing_groups())
            key = &names_of(names_, section_kind()).keys[static_cast<std::size_t>(group_rows_[at])];
        else
        {
            const Channel &channel = catalog_->channels[static_cast<std::size_t>(channels_[at])];
            key = by_country ? &names_.countries.keys[channel.country] : &channel.key;
        }
        std::size_t start = 0;
        const std::uint32_t first = key->empty() ? ' ' : hui::gfx::next_codepoint(*key, &start);
        // Digits and symbols count as one letter.
        return first < 0x80 && (first < 'a' || first > 'z') ? '#' : first;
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
    const std::vector<int> &order = names_.countries.order;
    const int count = static_cast<int>(order.size());
    list_.clamp(count);
    if (input.is_pressed(Action::north))
    {
        // The next language, staying on the same country.
        const int country = order[static_cast<std::size_t>(list_.focus)];
        const auto next = static_cast<std::size_t>(&texts_language() - kLanguages) + 1;
        state_.settings.language = kLanguages[next % std::size(kLanguages)].code;
        load_language();
        list_.focus = names_.countries.rank[static_cast<std::size_t>(country)];
        list_.settle(count, 10);
        save();
        cue(Cue::toggle);
        return;
    }
    scroll_list(input, &list_, count, kPage, true);
    const bool chosen = input.is_pressed(Action::confirm);
    if (!chosen && !input.is_pressed(Action::back))
        return;
    if (chosen)
        state_.settings.country = catalog_->countries[static_cast<std::size_t>(order[static_cast<std::size_t>(list_.focus)])].code;
    state_.settings.welcomed = true;
    save();
    cue(Cue::welcome);
    screen_ = Screen::guide;
    focus_ = Focus::list;
    go_to(chosen ? Section::country : Section::all);
}

const char *App::menu_code(Section section)
{
    const char *const codes[] = {"favorites", "recent",    "country", "all",     "categories",
                                 "countries", "languages", "search",  "settings"};
    return codes[static_cast<int>(section)];
}

std::vector<App::Section> App::menu() const
{
    std::vector<Section> out;
    for (int i = 0; i < static_cast<int>(Section::count); ++i)
    {
        if (state_.hidden_menu.count(menu_code(static_cast<Section>(i))) == 0)
            out.push_back(static_cast<Section>(i));
    }
    return out;
}

void App::go_to(Section section)
{
    const std::vector<Section> entries = menu();
    const auto found = std::find(entries.begin(), entries.end(), section);
    nav_.focus = found != entries.end() ? static_cast<int>(found - entries.begin()) : 0;
    section_ = entries[static_cast<std::size_t>(nav_.focus)];
    group_ = -1;
    settings_page_ = SettingsPage::main;
    rebuild_list();
}

void App::open_section(Section section)
{
    positions_[list_key()] = list_;
    section_ = section;
    group_ = -1;
    settings_page_ = SettingsPage::main;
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
        return update_drawer(input);
    if (mode_ == Mode::move)
        return update_move(input);
    if (input.is_pressed(Action::touch) && current_ >= 0)
    {
        end_mode();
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
        const std::vector<Section> entries = menu();
        if (scroll_list(input, &nav_, static_cast<int>(entries.size()), 3, true))
        {
            open_section(entries[static_cast<std::size_t>(nav_.focus)]);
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
            cue(Cue::back);
            if (settings_page_ == SettingsPage::main)
                focus_ = Focus::nav;
            else
            {
                settings_page_ = SettingsPage::main;
                list_ = settings_back_;
            }
            return;
        }
        update_options(input, settings_options(), &list_);
        return;
    }
    if (mode_ == Mode::select && back)
    {
        if (input.is_pressed(Action::back))
        {
            end_mode();
            cue(Cue::back);
        }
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

    const std::vector<int> &shown = this->shown();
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
        else if (input.is_pressed(Action::menu))
            open_options(Page::group);
        return;
    }
    const int channel = shown[static_cast<std::size_t>(list_.focus)];
    if (mode_ == Mode::select)
    {
        if (input.is_pressed(Action::confirm))
        {
            if (selected_.erase(channel) == 0)
                selected_.insert(channel);
            cue(Cue::toggle);
        }
        else if (input.is_pressed(Action::menu))
            open_options(Page::selected);
        return;
    }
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
        open_options(Page::channel);
}

void App::update_keys(const InputFrame &input)
{
    const auto changed = [&](Cue sound)
    {
        list_ = Scroller{};
        run_search();
        cue(sound);
    };
    const auto type = [&](const std::string &text)
    {
        if (query_.size() < 80)
            query_ += text;
        changed(Cue::type);
    };
    const auto erase = [&]
    {
        if (query_.empty())
            return;
        // The whole last character, which may be several bytes.
        while (query_.size() > 1 && (static_cast<unsigned char>(query_.back()) & 0xC0u) == 0x80u)
            query_.pop_back();
        query_.pop_back();
        changed(Cue::erase);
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
    const std::vector<keys::Key> all = keys::layout(script_, texts_language().rtl);
    if (input.is_pressed(Action::confirm))
    {
        const keys::Key &key = all[static_cast<std::size_t>(key_)];
        if (key.act == keys::Act::letter)
            type(key.label);
        else if (key.act == keys::Act::space)
            type(" ");
        else if (key.act == keys::Act::erase)
            erase();
        else if (key.act == keys::Act::clear)
        {
            query_.clear();
            changed(Cue::erase);
        }
        else
        {
            script_ = (script_ + 1) % keys::kScriptCount;
            key_ = static_cast<int>(keys::layout(script_, texts_language().rtl).size()) - 1;
            cue(Cue::toggle);
        }
        return;
    }
    const int dx = input.nav == Direction::left ? -1 : input.nav == Direction::right ? 1 : 0;
    const int dy = input.nav == Direction::up ? -1 : input.nav == Direction::down ? 1 : 0;
    if (dx == 0 && dy == 0)
        return;
    const int target = keys::step(all, key_, dx, dy);
    if (target >= 0)
    {
        key_ = target;
        cue(Cue::tick);
    }
    else if (dx < 0)
    {
        focus_ = Focus::nav;
        cue(Cue::back);
    }
    else if (dx > 0 && !results_.empty())
    {
        focus_ = Focus::list;
        list_.clamp(static_cast<int>(results_.size()));
        cue(Cue::tab);
    }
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
        return update_drawer(input);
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
        const std::vector<int> &shown = this->shown();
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
        open_options(Page::channel);
    else if (input.nav == Direction::left)
        open_drawer(Drawer::channels);
    else if (input.nav == Direction::up || input.nav == Direction::down)
        zap((input.nav == Direction::up) == state_.settings.up_is_next ? 1 : -1);
    else if (input.is_pressed(Action::page_next) || input.is_pressed(Action::page_prev))
        zap(input.is_pressed(Action::page_next) ? 1 : -1);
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
        const char *const names[] = {"shape_fit", "shape_zoom", "shape_stretch"};
        toast(tr("set_shape") + ": " + tr(names[static_cast<int>(state_.settings.aspect)]));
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
    if (option.opens && direction == 1)
        direction = 0;
    // Rows without a value to step through are buttons: only Cross presses them.
    const bool button = option.opens || option.value.empty();
    if (direction == 2 || (direction != 0 && button) || !option.change)
        return;
    cue(button ? Cue::select : Cue::toggle);
    option.change(direction);
    save();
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
    zap_list_ = channels_of(Kind::none, -1);
    zap_id_ = "all";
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
