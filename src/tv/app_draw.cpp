// PS5Tv - The interface: drawing (state and input are in app.cpp).
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Laid out on a 1920x1080 canvas for a viewer across the room: nothing under
// 24 px, one bright focus plate, and 64 px clear at the edges for TVs that
// cut the picture off.

#include "tv/app.hpp"

#include "tv/console.hpp"
#include "tv/keys.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace tv
{

using hui::gfx::Align;
using hui::gfx::Color;
using hui::gfx::DrawList;
using hui::gfx::Rect;
using hui::ui::Button;
using hui::ui::Hint;
using hui::ui::text;

namespace
{

const Color kInk = Color::rgb(0xf4f3f8);
const Color kSoft = Color::rgb(0xb3b0c2);
const Color kFaint = Color::rgb(0x7d7990);
const Color kAccent = Color::rgb(0xff4f93); // the app icon's pink, brighter for a dark room
const Color kPlate = Color::rgb(0xf6f3fa);  // the focused row
const Color kPlateInk = Color::rgb(0x17131f);
const Color kPlateSoft = Color::rgb(0x5d5670);
const Color kPanel = Color::rgb(0x15121d);

constexpr float kEdge = 64.0f;
constexpr float kRow = 82.0f;
constexpr int kRows = 10;
constexpr float kListTop = 172.0f;
const Rect kNavArea{kEdge, kListTop, 330.0f, kRow * kRows};
const Rect kListArea{440.0f, kListTop, 760.0f, kRow * kRows};
const Rect kSideArea{1240.0f, kListTop, 616.0f, 346.5f};

const char *const kSections[] = {"Favorites", "Recent",    "",       "All channels", "Categories",
                                 "Countries", "Languages", "Search", "Settings"};

void plate(DrawList &list, const Rect &r, bool active)
{
    if (active)
    {
        list.shadow({r.x, r.y + 8.0f, r.w, r.h}, 16.0f, 26.0f, Color::rgb(0x000000, 0.45f));
        list.rounded_rect(r, 16.0f, kPlate);
        return;
    }
    list.rounded_rect(r, 16.0f, Color::rgb(0xffffff, 0.09f));
}

std::string quality_name(int height)
{
    if (height >= 2000)
        return "4K";
    return height > 0 ? std::to_string(height) + "p" : "";
}

} // namespace

void App::draw_spinner(DrawList &list, float cx, float cy, float radius)
{
    list.ring(cx, cy, radius, radius * 0.16f, Color::rgb(0xffffff, 0.14f));
    list.arc(cx, cy, radius, radius * 0.16f, time_ * 5.0f, 1.7f, kAccent);
}

void App::draw_clock(DrawList &list, float right, float baseline, float size)
{
    char value[16];
    std::snprintf(value, sizeof(value), "%d:%02d", hour_, minute_);
    text(list, fonts_.semibold, value, right, baseline, size, kInk, Align::right);
}

void App::hints(DrawList &list, const std::vector<Hint> &items, float x, float cy, bool right)
{
    hui::ui::HintLayout layout;
    layout.size = 36.0f;
    layout.text_size = 24.0f;
    layout.cy = cy;
    layout.item_gap = 34.0f;
    hui::ui::GlyphStyle style = hui::ui::GlyphStyle::dark();
    style.label = kSoft;
    hui::ui::draw_hints(list, fonts_, style, items.data(), static_cast<int>(items.size()), x, right, layout);
}

void App::draw_scrollbar(DrawList &list, const Scroller &scroller, int count, const Rect &area)
{
    if (count <= kRows)
        return;
    const float share = static_cast<float>(kRows) / static_cast<float>(count);
    const float height = std::max(48.0f, area.h * share);
    const float at = scroller.top / static_cast<float>(count - kRows);
    list.rounded_rect({area.x + area.w + 10.0f, area.y + (area.h - height) * at, 5.0f, height}, 2.5f,
                      Color::rgb(0xffffff, 0.22f));
}

void App::draw_channels(DrawList &list, const std::vector<int> &channels, const Scroller &scroller, const Rect &area,
                        bool active, bool numbered)
{
    const int count = static_cast<int>(channels.size());
    const std::int64_t now = console::unix_time();
    list.push_clip({area.x - 30.0f, area.y - 6.0f, area.w + 60.0f, area.h + 12.0f});
    const int first = std::max(0, static_cast<int>(scroller.top));
    for (int i = first; i < count && i <= first + kRows; ++i)
    {
        const Channel &channel = catalog_->channels[static_cast<std::size_t>(channels[static_cast<std::size_t>(i)])];
        const float y = area.y + (static_cast<float>(i) - scroller.top) * kRow;
        const bool focused = i == scroller.focus;
        const bool lit = focused && active;
        const bool on = channels[static_cast<std::size_t>(i)] == current_;
        const bool dead = state_.recently_failed(channel.id, now);
        if (focused)
            plate(list, {area.x, y + 3.0f, area.w, kRow - 6.0f}, active);
        const Color ink = lit ? kPlateInk : dead ? kFaint : kInk;
        const Color soft = lit ? kPlateSoft : kFaint;
        float left = area.x + 24.0f;
        if (numbered)
        {
            text(list, fonts_.regular, std::to_string(i + 1), left + 58.0f, y + 51.0f, 26.0f, on ? kAccent : soft,
                 Align::right);
            left += 82.0f;
        }
        // Marks from the right: what is on, favourite, trouble.
        float right = area.x + area.w - 26.0f;
        if (on)
        {
            for (int bar = 0; bar < 3; ++bar)
            {
                const float beat = playing() ? std::fabs(std::sin(time_ * (3.1f + static_cast<float>(bar)) +
                                                                  static_cast<float>(bar) * 1.3f))
                                             : 0.2f;
                const float height = 8.0f + 18.0f * beat;
                list.rounded_rect({right - 26.0f + static_cast<float>(bar) * 10.0f, y + 54.0f - height, 6.0f, height},
                                  2.0f, kAccent);
            }
            right -= 46.0f;
        }
        if (state_.is_favorite(channel.id))
        {
            list.star(right - 12.0f, y + kRow * 0.5f, 13.0f, kAccent);
            right -= 42.0f;
        }
        const char *note = dead ? "Off air" : channel.geo_blocked ? "Region-locked" : nullptr;
        if (note != nullptr)
            right -= text(list, fonts_.regular, note, right, y + 50.0f, 24.0f, soft, Align::right) + 20.0f;
        const float room = right - left;
        text(list, fonts_.semibold, fonts_.semibold.font->fit(channel.name, 30.0f, room), left, y + 38.0f, 30.0f, ink);
        text(list, fonts_.regular, fonts_.regular.font->fit(meta(channel), 24.0f, room), left, y + 67.0f, 24.0f, soft);
    }
    list.pop_clip();
    draw_scrollbar(list, scroller, count, area);
}

void App::draw_groups(DrawList &list, const std::vector<int> &indexes, const std::vector<Group> &source,
                      const Scroller &scroller, const Rect &area, bool active)
{
    const int count = static_cast<int>(indexes.size());
    list.push_clip({area.x - 30.0f, area.y - 6.0f, area.w + 60.0f, area.h + 12.0f});
    const int first = std::max(0, static_cast<int>(scroller.top));
    for (int i = first; i < count && i <= first + kRows; ++i)
    {
        const Group &group = source[static_cast<std::size_t>(indexes[static_cast<std::size_t>(i)])];
        const float y = area.y + (static_cast<float>(i) - scroller.top) * kRow;
        const bool lit = i == scroller.focus && active;
        if (i == scroller.focus)
            plate(list, {area.x, y + 3.0f, area.w, kRow - 6.0f}, active);
        text(list, fonts_.semibold, fonts_.semibold.font->fit(group.name, 32.0f, area.w - 180.0f), area.x + 28.0f,
             y + 52.0f, 32.0f, lit ? kPlateInk : kInk);
        text(list, fonts_.regular, std::to_string(group.count), area.x + area.w - 28.0f, y + 51.0f, 26.0f,
             lit ? kPlateSoft : kFaint, Align::right);
    }
    list.pop_clip();
    draw_scrollbar(list, scroller, count, area);
}

void App::draw_options(DrawList &list, const std::vector<Option> &options, const Scroller &scroller, const Rect &area,
                       bool active)
{
    for (int i = 0; i < static_cast<int>(options.size()); ++i)
    {
        const Option &option = options[static_cast<std::size_t>(i)];
        const float y = area.y + (static_cast<float>(i) - scroller.top) * kRow;
        if (y < area.y - 1.0f || y > area.y + area.h - kRow + 1.0f)
            continue;
        const bool lit = i == scroller.focus && active;
        if (i == scroller.focus)
            plate(list, {area.x, y + 3.0f, area.w, kRow - 6.0f}, active);
        float right = area.x + area.w - 28.0f;
        if (!option.value.empty())
        {
            const std::string value = fonts_.regular.font->fit(option.value, 28.0f, area.w * 0.45f);
            const Color ink = lit ? kPlateInk : kSoft;
            if (lit)
            {
                list.triangle({right - 14.0f, y + 33.0f, 14.0f, 16.0f}, kAccent, 0.0f, 1.5708f);
                right -= 30.0f;
            }
            const float width = text(list, fonts_.regular, value, right, y + 51.0f, 28.0f, ink, Align::right);
            right -= width + 16.0f;
            if (lit)
            {
                list.triangle({right - 14.0f, y + 33.0f, 14.0f, 16.0f}, kAccent, 0.0f, -1.5708f);
                right -= 30.0f;
            }
        }
        text(list, fonts_.semibold, fonts_.semibold.font->fit(option.label, 30.0f, right - area.x - 40.0f),
             area.x + 28.0f, y + 51.0f, 30.0f, lit ? kPlateInk : kInk);
    }
}

void App::draw_video(DrawList &list, const Rect &area, Aspect aspect, float radius)
{
    list.rounded_rect(area, radius, Color::rgb(0x000000));
    if (!video_.ready())
        return;
    const float picture = video_.aspect();
    const float screen = area.w / area.h;
    Rect target = area;
    Rect uv = hui::gfx::kFullUv;
    if (aspect == Aspect::fit && std::fabs(picture - screen) > 0.01f)
    {
        if (picture > screen)
            target.h = area.w / picture;
        else
            target.w = area.h * picture;
        target.x = area.cx() - target.w * 0.5f;
        target.y = area.cy() - target.h * 0.5f;
        radius = 0.0f;
    }
    else if (aspect == Aspect::zoom)
    {
        if (picture > screen)
        {
            uv.w = screen / picture;
            uv.x = (1.0f - uv.w) * 0.5f;
        }
        else
        {
            uv.h = picture / screen;
            uv.y = (1.0f - uv.h) * 0.5f;
        }
    }
    list.image(video_.texture(), target, uv, Color::rgb(0xffffff), radius);
}

void App::draw_nav(DrawList &list)
{
    text(list, fonts_.display, "PS5Tv", kNavArea.x + 24.0f, 120.0f, 46.0f, kInk);
    for (int i = 0; i < static_cast<int>(Section::count); ++i)
    {
        const Rect r{kNavArea.x, kNavArea.y + static_cast<float>(i) * kRow, kNavArea.w, kRow - 6.0f};
        const bool here = i == static_cast<int>(section_);
        const bool lit = here && focus_ == Focus::nav;
        if (here)
            plate(list, r, lit);
        std::string label = kSections[i];
        if (i == static_cast<int>(Section::country))
        {
            const int country = catalog_->country(state_.settings.country);
            label = country >= 0 ? catalog_->countries[static_cast<std::size_t>(country)].name : "My country";
        }
        text(list, here ? fonts_.semibold : fonts_.regular,
             fonts_.semibold.font->fit(label, 31.0f, r.w - 44.0f), r.x + 24.0f, r.y + 49.0f, 31.0f,
             lit ? kPlateInk : here ? kInk : kSoft);
    }
}

void App::draw_preview(DrawList &list)
{
    const std::vector<int> &shown = channels_;
    const Rect &box = kSideArea;
    float y = box.y;
    if (current_ >= 0)
    {
        draw_video(list, box, Aspect::fit, 18.0f);
        const Channel &playing_now = catalog_->channels[static_cast<std::size_t>(current_)];
        if (info_.state == PlayState::failed)
            text(list, fonts_.regular, fonts_.regular.font->fit(info_.error, 25.0f, box.w - 40.0f), box.cx(),
                 box.cy() + 8.0f, 25.0f, kSoft, Align::center);
        else if (info_.state != PlayState::playing)
            draw_spinner(list, box.cx(), box.cy(), 34.0f);
        y = box.y + box.h + 44.0f;
        const float label = text(list, fonts_.regular, "Now playing", box.x, y, 25.0f, kAccent);
        text(list, fonts_.semibold, fonts_.semibold.font->fit(playing_now.name, 25.0f, box.w - label - 18.0f),
             box.x + label + 14.0f, y, 25.0f, kInk);
        y += 34.0f;
    }
    if (focus_ != Focus::list || showing_groups() || shown.empty() || section_ == Section::settings)
        return;
    const int index = shown[static_cast<std::size_t>(std::min(list_.focus, static_cast<int>(shown.size()) - 1))];
    if (index == current_)
        return;
    const Channel &channel = catalog_->channels[static_cast<std::size_t>(index)];
    if (current_ >= 0)
    {
        list.rounded_rect({box.x, y, box.w, 2.0f}, 1.0f, Color::rgb(0xffffff, 0.1f));
        y += 64.0f;
    }
    else
        y += 44.0f;
    y = hui::ui::paragraph(list, fonts_.semibold, channel.name, box.x, y, 42.0f, box.w, 50.0f, kInk, 2);
    y += 4.0f;
    const auto line = [&](const std::string &label, const std::string &value)
    {
        if (value.empty())
            return;
        text(list, fonts_.regular, label, box.x, y, 26.0f, kFaint);
        text(list, fonts_.regular, fonts_.regular.font->fit(value, 26.0f, box.w - 160.0f), box.x + 160.0f, y, 26.0f, kSoft);
        y += 40.0f;
    };
    line("Country", catalog_->countries[channel.country].name);
    line("Language", catalog_->language_names(channel, 3));
    line("Category", catalog_->category_names(channel, 3));
    if (channel.geo_blocked)
        line("Region", "May only play in " + catalog_->countries[channel.country].name);
}

void App::draw_search(DrawList &list)
{
    const Rect box{kListArea.x, kListArea.y, kListArea.w, 84.0f};
    const bool typing = focus_ == Focus::keys;
    list.bordered_rect(box, 16.0f, Color::rgb(0xffffff, 0.07f), 2.0f, typing ? kAccent : Color::rgb(0xffffff, 0.12f));
    if (query_.empty())
        text(list, fonts_.regular, "Channel, country, language or category", box.x + 28.0f, box.y + 53.0f, 28.0f, kFaint);
    else
    {
        const float width = text(list, fonts_.semibold, query_, box.x + 28.0f, box.y + 55.0f, 36.0f, kInk);
        if (typing && std::fmod(time_, 1.0f) < 0.6f)
            list.rounded_rect({box.x + 32.0f + width, box.y + 24.0f, 3.0f, 38.0f}, 1.5f, kAccent);
    }
    const float cell = box.w / static_cast<float>(keys::kColumns);
    constexpr float kKeyHeight = 92.0f;
    for (int i = 0; i < keys::kCount; ++i)
    {
        const int row = i / keys::kColumns;
        int column = i % keys::kColumns;
        float span = 1.0f;
        if (i >= keys::kSpace)
        {
            column = 1 + (i - keys::kSpace) * 2;
            span = 2.0f;
        }
        const Rect r{box.x + static_cast<float>(column) * cell + 4.0f, box.y + 110.0f + static_cast<float>(row) * kKeyHeight,
                     cell * span - 8.0f, kKeyHeight - 8.0f};
        const bool lit = typing && i == key_;
        if (lit)
            plate(list, r, true);
        else
            list.rounded_rect(r, 14.0f, Color::rgb(0xffffff, 0.05f));
        text(list, fonts_.semibold, keys::kLabels[i], r.cx(), r.cy() + 11.0f, i >= keys::kSpace ? 27.0f : 33.0f,
             lit ? kPlateInk : kInk, Align::center);
    }
    if (!results_.empty())
        draw_channels(list, results_, list_, {kSideArea.x, kSideArea.y, kSideArea.w, kRow * kRows}, focus_ == Focus::list,
                      false);
    else if (!query_.empty())
    {
        text(list, fonts_.semibold, "No channels found", kSideArea.x + 24.0f, kSideArea.y + 52.0f, 32.0f, kInk);
        text(list, fonts_.regular, "Try fewer letters, or a country's name.", kSideArea.x + 24.0f, kSideArea.y + 94.0f,
             26.0f, kSoft);
    }
}

void App::draw_guide(DrawList &list)
{
    draw_nav(list);
    draw_clock(list, 1920.0f - kEdge, 120.0f, 40.0f);
    const bool active = focus_ == Focus::list && drawer_ == Drawer::none;
    const float title_x = kListArea.x + 24.0f;
    float width = text(list, fonts_.semibold, fonts_.semibold.font->fit(list_title(), 42.0f, 700.0f), title_x, 120.0f,
                       42.0f, kInk);
    const int count = section_ == Section::search ? static_cast<int>(results_.size()) : list_count();
    if (section_ != Section::settings && count > 0)
        text(list, fonts_.regular,
             section_ == Section::search && count >= 300 ? "300+" : std::to_string(count), title_x + width + 20.0f, 120.0f,
             28.0f, kFaint);

    if (section_ == Section::search)
        draw_search(list);
    else if (section_ == Section::settings)
    {
        const std::vector<Option> options = settings_options();
        draw_options(list, options, list_, kListArea, active);
        draw_preview(list);
        const std::string &help = options[static_cast<std::size_t>(std::min(list_.focus, static_cast<int>(options.size()) - 1))].help;
        if (active && !help.empty())
            hui::ui::paragraph(list, fonts_.regular, help, kSideArea.x, current_ >= 0 ? 660.0f : 210.0f, 28.0f, kSideArea.w,
                               40.0f, kSoft, 6);
    }
    else
    {
        if (showing_groups())
            draw_groups(list, group_rows_, *groups(), list_, kListArea, active);
        else
            draw_channels(list, channels_, list_, kListArea, active, true);
        if (list_count() == 0)
        {
            const char *title = "Nothing here yet";
            const char *body = "Channels you watch are kept here.";
            if (section_ == Section::favorites)
                body = "Press Triangle on any channel to keep it here.";
            else if (section_ == Section::country)
            {
                title = "No channels";
                body = "Choose your country in Settings.";
            }
            text(list, fonts_.semibold, title, title_x, kListArea.y + 52.0f, 34.0f, kInk);
            text(list, fonts_.regular, body, title_x, kListArea.y + 98.0f, 27.0f, kSoft);
        }
        draw_preview(list);
    }

    std::vector<Hint> items;
    if (focus_ == Focus::keys)
        items = {{Button::cross, "Type"}, {Button::square, "Delete"}, {Button::triangle, "Space"}, {Button::circle, "Back"}};
    else if (focus_ == Focus::nav)
    {
        items = {{Button::cross, "Open"}};
        if (current_ >= 0)
            items.push_back({Button::circle, "Back to TV"});
    }
    else if (section_ == Section::settings)
        items = {{Button::cross, "Change"}, {Button::circle, "Back"}};
    else if (showing_groups())
        items = {{Button::cross, "Open"}, {Button::l1, "Page", Button::r1}, {Button::l2, "Letter", Button::r2}, {Button::circle, "Back"}};
    else
        items = {{Button::cross, "Watch"},          {Button::square, "Preview"},
                 {Button::triangle, "Favorite"},    {Button::options, "More"},
                 {Button::l1, "Page", Button::r1},  {Button::l2, "Letter", Button::r2},
                 {Button::circle, "Back"}};
    hints(list, items, kNavArea.x + 24.0f, 1032.0f, false);
}

void App::draw_welcome(DrawList &list)
{
    text(list, fonts_.display, "PS5Tv", kEdge + 24.0f, 120.0f, 46.0f, kInk);
    draw_clock(list, 1920.0f - kEdge, 120.0f, 40.0f);
    const float left = kEdge + 24.0f;
    hui::ui::paragraph(list, fonts_.semibold, "Where are you watching from?", left, 420.0f, 64.0f, 640.0f, 76.0f, kInk, 3);
    hui::ui::paragraph(list, fonts_.regular,
                       "Its channels get their own place at the top of the guide. Every other country stays one step away.",
                       left, 600.0f, 30.0f, 620.0f, 44.0f, kSoft, 4);
    std::vector<int> all;
    for (int i = 0; i < static_cast<int>(catalog_->countries.size()); ++i)
        all.push_back(i);
    draw_groups(list, all, catalog_->countries, list_, {900.0f, kListTop, 900.0f, kRow * kRows}, true);
    hints(list, {{Button::cross, "Choose"}, {Button::l1, "Page", Button::r1}, {Button::circle, "Skip"}}, left, 1032.0f, false);
}

void App::draw_banner(DrawList &list, float amount)
{
    const Channel &channel = catalog_->channels[static_cast<std::size_t>(current_)];
    list.push_opacity(amount);
    list.push_transform(1.0f, 0.0f, 0.0f, 0.0f, (1.0f - amount) * 30.0f);
    list.gradient_rect({0.0f, 620.0f, 1920.0f, 490.0f}, 0.0f, Color::rgb(0x07060b, 0.0f), Color::rgb(0x07060b, 0.94f));
    const float left = kEdge + 16.0f;
    const float right = 1920.0f - kEdge - 16.0f;
    float x = left;
    const auto place = std::find(zap_list_.begin(), zap_list_.end(), current_);
    if (place != zap_list_.end())
        x += text(list, fonts_.display, std::to_string(place - zap_list_.begin() + 1), left, 904.0f, 64.0f, kAccent) + 30.0f;
    const bool favorite = state_.is_favorite(channel.id);
    const float name = text(list, fonts_.semibold, fonts_.semibold.font->fit(channel.name, 64.0f, 1300.0f - x), x, 904.0f,
                            64.0f, kInk);
    if (favorite)
        list.star(x + name + 40.0f, 882.0f, 19.0f, kAccent);

    std::string details = meta(channel);
    const std::string languages = catalog_->language_names(channel);
    if (!languages.empty())
        details += "  \xC2\xB7  " + languages;
    text(list, fonts_.regular, fonts_.regular.font->fit(details, 30.0f, 1200.0f), left, 956.0f, 30.0f, kSoft);

    draw_clock(list, right, 904.0f, 64.0f);
    std::string status;
    if (info_.state == PlayState::playing)
    {
        status = info_.has_video ? quality_name(info_.height) : "Sound only";
        if (info_.has_video && info_.fps > 1.0f)
            status += "  \xC2\xB7  " + std::to_string(static_cast<int>(std::lround(info_.fps))) + " fps";
        if (info_.sources > 1)
            status += "  \xC2\xB7  Source " + std::to_string(info_.source + 1) + "/" + std::to_string(info_.sources);
    }
    if (sleep_minutes_ > 0)
        status += (status.empty() ? "Off in " : "  \xC2\xB7  Off in ") +
                  std::to_string(static_cast<int>(std::ceil(sleep_left_ / 60.0f))) + " min";
    text(list, fonts_.regular, status, right, 956.0f, 28.0f, kSoft, Align::right);
    std::vector<Hint> items = {{Button::l1, "Channel", Button::r1},
                               {Button::l2, "Volume", Button::r2},
                               {Button::triangle, favorite ? "Unfavorite" : "Favorite"}};
    if (previous_ >= 0)
        items.push_back({Button::square, "Last channel"});
    items.push_back({Button::options, "Options"});
    items.push_back({Button::circle, "Guide"});
    hints(list, items, left, 1024.0f, false);
    list.pop_transform();
    list.pop_opacity();
}

void App::draw_problem(DrawList &list)
{
    text(list, fonts_.semibold, info_.error, 960.0f, 480.0f, 46.0f, kInk, Align::center);
    const bool skipping = state_.settings.skip_dead && zap_direction_ != 0 && skips_ < 8;
    text(list, fonts_.regular, skipping ? "Going to the next channel" : "Channels come and go. It may be back later.", 960.0f,
         536.0f, 30.0f, kSoft, Align::center);
    if (!skipping)
    {
        const std::vector<Hint> items = {{Button::cross, "Try again"}, {Button::r1, "Next channel"}, {Button::circle, "Guide"}};
        hui::ui::HintLayout layout;
        layout.size = 36.0f;
        layout.text_size = 24.0f;
        layout.item_gap = 34.0f;
        const float width = hui::ui::measure_hints(fonts_, items.data(), static_cast<int>(items.size()), layout);
        hints(list, items, 960.0f - width * 0.5f, 610.0f, false);
    }
}

void App::draw_watch(DrawList &list)
{
    const Rect full{0.0f, 0.0f, 1920.0f, 1080.0f};
    draw_video(list, full, state_.settings.aspect, 0.0f);
    if (current_ < 0)
        return;
    if (info_.state == PlayState::failed && tune_wait_ < 0.0f)
        draw_problem(list);
    else if (info_.state != PlayState::playing || tune_wait_ >= 0.0f)
        draw_spinner(list, 960.0f, 500.0f, 48.0f);
    else if (!info_.has_video)
        text(list, fonts_.semibold, catalog_->channels[static_cast<std::size_t>(current_)].name, 960.0f, 520.0f, 64.0f, kInk,
             Align::center);
    if (banner_amount_ > 0.01f)
        draw_banner(list, banner_amount_);

    if (volume_left_ > 0.0f || muted_)
    {
        const float fade = muted_ ? 1.0f : std::min(1.0f, volume_left_ * 3.0f);
        list.push_opacity(fade);
        const Rect r{1920.0f - kEdge - 380.0f, 56.0f, 380.0f, 76.0f};
        list.rounded_rect(r, 20.0f, kPanel.with_alpha(0.92f));
        text(list, fonts_.semibold, muted_ ? "Muted" : "Volume", r.x + 26.0f, r.y + 48.0f, 27.0f, kInk);
        const Rect bar{r.x + 146.0f, r.cy() - 5.0f, 206.0f, 10.0f};
        list.rounded_rect(bar, 5.0f, Color::rgb(0xffffff, 0.18f));
        if (volume() > 0.0f)
            list.rounded_rect({bar.x, bar.y, std::max(10.0f, bar.w * volume()), bar.h}, 5.0f, kAccent);
        list.pop_opacity();
    }
}

void App::draw_toast(DrawList &list)
{
    if (toast_left_ <= 0.0f || toast_.empty())
        return;
    const float amount = std::min({1.0f, toast_left_ * 4.0f, (3.5f - toast_left_) * 6.0f});
    list.push_opacity(std::max(0.0f, amount));
    const std::string shown = fonts_.semibold.font->fit(toast_, 28.0f, 1300.0f);
    const float width = fonts_.semibold.measure(shown, 28.0f) + 72.0f;
    const Rect r{960.0f - width * 0.5f, 48.0f, width, 72.0f};
    list.shadow({r.x, r.y + 6.0f, r.w, r.h}, 20.0f, 30.0f, Color::rgb(0x000000, 0.5f));
    list.rounded_rect(r, 20.0f, Color::rgb(0x2a2438));
    text(list, fonts_.semibold, shown, 960.0f, r.y + 46.0f, 28.0f, kInk, Align::center);
    list.pop_opacity();
}

void App::draw(Frame &frame)
{
    DrawList &list = frame.scene;
    list.clear();
    frame.backdrop = {};
    if (asleep_)
        return;
    if (screen_ != Screen::watch || catalog_ == nullptr)
    {
        frame.backdrop.mode = hui::gfx::BackdropMode::gradient;
        frame.backdrop.colors[0] = Color::rgb(0x1a1426);
        frame.backdrop.colors[1] = Color::rgb(0x0b0911);
        frame.backdrop.colors[2] = Color::rgb(0x3a1836);
        frame.backdrop.params[0] = 0.85f;
        frame.backdrop.params[1] = 0.0f;
        frame.backdrop.params[2] = 0.5f;
    }
    if (catalog_ == nullptr)
    {
        text(list, fonts_.display, "PS5Tv", 960.0f, 500.0f, 84.0f, kInk, Align::center);
        draw_spinner(list, 960.0f, 610.0f, 34.0f);
        return;
    }
    if (screen_ == Screen::welcome)
        draw_welcome(list);
    else if (screen_ == Screen::guide)
        draw_guide(list);
    else
        draw_watch(list);

    if (drawer_amount_ > 0.01f)
    {
        const bool channels = drawer_shown_ == Drawer::channels;
        const float width = channels ? 860.0f : 720.0f;
        const float away = (1.0f - drawer_amount_) * (width + 40.0f);
        const float x = channels ? -away : 1920.0f - width + away;
        list.rounded_rect({0.0f, 0.0f, 1920.0f, 1080.0f}, 0.0f, Color::rgb(0x07060b, 0.35f * drawer_amount_));
        list.rounded_rect({x, 0.0f, width, 1080.0f}, 0.0f, kPanel.with_alpha(0.96f));
        const float inner = channels ? x + kEdge : x + 40.0f;
        const Rect area{inner, kListTop, width - kEdge - 40.0f, kRow * kRows};
        text(list, fonts_.semibold, channels ? "Channels" : "Options", inner + 24.0f, 120.0f, 42.0f, kInk);
        if (channels)
        {
            draw_channels(list, zap_list_, drawer_list_, area, true, true);
            hints(list, {{Button::cross, "Watch"}, {Button::triangle, "Favorite"}, {Button::circle, "Close"}}, inner + 24.0f,
                  1032.0f, false);
        }
        else
        {
            draw_options(list, channel_options(), drawer_list_, area, true);
            hints(list, {{Button::cross, "Change"}, {Button::circle, "Close"}}, inner + 24.0f, 1032.0f, false);
        }
    }
    draw_toast(list);
}

} // namespace tv
