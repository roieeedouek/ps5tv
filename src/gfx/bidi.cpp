// PS5Tv - Right-to-left text: the order glyphs are drawn in, and joined Arabic letters.
// SPDX-License-Identifier: GPL-3.0-or-later

#include "gfx/bidi.hpp"

#include "gfx/font.hpp"

#include <algorithm>
#include <iterator>

namespace hui::gfx::bidi
{

namespace
{

enum class Kind : std::uint8_t
{
    l,   // left-to-right letter
    r,   // Hebrew
    al,  // Arabic letter
    en,  // European digit
    an,  // Arabic digit
    es,  // plus, minus
    et,  // percent, currency
    cs,  // comma, colon, full stop, slash
    nsm, // vowel sign
    on,  // everything neutral, spaces included
    isolate,
    pop,
    skip, // marks that draw nothing
};

struct Item
{
    std::uint32_t c;
    Kind kind;  // changes while the rules run
    Kind first; // as written
    int level = 0;
};

constexpr std::uint32_t kLri = 0x2066, kRli = 0x2067, kFsi = 0x2068, kPdi = 0x2069;

Kind kind_of(std::uint32_t c)
{
    if (c < 0x80)
    {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))
            return Kind::l;
        if (c >= '0' && c <= '9')
            return Kind::en;
        if (c == '+' || c == '-')
            return Kind::es;
        if (c == '#' || c == '$' || c == '%')
            return Kind::et;
        if (c == ',' || c == '.' || c == '/' || c == ':')
            return Kind::cs;
        return Kind::on;
    }
    if (c < 0xC0)
    {
        if (c == 0xAA || c == 0xB5 || c == 0xBA)
            return Kind::l;
        if (c == 0xB2 || c == 0xB3 || c == 0xB9)
            return Kind::en;
        if (c == 0xA0)
            return Kind::cs;
        return (c >= 0xA2 && c <= 0xA5) || c == 0xB0 || c == 0xB1 ? Kind::et : Kind::on;
    }
    if (c == 0xD7 || c == 0xF7)
        return Kind::on;
    if (c >= 0x300 && c < 0x370)
        return Kind::nsm;
    if (c >= 0x590 && c < 0x600)
        return (c >= 0x591 && c <= 0x5BD) || c == 0x5BF || c == 0x5C1 || c == 0x5C2 || c == 0x5C4 || c == 0x5C5 ||
                       c == 0x5C7
                   ? Kind::nsm
                   : Kind::r;
    if (c >= 0x600 && c < 0x780)
    {
        if (c <= 0x605 || (c >= 0x660 && c <= 0x669) || c == 0x66B || c == 0x66C || c == 0x6DD)
            return Kind::an;
        if (c >= 0x6F0 && c <= 0x6F9)
            return Kind::en;
        if (c == 0x60C)
            return Kind::cs;
        if (c == 0x609 || c == 0x60A || c == 0x66A)
            return Kind::et;
        if ((c >= 0x610 && c <= 0x61A) || (c >= 0x64B && c <= 0x65F) || c == 0x670 || (c >= 0x6D6 && c <= 0x6DC) ||
            (c >= 0x6DF && c <= 0x6E4) || c == 0x6E7 || c == 0x6E8 || (c >= 0x6EA && c <= 0x6ED))
            return Kind::nsm;
        return (c >= 0x606 && c <= 0x60F && c != 0x608 && c != 0x60B && c != 0x60D) || c == 0x6DE || c == 0x6E9
                   ? Kind::on
                   : Kind::al;
    }
    if (c == 0x200E)
        return Kind::l;
    if (c == 0x200F)
        return Kind::r;
    if (c >= kLri && c <= kFsi)
        return Kind::isolate;
    if (c == kPdi)
        return Kind::pop;
    if (c == 0x200B || c == 0x200C || c == 0x200D || c == 0xFEFF || (c >= 0x202A && c <= 0x202E))
        return Kind::skip;
    if (c >= 0x20A0 && c < 0x20D0)
        return Kind::et;
    if ((c >= 0x2030 && c <= 0x2034) || c == 0x2212)
        return c == 0x2212 ? Kind::es : Kind::et;
    if (c == 0x202F || c == 0x2044)
        return Kind::cs;
    if (c >= 0x2000 && c < 0x2C00)
        return Kind::on;
    if (c >= 0xFB1D && c < 0xFB50)
        return Kind::r;
    if ((c >= 0xFB50 && c < 0xFE00) || (c >= 0xFE70 && c < 0xFEFF))
        return Kind::al;
    return Kind::l;
}

std::vector<Item> items_of(std::string_view text)
{
    std::vector<Item> out;
    for (std::size_t at = 0; at < text.size();)
    {
        const std::uint32_t c = next_codepoint(text, &at);
        const Kind kind = kind_of(c);
        if (kind != Kind::skip)
            out.push_back({c, kind, kind});
    }
    return out;
}

// Just past the PDI that closes the isolate opened at `at`, or the end.
std::size_t isolate_end(const std::vector<Item> &items, std::size_t at, std::size_t end)
{
    int depth = 0;
    for (; at < end; ++at)
    {
        if (items[at].first == Kind::isolate)
            ++depth;
        else if (items[at].first == Kind::pop && --depth == 0)
            return at + 1;
    }
    return end;
}

bool first_strong_rtl(const std::vector<Item> &items, std::size_t begin, std::size_t end)
{
    for (std::size_t i = begin; i < end;)
    {
        switch (items[i].first)
        {
        case Kind::l:
            return false;
        case Kind::r:
        case Kind::al:
            return true;
        case Kind::isolate:
            i = isolate_end(items, i, end);
            break;
        default:
            ++i;
        }
    }
    return false;
}

std::uint32_t mirrored(std::uint32_t c)
{
    static constexpr std::uint32_t pairs[][2] = {{'(', ')'},       {'<', '>'},       {'[', ']'},
                                                 {'{', '}'},       {0xAB, 0xBB},     {0x2039, 0x203A},
                                                 {0x2264, 0x2265}, {0x2329, 0x232A}, {0x3008, 0x3009}};
    for (const auto &pair : pairs)
    {
        if (c == pair[0])
            return pair[1];
        if (c == pair[1])
            return pair[0];
    }
    return c;
}

// Rules W1 to W7, N0 to N2 and I1, I2 for one isolating run sequence: the
// items of [begin, end) outside nested isolates, which then get their own turn.
void resolve(std::vector<Item> &items, std::size_t begin, std::size_t end, int level)
{
    std::vector<Item *> run;
    struct Nested
    {
        std::size_t begin, end;
        bool rtl;
    };
    std::vector<Nested> nested;
    for (std::size_t i = begin; i < end;)
    {
        Item &item = items[i];
        run.push_back(&item);
        if (item.first != Kind::isolate)
        {
            ++i;
            continue;
        }
        const std::size_t after = isolate_end(items, i, end);
        const bool closed = items[after - 1].first == Kind::pop && after - 1 > i;
        const std::size_t inside = closed ? after - 1 : after;
        nested.push_back({i + 1, inside, item.c == kRli || (item.c == kFsi && first_strong_rtl(items, i + 1, inside))});
        i = inside; // the PDI, if any, is part of this sequence
    }
    const Kind direction = level % 2 != 0 ? Kind::r : Kind::l;
    const std::size_t count = run.size();
    // Isolate controls are neutral, except that a vowel sign after one is too.
    Kind previous = direction;
    for (Item *item : run) // W1
    {
        if (item->kind == Kind::nsm)
            item->kind = previous == Kind::isolate || previous == Kind::pop ? Kind::on : previous;
        previous = item->kind;
    }
    for (Item *item : run)
    {
        if (item->kind == Kind::isolate || item->kind == Kind::pop)
            item->kind = Kind::on;
    }
    Kind strong = direction;
    for (Item *item : run) // W2, W3
    {
        if (item->kind == Kind::l || item->kind == Kind::r || item->kind == Kind::al)
            strong = item->kind;
        else if (item->kind == Kind::en && strong == Kind::al)
            item->kind = Kind::an;
    }
    for (Item *item : run)
    {
        if (item->kind == Kind::al)
            item->kind = Kind::r;
    }
    for (std::size_t i = 1; i + 1 < count; ++i) // W4
    {
        const Kind before = run[i - 1]->kind;
        if (before != run[i + 1]->kind)
            continue;
        if (before == Kind::en && (run[i]->kind == Kind::es || run[i]->kind == Kind::cs))
            run[i]->kind = Kind::en;
        else if (before == Kind::an && run[i]->kind == Kind::cs)
            run[i]->kind = Kind::an;
    }
    for (std::size_t i = 0; i < count;) // W5, W6
    {
        if (run[i]->kind != Kind::et)
        {
            ++i;
            continue;
        }
        std::size_t last = i;
        while (last < count && run[last]->kind == Kind::et)
            ++last;
        const bool number = (i > 0 && run[i - 1]->kind == Kind::en) || (last < count && run[last]->kind == Kind::en);
        for (; i < last; ++i)
            run[i]->kind = number ? Kind::en : Kind::on;
    }
    strong = direction;
    for (Item *item : run) // W6, W7
    {
        if (item->kind == Kind::es || item->kind == Kind::cs)
            item->kind = Kind::on;
        else if (item->kind == Kind::l || item->kind == Kind::r)
            strong = item->kind;
        else if (item->kind == Kind::en && strong == Kind::l)
            item->kind = Kind::l;
    }
    // Numbers count as right-to-left beside neutrals.
    const auto side = [](Kind kind) { return kind == Kind::en || kind == Kind::an ? Kind::r : kind; };
    // N0: a pair of brackets goes with what is inside it.
    std::vector<std::pair<std::size_t, std::size_t>> pairs;
    std::vector<std::size_t> open;
    for (std::size_t i = 0; i < count; ++i)
    {
        const std::uint32_t c = run[i]->c;
        if (run[i]->kind != Kind::on)
            continue;
        if (c == '(' || c == '[' || c == '{')
        {
            if (open.size() == 63)
                break;
            open.push_back(i);
        }
        else if (c == ')' || c == ']' || c == '}')
        {
            for (std::size_t k = open.size(); k-- > 0;)
            {
                if (mirrored(run[open[k]]->c) != c)
                    continue;
                pairs.emplace_back(open[k], i);
                open.resize(k);
                break;
            }
        }
    }
    std::sort(pairs.begin(), pairs.end());
    for (const auto &[first, last] : pairs)
    {
        bool same = false;
        bool other = false;
        for (std::size_t i = first + 1; i < last; ++i)
        {
            const Kind kind = side(run[i]->kind);
            same = same || kind == direction;
            other = other || (kind != direction && (kind == Kind::l || kind == Kind::r));
        }
        if (!same && !other)
            continue;
        Kind chosen = direction;
        if (!same)
        {
            Kind before = direction;
            for (std::size_t i = first; i-- > 0;)
            {
                const Kind kind = side(run[i]->kind);
                if (kind == Kind::l || kind == Kind::r)
                {
                    before = kind;
                    break;
                }
            }
            chosen = before; // the opposite when the text before is, too
        }
        for (const std::size_t at : {first, last})
        {
            run[at]->kind = chosen;
            for (std::size_t i = at + 1; i < count && run[i]->first == Kind::nsm; ++i)
                run[i]->kind = chosen;
        }
    }
    for (std::size_t i = 0; i < count;) // N1, N2
    {
        if (run[i]->kind != Kind::on)
        {
            ++i;
            continue;
        }
        std::size_t last = i;
        while (last < count && run[last]->kind == Kind::on)
            ++last;
        const Kind before = i > 0 ? side(run[i - 1]->kind) : direction;
        const Kind after = last < count ? side(run[last]->kind) : direction;
        for (; i < last; ++i)
            run[i]->kind = before == after ? before : direction;
    }
    for (Item *item : run) // I1, I2
    {
        const bool odd = level % 2 != 0;
        if (item->kind == Kind::r)
            item->level = level + (odd ? 0 : 1);
        else if (item->kind == Kind::l)
            item->level = level + (odd ? 1 : 0);
        else
            item->level = level + (odd ? 1 : 2);
    }
    for (const Nested &inner : nested)
    {
        const int next = inner.rtl ? (level + 1) | 1 : (level + 2) & ~1;
        resolve(items, inner.begin, inner.end, next);
    }
}

// Isolated form of each letter from U+0621 in the presentation forms, and
// whether it joins the letter after it.
struct Shape
{
    std::uint16_t letter;
    std::uint16_t form; // isolated; then final, initial, medial
    bool both;          // has initial and medial forms
};
constexpr Shape kShapes[] = {
    {0x621, 0xFE80, false}, {0x622, 0xFE81, false}, {0x623, 0xFE83, false}, {0x624, 0xFE85, false},
    {0x625, 0xFE87, false}, {0x626, 0xFE89, true},  {0x627, 0xFE8D, false}, {0x628, 0xFE8F, true},
    {0x629, 0xFE93, false}, {0x62A, 0xFE95, true},  {0x62B, 0xFE99, true},  {0x62C, 0xFE9D, true},
    {0x62D, 0xFEA1, true},  {0x62E, 0xFEA5, true},  {0x62F, 0xFEA9, false}, {0x630, 0xFEAB, false},
    {0x631, 0xFEAD, false}, {0x632, 0xFEAF, false}, {0x633, 0xFEB1, true},  {0x634, 0xFEB5, true},
    {0x635, 0xFEB9, true},  {0x636, 0xFEBD, true},  {0x637, 0xFEC1, true},  {0x638, 0xFEC5, true},
    {0x639, 0xFEC9, true},  {0x63A, 0xFECD, true},  {0x641, 0xFED1, true},  {0x642, 0xFED5, true},
    {0x643, 0xFED9, true},  {0x644, 0xFEDD, true},  {0x645, 0xFEE1, true},  {0x646, 0xFEE5, true},
    {0x647, 0xFEE9, true},  {0x648, 0xFEED, false}, {0x649, 0xFEEF, false}, {0x64A, 0xFEF1, true},
    {0x67E, 0xFB56, true},  {0x686, 0xFB7A, true},  {0x698, 0xFB8A, false}, {0x6A9, 0xFB8E, true},
    {0x6AF, 0xFB92, true},  {0x6CC, 0xFBFC, true}};

const Shape *shape_of(std::uint32_t c)
{
    const auto found = std::lower_bound(std::begin(kShapes), std::end(kShapes), c,
                                        [](const Shape &shape, std::uint32_t value) { return shape.letter < value; });
    return found != std::end(kShapes) && found->letter == c ? found : nullptr;
}

// Runs on the text as written, after vowel signs are gone.
void join_letters(std::vector<Item> &items)
{
    std::vector<Item> out;
    out.reserve(items.size());
    const auto joins_next = [&](const Item &item)
    {
        const Shape *shape = shape_of(item.c);
        return item.c == 0x640 || (shape != nullptr && shape->both);
    };
    const auto joins_previous = [&](const Item &item)
    { return item.c == 0x640 || (item.c != 0x621 && shape_of(item.c) != nullptr); };
    bool connected = false; // the letter before reaches this one
    for (std::size_t i = 0; i < items.size(); ++i)
    {
        Item item = items[i];
        const Shape *shape = shape_of(item.c);
        const bool from = connected && joins_previous(item);
        if (item.c == 0x644 && i + 1 < items.size())
        {
            // Lam and alef are one sign.
            const std::uint32_t alef = items[i + 1].c;
            const std::uint32_t form = alef == 0x622   ? 0xFEF5
                                       : alef == 0x623 ? 0xFEF7
                                       : alef == 0x625 ? 0xFEF9
                                       : alef == 0x627 ? 0xFEFB
                                                       : 0;
            if (form != 0)
            {
                item.c = form + (from ? 1 : 0);
                out.push_back(item);
                ++i;
                connected = false;
                continue;
            }
        }
        const bool to = joins_next(item) && i + 1 < items.size() && joins_previous(items[i + 1]);
        if (shape != nullptr)
            item.c = shape->form + (from ? (to ? 3u : 1u) : (to ? 2u : 0u));
        out.push_back(item);
        connected = to;
    }
    items = std::move(out);
}

} // namespace

bool needed(std::string_view text)
{
    for (std::size_t at = 0; at < text.size();)
    {
        // Latin, Greek and Cyrillic end below 0xD6; the marks start with 0xE2.
        if (static_cast<unsigned char>(text[at]) < 0xD6)
        {
            ++at;
            continue;
        }
        const std::uint32_t c = next_codepoint(text, &at);
        const Kind kind = kind_of(c);
        if (kind == Kind::r || kind == Kind::al || kind == Kind::an || kind == Kind::nsm || kind == Kind::isolate ||
            kind == Kind::pop || kind == Kind::skip || c == 0x200E)
            return true;
    }
    return false;
}

bool rtl(std::string_view text)
{
    const std::vector<Item> items = items_of(text);
    return first_strong_rtl(items, 0, items.size());
}

std::vector<std::uint32_t> visual(std::string_view text, bool join)
{
    std::vector<Item> items = items_of(text);
    const int base = first_strong_rtl(items, 0, items.size()) ? 1 : 0;
    // A PDI without its opener is neutral; resolve() handles it as such.
    resolve(items, 0, items.size(), base);
    // L1: spaces at the end of the line go with the line.
    for (std::size_t i = items.size(); i-- > 0;)
    {
        const std::uint32_t c = items[i].c;
        if (c != ' ' && items[i].first != Kind::isolate && items[i].first != Kind::pop)
            break;
        items[i].level = base;
    }
    items.erase(std::remove_if(items.begin(), items.end(),
                               [](const Item &item)
                               {
                                   return item.first == Kind::isolate || item.first == Kind::pop ||
                                          (item.first == Kind::nsm && item.c >= 0x590) || item.c == 0x200E ||
                                          item.c == 0x200F;
                               }),
                items.end());
    if (join)
        join_letters(items);
    int highest = 0;
    for (const Item &item : items)
        highest = std::max(highest, item.level);
    for (int level = highest; level > 0; --level) // L2
    {
        for (std::size_t i = 0; i < items.size();)
        {
            if (items[i].level < level)
            {
                ++i;
                continue;
            }
            std::size_t last = i;
            while (last < items.size() && items[last].level >= level)
                ++last;
            std::reverse(items.begin() + static_cast<std::ptrdiff_t>(i), items.begin() + static_cast<std::ptrdiff_t>(last));
            i = last;
        }
    }
    std::vector<std::uint32_t> out;
    out.reserve(items.size());
    for (const Item &item : items)
        out.push_back(item.level % 2 != 0 ? mirrored(item.c) : item.c); // L4
    return out;
}

std::string isolate(std::string_view text)
{
    return "\xE2\x81\xA8" + std::string(text) + "\xE2\x81\xA9";
}

} // namespace hui::gfx::bidi
