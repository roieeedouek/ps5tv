// PS5Tv - The interface: drawing (state and input are in app.cpp).
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Laid out on a 1920x1080 canvas for a viewer across the room: nothing under
// 24 px, one bright focus plate, and 64 px clear at the edges for TVs that
// cut the picture off.

#include "tv/app.hpp"

#include "gfx/bidi.hpp"
#include "tv/console.hpp"
#include "tv/texts.hpp"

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

Palette pal; // set by App::draw

constexpr float kEdge = 64.0f;
constexpr float kRow = 82.0f;
constexpr int kRows = 10;
constexpr float kListTop = 172.0f;
const Rect kNavArea{kEdge, kListTop, 330.0f, kRow * kRows};
const Rect kListArea{440.0f, kListTop, 760.0f, kRow * kRows};
const Rect kSideArea{1240.0f, kListTop, 616.0f, 346.5f};

// A check mark in a circle of the given radius; the same way round when mirrored.
void tick(DrawList &list, float cx, float cy, float radius, Color color)
{
    const float side = list.mirror() ? -radius : radius;
    list.line(cx - side * 0.42f, cy + radius * 0.04f, cx - side * 0.1f, cy + radius * 0.36f, radius * 0.2f, color);
    list.line(cx - side * 0.1f, cy + radius * 0.36f, cx + side * 0.46f, cy - radius * 0.32f, radius * 0.2f, color);
}

void plate(DrawList &list, const Rect &r, bool active)
{
    if (active)
    {
        list.shadow({r.x, r.y + 8.0f, r.w, r.h}, 16.0f, 26.0f, Color::rgb(0x000000, 0.45f));
        list.rounded_rect(r, 16.0f, pal.plate);
        return;
    }
    list.rounded_rect(r, 16.0f, Color::rgb(0xffffff, 0.09f));
}

// One line at size, or smaller when it is a little too long, and cut only
// when it is a lot too long. Returns the width.
float shrink(DrawList &list, const hui::ui::FontRef &font, const std::string &value, float x, float baseline, float size,
             float smallest, float room, Color color, Align align = Align::left)
{
    size = std::clamp(size * room / std::max(1.0f, font.measure(value, size)), smallest, size);
    return text(list, font, font.font->fit(value, size, room), x, baseline, size, color, align);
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
    list.arc(cx, cy, radius, radius * 0.16f, time_ * 5.0f, 1.7f, pal.accent);
}

void App::draw_clock(DrawList &list, float right, float baseline, float size)
{
    char value[16];
    std::snprintf(value, sizeof(value), "%d:%02d", hour_, minute_);
    text(list, fonts_.semibold, value, right, baseline, size, pal.ink, Align::right);
}

void App::hints(DrawList &list, std::vector<Tip> items, float x, float cy, float width, bool centered)
{
    if (toast_left_ > 0.0f && screen_ != Screen::watch && cy > 1000.0f)
        return; // the message is in the same place
    hui::ui::HintLayout layout;
    layout.size = 36.0f;
    layout.text_size = 24.0f;
    layout.cy = cy;
    layout.item_gap = 34.0f;
    std::vector<Hint> row;
    float wide = 0.0f;
    const auto measure = [&]
    {
        row.clear();
        for (const Tip &item : items)
            row.push_back({item.button, tr(item.text).c_str(), item.second});
        wide = hui::ui::measure_hints(fonts_, row.data(), static_cast<int>(row.size()), layout);
        return wide <= width;
    };
    while (!measure())
    {
        if (layout.item_gap > 22.0f)
        {
            layout.item_gap -= 4.0f;
            continue;
        }
        const auto spare = std::find_if(items.rbegin(), items.rend(), [](const Tip &item) { return item.spare; });
        if (spare == items.rend())
            break;
        items.erase(std::next(spare).base());
        layout.item_gap = 34.0f;
    }
    hui::ui::GlyphStyle style = hui::ui::GlyphStyle::dark();
    style.label = pal.soft;
    hui::ui::draw_hints(list, fonts_, style, row.data(), static_cast<int>(row.size()),
                        centered ? x - wide * 0.5f : x, false, layout);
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
                        bool active, bool numbered, Mode mode)
{
    const int count = static_cast<int>(channels.size());
    const std::int64_t now = console::unix_time();
    list.push_clip({area.x - 30.0f, area.y - 6.0f, area.w + 60.0f, area.h + 12.0f});
    const int first = std::max(0, static_cast<int>(scroller.top));
    for (int i = first; i < count && i <= first + kRows; ++i)
    {
        const Channel &channel = catalog_->channels[static_cast<std::size_t>(channels[static_cast<std::size_t>(i)])];
        const float y = area.y + (static_cast<float>(i) - scroller.top) * kRow;
        const bool carried =
            mode == Mode::move && i >= move_place_ && i < move_place_ + static_cast<int>(moving_.size());
        const bool focused = i == scroller.focus || carried;
        const bool lit = focused && active;
        const bool on = channels[static_cast<std::size_t>(i)] == current_;
        const bool dead = state_.recently_failed(channel.id, now);
        if (focused)
            plate(list, {area.x, y + 3.0f, area.w, kRow - 6.0f}, active);
        const Color ink = lit ? pal.plate_ink : dead ? pal.faint : pal.ink;
        const Color soft = lit ? pal.plate_soft : pal.faint;
        const Color mark = lit ? pal.plate_mark : pal.accent;
        float left = area.x + 24.0f;
        if (mode == Mode::select)
        {
            const bool chosen = selected_.count(channels[static_cast<std::size_t>(i)]) != 0;
            const float cx = left + 26.0f;
            const float cy = y + kRow * 0.5f;
            if (chosen)
            {
                list.circle(cx, cy, 17.0f, mark);
                tick(list, cx, cy, 17.0f, lit ? pal.plate : pal.plate_ink);
            }
            else
                list.ring(cx, cy, 17.0f, 2.5f, soft);
            left += 72.0f;
        }
        else if (numbered)
        {
            text(list, fonts_.regular, std::to_string(i + 1), left + 58.0f, y + 51.0f, 26.0f, on ? mark : soft,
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
                                  2.0f, mark);
            }
            right -= 46.0f;
        }
        if (state_.is_favorite(channel.id))
        {
            list.star(right - 12.0f, y + kRow * 0.5f, 13.0f, mark);
            right -= 42.0f;
        }
        const char *note = dead ? "mark_offline" : channel.geo_blocked ? "mark_locked" : nullptr;
        if (note != nullptr)
            right -= text(list, fonts_.regular, tr(note), right, y + 50.0f, 24.0f, soft, Align::right) + 20.0f;
        const float room = right - left;
        text(list, fonts_.semibold, fonts_.semibold.font->fit(channel.name, 30.0f, room), left, y + 38.0f, 30.0f, ink);
        text(list, fonts_.regular, fonts_.regular.font->fit(meta(channel), 24.0f, room), left, y + 67.0f, 24.0f, soft);
    }
    list.pop_clip();
    draw_scrollbar(list, scroller, count, area);
}

void App::draw_groups(DrawList &list, const std::vector<int> &indexes, const GroupNames &names,
                      const std::vector<int> &counts, const Scroller &scroller, const Rect &area, bool active)
{
    const int count = static_cast<int>(indexes.size());
    list.push_clip({area.x - 30.0f, area.y - 6.0f, area.w + 60.0f, area.h + 12.0f});
    const int first = std::max(0, static_cast<int>(scroller.top));
    for (int i = first; i < count && i <= first + kRows; ++i)
    {
        const auto group = static_cast<std::size_t>(indexes[static_cast<std::size_t>(i)]);
        const float y = area.y + (static_cast<float>(i) - scroller.top) * kRow;
        const bool lit = i == scroller.focus && active;
        if (i == scroller.focus)
            plate(list, {area.x, y + 3.0f, area.w, kRow - 6.0f}, active);
        text(list, fonts_.semibold, fonts_.semibold.font->fit(names.names[group], 32.0f, area.w - 180.0f),
             area.x + 28.0f, y + 52.0f, 32.0f, lit ? pal.plate_ink : pal.ink);
        text(list, fonts_.regular, std::to_string(counts[group]), area.x + area.w - 28.0f, y + 51.0f, 26.0f,
             lit ? pal.plate_soft : pal.faint, Align::right);
    }
    list.pop_clip();
    draw_scrollbar(list, scroller, count, area);
}

void App::draw_options(DrawList &list, const std::vector<Option> &options, const Scroller &scroller, const Rect &area,
                       bool active)
{
    const int count = static_cast<int>(options.size());
    list.push_clip({area.x - 30.0f, area.y - 6.0f, area.w + 60.0f, area.h + 12.0f});
    const int first = std::max(0, static_cast<int>(scroller.top));
    for (int i = first; i < count && i <= first + kRows; ++i)
    {
        const Option &option = options[static_cast<std::size_t>(i)];
        const float y = area.y + (static_cast<float>(i) - scroller.top) * kRow;
        const bool lit = i == scroller.focus && active;
        const Color ink = lit ? pal.plate_ink : pal.ink;
        const Color mark = lit ? pal.plate_mark : pal.accent;
        if (i == scroller.focus)
            plate(list, {area.x, y + 3.0f, area.w, kRow - 6.0f}, active);
        float right = area.x + area.w - 28.0f;
        const auto arrow = [&](bool forward, Color color)
        {
            list.triangle({right - 14.0f, y + 33.0f, 14.0f, 16.0f}, color, 0.0f, forward ? 1.5708f : -1.5708f);
            right -= 30.0f;
        };
        if (option.checked)
        {
            list.circle(right - 15.0f, y + kRow * 0.5f, 15.0f, mark);
            tick(list, right - 15.0f, y + kRow * 0.5f, 15.0f, lit ? pal.plate : pal.plate_ink);
            right -= 50.0f;
        }
        if (option.opens)
            arrow(true, lit ? mark : pal.faint);
        // A value may take the room its label leaves, and half the row at least.
        const float label = fonts_.semibold.measure(option.label, 30.0f);
        if (!option.value.empty())
        {
            const float room = std::max(area.w * 0.4f, area.w - label - 170.0f);
            const std::string value = fonts_.regular.font->fit(option.value, 28.0f, room);
            if (lit && !option.opens)
                arrow(true, mark);
            const float width =
                text(list, fonts_.regular, value, right, y + 51.0f, 28.0f, lit ? pal.plate_ink : pal.soft, Align::right);
            right -= width + 16.0f;
            if (lit && !option.opens)
                arrow(false, mark);
        }
        shrink(list, fonts_.semibold, option.label, area.x + 28.0f, y + 51.0f, 30.0f, 24.0f, right - area.x - 36.0f, ink);
    }
    list.pop_clip();
    draw_scrollbar(list, scroller, count, area);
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
    text(list, fonts_.display, "PS5Tv", kNavArea.x + 24.0f, 120.0f, 46.0f, pal.ink);
    const std::vector<Section> entries = menu();
    for (std::size_t i = 0; i < entries.size(); ++i)
    {
        const Rect r{kNavArea.x, kNavArea.y + static_cast<float>(i) * kRow, kNavArea.w, kRow - 6.0f};
        const bool here = entries[i] == section_;
        const bool lit = here && focus_ == Focus::nav;
        if (here)
            plate(list, r, lit);
        shrink(list, here ? fonts_.semibold : fonts_.regular, section_name(entries[i]), r.x + 24.0f, r.y + 49.0f, 31.0f, 25.0f,
               r.w - 40.0f, lit ? pal.plate_ink : here ? pal.ink : pal.soft);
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
            text(list, fonts_.regular, fonts_.regular.font->fit(tr(info_.error), 25.0f, box.w - 40.0f), box.cx(),
                 box.cy() + 8.0f, 25.0f, pal.soft, Align::center);
        else if (info_.state != PlayState::playing)
            draw_spinner(list, box.cx(), box.cy(), 34.0f);
        y = box.y + box.h + 44.0f;
        const float label = text(list, fonts_.regular, tr("now_playing"), box.x, y, 25.0f, pal.accent);
        text(list, fonts_.semibold, fonts_.semibold.font->fit(playing_now.name, 25.0f, box.w - label - 18.0f),
             box.x + label + 14.0f, y, 25.0f, pal.ink);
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
    y = hui::ui::paragraph(list, fonts_.semibold, channel.name, box.x, y, 42.0f, box.w, 50.0f, pal.ink, 2);
    y += 4.0f;
    const auto line = [&](const std::string &label, const std::string &value)
    {
        if (value.empty())
            return;
        const float width = std::max(160.0f, text(list, fonts_.regular, label, box.x, y, 26.0f, pal.faint) + 20.0f);
        text(list, fonts_.regular, fonts_.regular.font->fit(value, 26.0f, box.w - width), box.x + width, y, 26.0f, pal.soft);
        y += 40.0f;
    };
    std::string languages;
    for (std::size_t i = 0; i < channel.languages.size() && i < 3; ++i)
        languages += (i > 0 ? ", " : "") + names_.languages.names[channel.languages[i]];
    std::string categories;
    for (std::size_t i = 0, some = 0; i < catalog_->categories.size() && some < 3; ++i)
    {
        if ((channel.categories >> i & 1u) != 0)
            categories += (some++ > 0 ? ", " : "") + names_.categories.names[i];
    }
    line(tr("info_country"), country_name(channel.country));
    line(tr("info_language"), languages);
    line(tr("info_category"), categories);
    if (channel.geo_blocked)
        hui::ui::paragraph(list, fonts_.regular, tr("region_only", {country_name(channel.country)}), box.x, y, 26.0f, box.w,
                           36.0f, pal.soft, 2);
}

void App::draw_search(DrawList &list)
{
    const Rect box{kListArea.x, kListArea.y, kListArea.w, 84.0f};
    const bool typing = focus_ == Focus::keys;
    list.bordered_rect(box, 16.0f, Color::rgb(0xffffff, 0.07f), 2.0f, typing ? pal.accent : Color::rgb(0xffffff, 0.12f));
    if (query_.empty())
        text(list, fonts_.regular, fonts_.regular.font->fit(tr("search_all"), 28.0f, box.w - 56.0f), box.x + 28.0f,
             box.y + 53.0f, 28.0f, pal.faint);
    else
    {
        // The end of a long search stays in view.
        list.push_clip(box.inset(10.0f));
        const float room = box.w - 64.0f;
        const float x = box.x + 28.0f - std::max(0.0f, fonts_.semibold.measure(query_, 36.0f) - room);
        const float width = text(list, fonts_.semibold, query_, x, box.y + 55.0f, 36.0f, pal.ink);
        const bool onward = hui::gfx::bidi::rtl(query_) == list.mirror();
        if (typing && std::fmod(time_, 1.0f) < 0.6f)
            list.rounded_rect({onward ? x + width + 4.0f : x - 7.0f, box.y + 24.0f, 3.0f, 38.0f}, 1.5f, pal.accent);
        list.pop_clip();
    }
    const float cell = box.w / static_cast<float>(keys::kColumns);
    constexpr float kKeyHeight = 88.0f;
    const std::vector<keys::Key> all = keys::layout(script_, list.mirror());
    for (std::size_t i = 0; i < all.size(); ++i)
    {
        const keys::Key &key = all[i];
        const Rect r{box.x + key.x * cell + 4.0f, box.y + 104.0f + static_cast<float>(key.row) * kKeyHeight,
                     cell * key.width - 8.0f, kKeyHeight - 8.0f};
        const bool lit = typing && static_cast<int>(i) == key_;
        if (lit)
            plate(list, r, true);
        else
            list.rounded_rect(r, 14.0f, Color::rgb(0xffffff, 0.05f));
        const std::string &label = key.act == keys::Act::space   ? tr("key_space")
                                   : key.act == keys::Act::erase ? tr("do_delete")
                                   : key.act == keys::Act::clear ? tr("key_clear")
                                                                 : key.label;
        const float size = key.act == keys::Act::letter ? 33.0f : 27.0f;
        text(list, fonts_.semibold, fonts_.semibold.font->fit(label, size, r.w - 8.0f), r.cx(), r.cy() + 11.0f, size,
             lit ? pal.plate_ink : pal.ink, Align::center);
    }
    if (!results_.empty())
        draw_channels(list, results_, list_, {kSideArea.x, kSideArea.y, kSideArea.w, kRow * kRows},
                      focus_ == Focus::list && drawer_ == Drawer::none, false, mode_);
    else if (!query_.empty())
    {
        const float y = hui::ui::paragraph(list, fonts_.semibold, tr("search_nothing", {query_}), kSideArea.x + 24.0f,
                                           kSideArea.y + 52.0f, 32.0f, kSideArea.w - 24.0f, 42.0f, pal.ink, 3);
        hui::ui::paragraph(list, fonts_.regular, tr("search_fewer"), kSideArea.x + 24.0f, y + 6.0f, 26.0f,
                           kSideArea.w - 24.0f, 36.0f, pal.soft, 3);
    }
}

void App::draw_guide(DrawList &list)
{
    draw_nav(list);
    draw_clock(list, 1920.0f - kEdge, 120.0f, 40.0f);
    const bool active = focus_ == Focus::list && drawer_ == Drawer::none;
    const float title_x = kListArea.x + 24.0f;
    float width = text(list, fonts_.semibold, fonts_.semibold.font->fit(list_title(), 42.0f, 700.0f), title_x, 120.0f,
                       42.0f, pal.ink);
    const int count = section_ == Section::search ? static_cast<int>(results_.size()) : list_count();
    if (section_ != Section::settings && count > 0)
        text(list, fonts_.regular,
             mode_ == Mode::select                             ? tr("selected", {std::to_string(selected_.size())})
             : section_ == Section::search && count >= 300 ? "300+"
                                                           : std::to_string(count), title_x + width + 20.0f, 120.0f,
             28.0f, pal.faint);

    if (section_ == Section::search)
        draw_search(list);
    else if (section_ == Section::settings)
    {
        const std::vector<Option> options = settings_options();
        draw_options(list, options, list_, kListArea, active);
        draw_preview(list);
        std::string help;
        if (!options.empty())
            help = options[static_cast<std::size_t>(std::min(list_.focus, static_cast<int>(options.size()) - 1))].help;
        else
            hui::ui::paragraph(list, fonts_.regular,
                               tr(settings_page_ == SettingsPage::hidden_lists ? "no_lists_hidden" : "none_hidden"), title_x,
                               kListArea.y + 46.0f, 28.0f, kListArea.w - 48.0f, 40.0f, pal.soft, 6);
        if (active && !help.empty())
            hui::ui::paragraph(list, fonts_.regular, help, kSideArea.x, current_ >= 0 ? 660.0f : 210.0f, 28.0f, kSideArea.w,
                               40.0f, pal.soft, 6);
    }
    else
    {
        if (showing_groups())
            draw_groups(list, group_rows_, names_of(names_, section_kind()), group_counts_, list_, kListArea, active);
        else
            draw_channels(list, channels_, list_, kListArea, active, true, mode_);
        if (list_count() == 0)
        {
            const char *body = section_ == Section::favorites ? "empty_favorites"
                               : section_ == Section::recent  ? "empty_recents"
                               : section_ == Section::country ? "empty_country"
                                                              : "empty_list";
            text(list, fonts_.semibold, tr("empty_title"), title_x, kListArea.y + 52.0f, 34.0f, pal.ink);
            hui::ui::paragraph(list, fonts_.regular, tr(body), title_x, kListArea.y + 98.0f, 27.0f, kListArea.w - 48.0f,
                               38.0f, pal.soft, 3);
        }
        draw_preview(list);
    }

    std::vector<Tip> items;
    const Tip page{Button::l1, "do_page", Button::r1, true};
    const Tip letter{Button::l2, "do_letter", Button::r2, true};
    const Tip back{Button::circle, "key_back"};
    if (mode_ == Mode::move)
        items = {{Button::cross, "do_drop"}, {Button::triangle, "do_number"}, page, {Button::circle, "cancel"}};
    else if (mode_ == Mode::select)
        items = {{Button::cross, "do_select"}, {Button::options, "do_with_selected"}, page, letter, {Button::circle, "cancel"}};
    else if (focus_ == Focus::keys)
        items = {{Button::cross, "do_type"}, {Button::square, "do_delete"}, {Button::triangle, "key_space"}, back};
    else if (focus_ == Focus::nav)
    {
        items = {{Button::cross, "do_open"}};
        if (current_ >= 0)
            items.push_back({Button::circle, "do_back_tv"});
    }
    else if (section_ == Section::settings)
        items = {{Button::cross, settings_page_ == SettingsPage::hidden_channels || settings_page_ == SettingsPage::hidden_lists
                                     ? "menu_show"
                                 : settings_page_ == SettingsPage::language ? "do_choose"
                                                                            : "do_change"},
                 back};
    else if (showing_groups())
        items = {{Button::cross, "do_open"}, {Button::options, "do_more"}, page, letter, back};
    else
        items = {{Button::cross, "do_watch"},  {Button::square, "do_preview"}, {Button::triangle, "do_favorite"},
                 {Button::options, "do_more"}, page,                           letter,
                 back};
    hints(list, items, kNavArea.x + 24.0f, 1032.0f, 1920.0f - 2.0f * kEdge - 24.0f);
}

void App::draw_welcome(DrawList &list)
{
    text(list, fonts_.display, "PS5Tv", kEdge + 24.0f, 120.0f, 46.0f, pal.ink);
    draw_clock(list, 1920.0f - kEdge, 120.0f, 40.0f);
    const float left = kEdge + 24.0f;
    const float y = hui::ui::paragraph(list, fonts_.semibold, tr("welcome_title"), left, 400.0f, 60.0f, 700.0f, 74.0f, pal.ink, 3);
    hui::ui::paragraph(list, fonts_.regular, tr("welcome_body"), left, y + 20.0f, 30.0f, 660.0f, 44.0f, pal.soft, 5);
    std::vector<int> counts;
    for (const Group &group : catalog_->countries)
        counts.push_back(group.count);
    draw_groups(list, names_.countries.order, names_.countries, counts, list_, {900.0f, kListTop, 900.0f, kRow * kRows}, true);
    hints(list,
          {{Button::cross, "do_choose"},
           {Button::triangle, "set_language"},
           {Button::l1, "do_page", Button::r1, true},
           {Button::circle, "do_skip"}},
          left, 1032.0f, 1700.0f);
}

void App::draw_banner(DrawList &list, float amount)
{
    const Channel &channel = catalog_->channels[static_cast<std::size_t>(current_)];
    list.push_opacity(amount);
    list.push_transform(1.0f, 0.0f, 0.0f, 0.0f, (1.0f - amount) * 30.0f);
    list.gradient_rect({0.0f, 620.0f, 1920.0f, 490.0f}, 0.0f, pal.shade.with_alpha(0.0f), pal.shade.with_alpha(0.94f));
    const float left = kEdge + 16.0f;
    const float right = 1920.0f - kEdge - 16.0f;
    float x = left;
    const auto place = std::find(zap_list_.begin(), zap_list_.end(), current_);
    if (place != zap_list_.end())
        x += text(list, fonts_.display, std::to_string(place - zap_list_.begin() + 1), left, 904.0f, 64.0f, pal.accent) + 30.0f;
    const bool favorite = state_.is_favorite(channel.id);
    const float name = text(list, fonts_.semibold, fonts_.semibold.font->fit(channel.name, 64.0f, 1300.0f - x), x, 904.0f,
                            64.0f, pal.ink);
    if (favorite)
        list.star(x + name + 40.0f, 882.0f, 19.0f, pal.accent);

    std::string details = meta(channel);
    for (std::size_t i = 0; i < channel.languages.size() && i < 2; ++i)
        details += (i == 0 ? "  \xC2\xB7  " : ", ") + names_.languages.names[channel.languages[i]];
    text(list, fonts_.regular, fonts_.regular.font->fit(details, 30.0f, 1200.0f), left, 956.0f, 30.0f, pal.soft);

    draw_clock(list, right, 904.0f, 64.0f);
    std::string status;
    if (info_.state == PlayState::playing)
    {
        status = info_.has_video ? quality_name(info_.height) : tr("sound_only");
        if (info_.has_video && info_.fps > 1.0f)
            status += "  \xC2\xB7  " + tr("frames", {std::to_string(static_cast<int>(std::lround(info_.fps)))});
        if (info_.sources > 1)
            status += "  \xC2\xB7  " + tr("source_number", {std::to_string(info_.source + 1) + "/" + std::to_string(info_.sources)});
    }
    if (sleep_minutes_ > 0)
        status += (status.empty() ? "" : "  \xC2\xB7  ") +
                  tr("off_in", {std::to_string(static_cast<int>(std::ceil(sleep_left_ / 60.0f)))});
    text(list, fonts_.regular, status, right, 956.0f, 28.0f, pal.soft, Align::right);
    std::vector<Tip> items = {{Button::l1, "do_channel", Button::r1},
                              {Button::l2, "volume", Button::r2},
                              {Button::triangle, favorite ? "do_unfavorite" : "do_favorite"}};
    if (previous_ >= 0)
        items.push_back({Button::square, "do_last"});
    items.push_back({Button::options, "menu_options"});
    items.push_back({Button::circle, "do_guide"});
    hints(list, items, left, 1024.0f, right - left);
    list.pop_transform();
    list.pop_opacity();
}

void App::draw_problem(DrawList &list)
{
    shrink(list, fonts_.semibold, tr(info_.error), 960.0f, 480.0f, 46.0f, 30.0f, 1700.0f, pal.ink, Align::center);
    const bool skipping = state_.settings.skip_dead && zap_direction_ != 0 && skips_ < 8;
    text(list, fonts_.regular, tr(skipping ? "going_on" : "come_and_go"), 960.0f, 536.0f, 30.0f, pal.soft, Align::center);
    if (!skipping)
        hints(list, {{Button::cross, "do_try"}, {Button::r1, "next_channel"}, {Button::circle, "do_guide"}}, 960.0f, 610.0f,
              1700.0f, true);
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
        text(list, fonts_.semibold, catalog_->channels[static_cast<std::size_t>(current_)].name, 960.0f, 520.0f, 64.0f, pal.ink,
             Align::center);
    if (banner_amount_ > 0.01f)
        draw_banner(list, banner_amount_);
    if (state_.settings.clock_on_picture && banner_amount_ < 1.0f && volume_left_ <= 0.0f && !muted_)
    {
        list.push_opacity(1.0f - banner_amount_);
        char value[16];
        std::snprintf(value, sizeof(value), "%d:%02d", hour_, minute_);
        const float width = fonts_.semibold.measure(value, 38.0f);
        const Rect r{1920.0f - kEdge - width - 32.0f, 44.0f, width + 32.0f, 58.0f};
        list.rounded_rect(r, 16.0f, pal.shade.with_alpha(0.55f));
        draw_clock(list, r.x + r.w - 16.0f, r.y + 43.0f, 38.0f);
        list.pop_opacity();
    }

    if (volume_left_ > 0.0f || muted_)
    {
        const float fade = muted_ ? 1.0f : std::min(1.0f, volume_left_ * 3.0f);
        list.push_opacity(fade);
        const Rect r{1920.0f - kEdge - 380.0f, 56.0f, 380.0f, 76.0f};
        list.rounded_rect(r, 20.0f, pal.panel.with_alpha(0.92f));
        const std::string &label = tr(muted_ ? "muted" : "volume");
        const float taken = text(list, fonts_.semibold, label, r.x + 26.0f, r.y + 48.0f, 27.0f, pal.ink);
        const float bar_x = std::max(146.0f, taken + 46.0f);
        const Rect bar{r.x + bar_x, r.cy() - 5.0f, r.w - bar_x - 28.0f, 10.0f};
        list.rounded_rect(bar, 5.0f, Color::rgb(0xffffff, 0.18f));
        if (volume() > 0.0f)
            list.rounded_rect({bar.x, bar.y, std::max(10.0f, bar.w * volume()), bar.h}, 5.0f, pal.accent);
        list.pop_opacity();
    }
}

void App::draw_number(DrawList &list)
{
    list.rounded_rect({0.0f, 0.0f, 1920.0f, 1080.0f}, 0.0f, pal.shade.with_alpha(0.6f));
    const Rect card{560.0f, 330.0f, 800.0f, 420.0f};
    list.shadow({card.x, card.y + 10.0f, card.w, card.h}, 28.0f, 40.0f, Color::rgb(0x000000, 0.6f));
    list.rounded_rect(card, 28.0f, pal.toast);
    text(list, fonts_.semibold, tr("do_number"), 960.0f, card.y + 72.0f, 38.0f, pal.ink, Align::center);
    const bool mirror = list.mirror();
    list.set_mirror(false); // numbers read from left to right everywhere
    const int count = static_cast<int>(number_.digits.size());
    const float width = 96.0f;
    const float gap = 16.0f;
    float x = 960.0f - (static_cast<float>(count) * (width + gap) - gap) * 0.5f;
    for (int i = 0; i < count; ++i, x += width + gap)
    {
        const Rect r{x, card.y + 150.0f, width, 120.0f};
        const bool lit = i == number_.at;
        if (lit)
        {
            plate(list, r, true);
            list.triangle({r.cx() - 13.0f, r.y - 28.0f, 26.0f, 16.0f}, pal.accent);
            list.triangle({r.cx() - 13.0f, r.y + r.h + 12.0f, 26.0f, 16.0f}, pal.accent, 0.0f, 3.14159f);
        }
        else
            list.rounded_rect(r, 16.0f, Color::rgb(0xffffff, 0.07f));
        text(list, fonts_.semibold, std::to_string(number_.digits[static_cast<std::size_t>(i)]), r.cx(), r.y + 85.0f, 72.0f,
             lit ? pal.plate_ink : pal.ink, Align::center);
    }
    text(list, fonts_.regular, "1\xE2\x80\x93" + std::to_string(number_.count), 960.0f, card.y + 338.0f, 26.0f, pal.faint,
         Align::center);
    list.set_mirror(mirror);
    hints(list, {{Button::cross, "do_go"}, {Button::dpad, "do_digit"}, {Button::circle, "cancel"}}, 960.0f, card.y + 382.0f,
          card.w - 60.0f, true);
}

void App::draw_toast(DrawList &list)
{
    if (toast_left_ <= 0.0f || toast_.empty())
        return;
    const float amount = std::min({1.0f, toast_left_ * 4.0f, (3.5f - toast_left_) * 6.0f});
    list.push_opacity(std::max(0.0f, amount));
    const std::string shown = fonts_.semibold.font->fit(toast_, 28.0f, 1300.0f);
    const float width = fonts_.semibold.measure(shown, 28.0f) + 72.0f;
    // Clear of the title in the guide, and of the banner over the picture.
    const Rect r{960.0f - width * 0.5f, screen_ == Screen::watch ? 48.0f : 990.0f, width, 72.0f};
    list.shadow({r.x, r.y + 6.0f, r.w, r.h}, 20.0f, 30.0f, Color::rgb(0x000000, 0.5f));
    list.rounded_rect(r, 20.0f, pal.toast);
    text(list, fonts_.semibold, shown, 960.0f, r.y + 46.0f, 28.0f, pal.ink, Align::center);
    list.pop_opacity();
}

void App::draw(Frame &frame)
{
    DrawList &list = frame.scene;
    list.clear();
    list.set_mirror(texts_language().rtl);
    const Settings &s = state_.settings;
    pal = palette(kThemes[theme_index(s.theme)], s.pure_black, s.colorful);
    frame.backdrop = {};
    if (asleep_)
        return;
    if (screen_ != Screen::watch || catalog_ == nullptr)
    {
        frame.backdrop.mode = hui::gfx::BackdropMode::gradient;
        frame.backdrop.colors[0] = pal.backdrop[0];
        frame.backdrop.colors[1] = pal.backdrop[1];
        frame.backdrop.colors[2] = pal.backdrop[2];
        frame.backdrop.params[0] = 0.85f;
        frame.backdrop.params[1] = 0.0f;
        frame.backdrop.params[2] = 0.5f;
    }
    if (catalog_ == nullptr)
    {
        text(list, fonts_.display, "PS5Tv", 960.0f, 500.0f, 84.0f, pal.ink, Align::center);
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
        list.rounded_rect({0.0f, 0.0f, 1920.0f, 1080.0f}, 0.0f, pal.shade.with_alpha(0.35f * drawer_amount_));
        list.rounded_rect({x, 0.0f, width, 1080.0f}, 0.0f, pal.panel.with_alpha(0.96f));
        const float inner = channels ? x + kEdge : x + 40.0f;
        const Rect area{inner, kListTop, width - kEdge - 40.0f, kRow * kRows};
        const float room = width - kEdge - 40.0f;
        if (channels)
        {
            text(list, fonts_.semibold, tr("do_channels"), inner + 24.0f, 120.0f, 42.0f, pal.ink);
            draw_channels(list, zap_list_, drawer_list_, area, true, true);
            hints(list, {{Button::cross, "do_watch"}, {Button::triangle, "do_favorite"}, {Button::circle, "do_close"}},
                  inner + 24.0f, 1032.0f, room);
        }
        else
        {
            shrink(list, fonts_.semibold, drawer_title(), inner + 24.0f, 120.0f, 42.0f, 30.0f, room - 40.0f, pal.ink);
            draw_options(list, drawer_options(), drawer_list_, area, true);
            hints(list, {{Button::cross, "do_choose"}, {Button::circle, pages_.size() > 1 ? "key_back" : "do_close"}},
                  inner + 24.0f, 1032.0f, room);
        }
    }
    if (number_.open)
        draw_number(list);
    draw_toast(list);
}

} // namespace tv
