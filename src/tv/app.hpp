// PS5Tv - The interface: guide, full-screen TV, search, settings.
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "audio/cues.hpp"
#include "core/input.hpp"
#include "gfx/backdrop_spec.hpp"
#include "gfx/draw_list.hpp"
#include "tv/background.hpp"
#include "tv/catalog.hpp"
#include "tv/player.hpp"
#include "tv/store.hpp"
#include "tv/video_view.hpp"
#include "ui/fonts.hpp"
#include "ui/glyphs.hpp"

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace tv
{

struct Paths
{
    std::string bundled_catalog; // read-only, in the app folder
    std::string data;            // the app's own writable folder
};

struct Frame
{
    hui::gfx::BackdropSpec backdrop;
    hui::gfx::DrawList scene;
};

class App
{
  public:
    App(const hui::ui::Fonts &fonts, Player &player, VideoView &video, Background &background, Paths paths);

    void update(const hui::InputFrame &input, float dt, std::int64_t now_us);
    void draw(Frame &frame);

    // Sounds asked for since the last call.
    std::vector<hui::audio::Cue> take_cues();
    // 0..1, for the channel's sound.
    float volume() const
    {
        return muted_ ? 0.0f : state_.settings.volume;
    }
    bool playing() const
    {
        return info_.state == PlayState::playing;
    }

    // Developer requests (dev/request.txt, see README): tune by id or by part of a name,
    // or jump to a screen.
    bool dev_tune(const std::string &what);
    std::string dev_status() const;

  private:
    enum class Screen
    {
        welcome,
        guide,
        watch,
    };
    enum class Section : int
    {
        favorites,
        recent,
        country,
        all,
        categories,
        countries,
        languages,
        search,
        settings,
        count,
    };
    enum class Focus
    {
        nav,
        list,
        keys,
    };
    enum class Drawer
    {
        none,
        channels,
        options,
    };

    // A scrolling column of rows with one focused.
    struct Scroller
    {
        int focus = 0;
        float top = 0.0f; // first visible row, animated

        void clamp(int count);
        bool move(int delta, int count, bool wrap);
        void follow(int count, int visible, float dt);
        void settle(int count, int visible);
    };

    // A line of a settings list. change gets -1 or 1 (or 0 for Cross).
    struct Option
    {
        std::string label;
        std::string value;
        std::string help;
        std::function<void(int)> change;
    };

    // ---- data ----
    void take_catalog();
    void refresh_catalog();
    void save();
    bool listed(int channel) const;
    std::vector<int> all_channels(const std::function<bool(const Channel &)> &keep) const;
    void rebuild_list();
    std::string list_key() const;
    std::string list_title() const;
    const std::vector<Group> *groups() const;
    bool showing_groups() const;
    int list_count() const;
    std::string meta(const Channel &channel) const;
    void run_search();

    // ---- playing ----
    void tune(int channel, int direction, bool settle);
    void start_playing();
    void restart_stream();
    void zap(int direction);
    void adopt_list(const std::vector<int> &channels);
    void follow_player(std::int64_t now_us, float dt);
    void toggle_favorite(int channel);
    void change_volume(int direction);
    void hide_channel(int channel);

    // ---- input ----
    void update_welcome(const hui::InputFrame &input);
    void update_guide(const hui::InputFrame &input);
    void update_keys(const hui::InputFrame &input);
    void update_watch(const hui::InputFrame &input);
    bool scroll_list(const hui::InputFrame &input, Scroller *scroller, int count, int page, bool wrap);
    int next_letter(int direction) const;
    void open_section(Section section);
    void leave_group();
    void open_drawer(Drawer drawer);
    void update_options(const hui::InputFrame &input, std::vector<Option> options, Scroller *scroller);
    std::vector<Option> settings_options();
    std::vector<Option> channel_options();
    void cue(hui::audio::Cue cue);
    void toast(std::string text);
    void show_banner(float seconds = 5.0f);

    // ---- drawing ----
    void draw_welcome(hui::gfx::DrawList &list);
    void draw_guide(hui::gfx::DrawList &list);
    void draw_nav(hui::gfx::DrawList &list);
    void draw_channels(hui::gfx::DrawList &list, const std::vector<int> &channels, const Scroller &scroller,
                       const hui::gfx::Rect &area, bool active, bool numbered);
    void draw_groups(hui::gfx::DrawList &list, const std::vector<int> &indexes, const std::vector<Group> &source,
                     const Scroller &scroller, const hui::gfx::Rect &area, bool active);
    void draw_options(hui::gfx::DrawList &list, const std::vector<Option> &options, const Scroller &scroller,
                      const hui::gfx::Rect &area, bool active);
    void draw_scrollbar(hui::gfx::DrawList &list, const Scroller &scroller, int count, const hui::gfx::Rect &area);
    void draw_preview(hui::gfx::DrawList &list);
    void draw_search(hui::gfx::DrawList &list);
    void draw_watch(hui::gfx::DrawList &list);
    void draw_banner(hui::gfx::DrawList &list, float amount);
    void draw_video(hui::gfx::DrawList &list, const hui::gfx::Rect &area, Aspect aspect, float radius);
    void draw_problem(hui::gfx::DrawList &list);
    void draw_toast(hui::gfx::DrawList &list);
    void draw_spinner(hui::gfx::DrawList &list, float cx, float cy, float radius);
    void draw_clock(hui::gfx::DrawList &list, float right, float baseline, float size);
    void hints(hui::gfx::DrawList &list, const std::vector<hui::ui::Hint> &items, float x, float cy, bool right);

    const hui::ui::Fonts &fonts_;
    Player &player_;
    VideoView &video_;
    Background &background_;
    Paths paths_;

    std::shared_ptr<const Catalog> catalog_;
    // Filled by the background thread, taken by update().
    struct Delivery;
    std::shared_ptr<Delivery> delivery_;
    State state_;
    bool save_wanted_ = false;
    float save_wait_ = 0.0f;

    Screen screen_ = Screen::guide;
    Section section_ = Section::country;
    int group_ = -1; // the open country, category or language
    Focus focus_ = Focus::nav;
    Scroller nav_;
    Scroller list_;
    std::vector<int> channels_; // what the list shows: channels ...
    std::vector<int> group_rows_; // ... or groups
    std::map<std::string, Scroller> positions_;
    std::string query_;
    std::vector<int> results_;
    int key_ = 0;

    int current_ = -1; // the channel tuned
    int previous_ = -1;
    int zap_direction_ = 0;
    float tune_wait_ = -1.0f; // counts down to start_playing(); below 0: not waiting
    std::vector<int> zap_list_;
    PlayInfo info_;
    bool counted_ = false; // the channel is in the recents already
    float watched_for_ = 0.0f;
    float failed_for_ = 0.0f;
    int skips_ = 0;
    int source_ = 0;
    int audio_track_ = -1;
    int quality_ = 0; // 0: the setting; else this height, for this channel
    std::map<std::string, int> good_source_;

    Drawer drawer_ = Drawer::none;
    float drawer_amount_ = 0.0f;
    Drawer drawer_shown_ = Drawer::none;
    Scroller drawer_list_;
    float banner_left_ = 0.0f;
    float banner_amount_ = 0.0f;
    float volume_left_ = 0.0f;
    bool muted_ = false;
    int sleep_minutes_ = 0;
    float sleep_left_ = 0.0f;
    bool asleep_ = false;
    std::string toast_;
    float toast_left_ = 0.0f;
    float time_ = 0.0f;
    float tick_wait_ = 0.0f;
    int hour_ = 0;
    int minute_ = 0;
    std::vector<hui::audio::Cue> cues_;
};

} // namespace tv
