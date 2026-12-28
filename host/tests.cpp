// PS5Tv - Unit tests for the parts without a screen. Exits 1 if any fails.
// SPDX-License-Identifier: GPL-3.0-or-later

#include "audio/stream_ring.hpp"
#include "core/save_file.hpp"
#include "gfx/bidi.hpp"
#include "gfx/font.hpp"
#include "tv/catalog.hpp"
#include "tv/hls.hpp"
#include "tv/keys.hpp"
#include "tv/lists.hpp"
#include "tv/store.hpp"
#include "tv/texts.hpp"
#include "tv/theme.hpp"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <map>
#include <regex>
#include <set>

namespace
{

int g_failed = 0;

#define CHECK(condition)                                                                                               \
    do                                                                                                                 \
    {                                                                                                                  \
        if (!(condition))                                                                                              \
        {                                                                                                              \
            std::printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #condition);                                         \
            ++g_failed;                                                                                                \
        }                                                                                                              \
    } while (false)

const char *const kMaster = "#EXTM3U\r\n"
                            "#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"aud\",NAME=\"English, main\",LANGUAGE=\"en\",URI=\"a/en.m3u8\"\r\n"
                            "#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"aud\",NAME=\"Deutsch\",DEFAULT=YES,URI=\"a/de.m3u8\"\r\n"
                            "#EXT-X-STREAM-INF:BANDWIDTH=800000,RESOLUTION=640x360,CODECS=\"avc1,mp4a\",AUDIO=\"aud\"\r\n"
                            "low.m3u8?k=1\r\n"
                            "#EXT-X-STREAM-INF:BANDWIDTH=9000000,RESOLUTION=3840x2160,AUDIO=\"aud\"\r\n"
                            "https://other.example/uhd.m3u8\r\n"
                            "#EXT-X-STREAM-INF:BANDWIDTH=5000000,RESOLUTION=1920x1080,AUDIO=\"aud\"\r\n"
                            "../hd.m3u8\r\n"
                            "#EXT-X-STREAM-INF:BANDWIDTH=64000,CODECS=\"mp4a.40.2\"\r\n"
                            "sound.m3u8\r\n";

void test_hls()
{
    using namespace tv::hls;
    const Master master = parse_master(kMaster, "https://cdn.example/live/x/master.m3u8?token=a/b");
    CHECK(is_master(kMaster));
    CHECK(!is_master("#EXTM3U\n#EXTINF:4,\na.ts\n"));
    CHECK(master.variants.size() == 4);
    CHECK(master.variants[0].height == 2160);
    CHECK(master.audio.size() == 2 && master.audio[0].name == "English, main");
    CHECK(master.audio[0].url == "https://cdn.example/live/x/a/en.m3u8");
    const int hd = pick(master, 1080);
    CHECK(hd == 1 && master.variants[1].url == "https://cdn.example/live/hd.m3u8");
    CHECK(master.variants[static_cast<std::size_t>(pick(master, 480))].height == 360);
    // Nothing is small enough: the smallest picture, never the sound-only one.
    CHECK(master.variants[static_cast<std::size_t>(pick(master, 100))].height == 360);
    CHECK(audio_choices(master, hd).size() == 2);
    const Master again = parse_master(single(master, hd, 1), "https://x/");
    CHECK(again.variants.size() == 1 && again.variants[0].url == master.variants[1].url);
    CHECK(again.audio.size() == 1 && again.audio[0].url == "https://cdn.example/live/x/a/de.m3u8");
    CHECK(pick(Master{}, 1080) == -1);

    CHECK(resolve("https://a.b/c/d.m3u8", "/e/f.m3u8") == "https://a.b/e/f.m3u8");
    CHECK(resolve("https://a.b/c/d.m3u8", "//z.y/f") == "https://z.y/f");
    CHECK(resolve("https://a.b/c/d.m3u8", "e/./../f.ts?x=../1") == "https://a.b/c/f.ts?x=../1");
    CHECK(resolve("https://a.b", "f.ts") == "https://a.b/f.ts");
    CHECK(resolve("https://a.b/c/d.m3u8?old", "?new") == "https://a.b/c/d.m3u8?new");
    CHECK(resolve("https://a.b/c/", "http://q/") == "http://q/");
}

void test_catalog()
{
    using namespace tv;
    CHECK(fold("\xC3\x89toile TV") == "etoile tv");
    CHECK(fold("\xD0\xA2\xD0\x92") == "\xD1\x82\xD0\xB2");
    const std::string text =
        R"({"format":1,"fetched":5,"countries":[["us","United States"],["il","Israel"]],"languages":[["heb","Hebrew"],["eng","English"]],)"
        R"("categories":[["news","News"],["auto","Auto"]],"channels":[["1","Zed News",0,1,0,[1],["http://a"]],)"
        R"(["2","\u00c9toile",1,2,1,[0,1],["http://b","http://c"]],["3","No stream",0,0,0,[],[]],["4","Newsroom",0,3,0,[1],["http://d"]]]})";
    Catalog catalog;
    std::string error;
    CHECK(parse_catalog(text, &catalog, &error));
    CHECK(catalog.channels.size() == 3);
    CHECK(catalog.channels[0].id == "2");
    const Channel &first = catalog.channels[0];
    CHECK(catalog.countries[first.country].code == "il");
    CHECK(catalog.category_names(first) == "Auto");
    CHECK(catalog.language_names(first) == "Hebrew, English");
    CHECK(catalog.countries[0].name == "Israel" && catalog.countries[0].count == 1);
    CHECK(catalog.find("4") == 1 && catalog.find("9") == -1);
    const std::vector<int> news = search(catalog, "news");
    CHECK(news.size() == 2 && catalog.channels[static_cast<std::size_t>(news[0])].id == "4");
    CHECK(search(catalog, "isr").size() == 1);
    CHECK(search(catalog, "news israel").empty());
    CHECK(search(catalog, " ").empty());
    // Writing and reading again keeps everything.
    Catalog copy;
    CHECK(parse_catalog(write_catalog(catalog), &copy, &error));
    CHECK(write_catalog(copy) == write_catalog(catalog));
    CHECK(!parse_catalog("{\"format\":1}", &copy, &error));
    CHECK(!parse_catalog("[1", &copy, &error));
}

void test_store()
{
    using namespace tv;
    State state;
    state.settings.country = "il";
    state.settings.max_height = 720;
    state.settings.volume = 0.35f;
    state.toggle_favorite("a");
    state.toggle_favorite("b\"");
    state.watched("x");
    state.watched("y");
    state.watched("x");
    state.failed["dead"] = 1000;
    state.hidden.insert("h");
    State copy;
    CHECK(parse_state(write_state(state), &copy));
    CHECK(copy.settings.country == "il" && copy.settings.max_height == 720);
    CHECK(copy.settings.volume > 0.349f && copy.settings.volume < 0.351f);
    CHECK(copy.favorites == state.favorites);
    CHECK(copy.recents.size() == 2 && copy.recents[0] == "x");
    CHECK(copy.hidden.count("h") == 1);
    CHECK(copy.recently_failed("dead", 1100) && !copy.recently_failed("dead", 100000));
    CHECK(!copy.toggle_favorite("a") && copy.favorites.size() == 1);
    CHECK(!parse_state("nonsense", &copy));
}

// What the app wrote before 1.1: everything in it has to survive the update.
void test_old_state()
{
    using namespace tv;
    State state;
    CHECK(parse_state(R"({"country":"il","welcomed":true,"resume_last":false,"hide_geo":true,"skip_dead":false,
        "level_volume":false,"interface_sounds":false,"max_height":2160,"aspect":1,"volume":60,"last_channel":"b",
        "favorites":["c","a","b"],"recents":["b","c"],"hidden":["h","i"],"failed":{"x":5}})",
                      &state));
    CHECK((state.favorites == std::vector<std::string>{"c", "a", "b"}));
    CHECK(state.recents.size() == 2 && state.hidden.size() == 2 && state.last_channel == "b");
    CHECK(state.settings.country == "il" && state.settings.welcomed && !state.settings.resume_last);
    CHECK(state.settings.hide_geo && !state.settings.skip_dead && !state.settings.level_volume);
    CHECK(state.settings.max_height == 2160 && state.settings.aspect == Aspect::zoom);
    // New settings start as the app was.
    CHECK(state.settings.language.empty() && theme_index(state.settings.theme) == 0);
    CHECK(!state.settings.pure_black && !state.settings.colorful && state.settings.up_is_next);
    CHECK(state.hidden_lists.empty() && state.hidden_menu.empty() && state.orders.empty());

    state.settings.language = "he";
    state.settings.theme = "ocean";
    state.settings.up_is_next = false;
    state.hidden_lists = {"country:il", "language:heb"};
    state.hidden_menu = {"recent"};
    state.orders["all"].by_country = true;
    state.orders["country:il"].places = {{"a", 3}, {"q\"", 0}};
    state.orders["empty"];
    State copy;
    CHECK(parse_state(write_state(state), &copy));
    CHECK(copy.settings.language == "he" && copy.settings.theme == "ocean" && !copy.settings.up_is_next);
    CHECK(copy.hidden_lists == state.hidden_lists && copy.hidden_menu == state.hidden_menu);
    CHECK(copy.orders.size() == 2 && copy.orders["all"].by_country);
    CHECK(copy.orders["country:il"].places == state.orders["country:il"].places);
    CHECK(copy.favorites == state.favorites && copy.hidden == state.hidden);
}

void test_lists()
{
    using namespace tv;
    // a..e: a and b in Israel, c to e in the US. Categories: news, music. Languages: heb, eng.
    const std::string text =
        R"({"format":1,"fetched":5,"countries":[["us","United States"],["il","Israel"]],"languages":[["heb","Hebrew"],["eng","English"]],)"
        R"("categories":[["news","News"],["music","Music"]],"channels":[["a","A",1,1,0,[0],["u"]],["b","B",1,3,0,[0,1],["u"]],)"
        R"(["c","C",0,2,0,[1],["u"]],["d","D",0,0,1,[],["u"]],["e","E",0,1,0,[1],["u"]]]})";
    Catalog catalog;
    std::string error;
    CHECK(parse_catalog(text, &catalog, &error));
    const auto names_in = [&](const std::vector<int> &channels)
    {
        std::string out;
        for (const int channel : channels)
            out += catalog.channels[static_cast<std::size_t>(channel)].id;
        return out;
    };
    const auto group = [&](Kind kind, const char *code)
    {
        const std::vector<Group> &all = groups_of(catalog, kind);
        for (std::size_t i = 0; i < all.size(); ++i)
        {
            if (all[i].code == code)
                return static_cast<int>(i);
        }
        return -1;
    };
    State state;
    const auto shown = [&](Kind kind, const char *code)
    { return names_in(group_channels(catalog, Filter(catalog, state), kind, group(kind, code))); };
    CHECK(shown(Kind::none, "") == "abcde" && shown(Kind::country, "il") == "ab" && shown(Kind::language, "eng") == "bce");
    state.hidden_lists = {"country:il"};
    CHECK(shown(Kind::none, "") == "cde");
    CHECK(shown(Kind::country, "il") == "ab"); // opened on purpose, as My country
    CHECK(shown(Kind::category, "news") == "e");
    state.hidden_lists = {"category:music"};
    CHECK(shown(Kind::none, "") == "abde"); // b is news as well, d has no category
    CHECK(shown(Kind::category, "news") == "abe");
    state.hidden_lists = {"language:eng"};
    CHECK(shown(Kind::none, "") == "abd");
    state.hidden_lists.clear();
    state.hidden = {"e"};
    state.settings.hide_geo = true;
    CHECK(shown(Kind::none, "") == "abc" && shown(Kind::country, "us") == "c");

    const Names names = translate(catalog, [](const std::string &) -> const std::string * { return nullptr; });
    const std::vector<int> all = {0, 1, 2, 3, 4};
    Order order;
    CHECK(names_in(arrange(catalog, names, all, order)) == "abcde");
    order.by_country = true;
    CHECK(names_in(arrange(catalog, names, {4, 3, 2, 1, 0}, order)) == "abcde");
    order.by_country = false;
    // Moving gives exactly the order seen, whatever was moved before.
    std::vector<int> list = all;
    const std::vector<std::pair<std::vector<int>, int>> moves = {{{4}, 0}, {{0}, 4}, {{2}, 1}, {{1, 3}, 0}, {{4}, 3}, {{0, 2}, 2}};
    for (const auto &[block, to] : moves)
    {
        list = moved(list, block, to);
        remember(catalog, list, block, &order);
        CHECK(arrange(catalog, names, all, order) == list);
    }
    CHECK(names_in(moved(all, {1, 2}, 99)) == "adebc" && names_in(moved(all, {3}, -5)) == "dabce");
    // One moved channel stays at its number when the list around it changes.
    Order one;
    remember(catalog, moved(all, {4}, 1), {4}, &one);
    CHECK(one.places.size() == 1 && names_in(arrange(catalog, names, {0, 2, 3, 4}, one)) == "aecd");
    CHECK(names_in(arrange(catalog, names, {4}, one)) == "e");
    // Favorites that are hidden or gone from the list keep their places.
    std::vector<std::string> favorites = {"a", "gone", "b", "c"};
    reorder(catalog, {2, 0, 1}, &favorites);
    CHECK((favorites == std::vector<std::string>{"c", "gone", "a", "b"}));
}

std::string utf8(const std::vector<std::uint32_t> &points)
{
    std::string out;
    for (const std::uint32_t c : points)
    {
        if (c < 0x80)
            out += static_cast<char>(c);
        else if (c < 0x800)
            (out += static_cast<char>(0xC0 | (c >> 6))) += static_cast<char>(0x80 | (c & 63));
        else
            ((out += static_cast<char>(0xE0 | (c >> 12))) += static_cast<char>(0x80 | (c >> 6 & 63))) +=
                static_cast<char>(0x80 | (c & 63));
    }
    return out;
}

void test_bidi()
{
    using namespace hui::gfx;
    const auto seen = [](const std::string &text) { return utf8(bidi::visual(text, false)); };
    CHECK(!bidi::needed("Caf\u00e9 \u0420\u043e\u0441\u0441\u0438\u044f \u4e2d \u00b7 \u201cx\u201d\u2026"));
    CHECK(bidi::needed("a \u05d0") && bidi::needed(bidi::isolate("a")));
    CHECK(bidi::rtl("12 \u05d0 b") && !bidi::rtl("b \u05d0") && !bidi::rtl("12"));
    CHECK(!bidi::rtl(bidi::isolate("\u05d0") + " b"));
    // Expected results agree with FriBidi.
    CHECK(seen("abc") == "abc");
    CHECK(seen("\u05d0\u05d1\u05d2 12:30") == "12:30 \u05d2\u05d1\u05d0");
    CHECK(seen("\u05e2\u05e8\u05d5\u05e5 12 (HD)") == "(HD) 12 \u05e5\u05d5\u05e8\u05e2");
    CHECK(seen("BBC \u05d0\u05d1 One") == "BBC \u05d1\u05d0 One");
    CHECK(seen("\u05d0 50% \u05d1") == "\u05d1 50% \u05d0");
    CHECK(seen("\u05d0 (\u05d1)") == "(\u05d1) \u05d0");
    // A name in a sentence of the other direction stays in one piece.
    CHECK(seen("\u05d0: " + bidi::isolate("CNN+ (2)") + ".") == ".CNN+ (2) :\u05d0");
    CHECK(seen("Hidden: " + bidi::isolate("\u05d0 1") + ".") == "Hidden: 1 \u05d0.");
    // Arabic letters join: "bab", lam-alef, a letter alone after one that does not join on.
    CHECK((bidi::visual("\u0628\u0627\u0628") == std::vector<std::uint32_t>{0xFE8F, 0xFE8E, 0xFE91}));
    CHECK((bidi::visual("\u0633\u0644\u0627\u0645") == std::vector<std::uint32_t>{0xFEE1, 0xFEFC, 0xFEB3}));
    CHECK((bidi::visual("\u0644\u0627") == std::vector<std::uint32_t>{0xFEFB}));
    CHECK((bidi::visual("\u0628\u064e\u0628") == std::vector<std::uint32_t>{0xFE90, 0xFE91})); // vowel sign left out
    CHECK((bidi::visual("\u0628 \u0628") == std::vector<std::uint32_t>{0xFE8F, ' ', 0xFE8F}));
}

void test_keys()
{
    using namespace tv;
    for (int script = 0; script < keys::kScriptCount; ++script)
    {
        for (const bool mirrored : {false, true})
        {
            const std::vector<keys::Key> all = keys::layout(script, mirrored);
            CHECK(all.back().act == keys::Act::script && all.back().row <= 6);
            // Every key can be reached from the first one.
            std::set<int> reached = {0};
            std::vector<int> open = {0};
            while (!open.empty())
            {
                const int at = open.back();
                open.pop_back();
                for (const auto &[dx, dy] : {std::pair{1, 0}, {-1, 0}, {0, 1}, {0, -1}})
                {
                    if (const int next = keys::step(all, at, dx, dy); next >= 0 && reached.insert(next).second)
                        open.push_back(next);
                }
            }
            CHECK(reached.size() == all.size());
        }
    }
    CHECK(keys::script_for("he") == 1 && keys::script_for("fr") == 0);
    // Letters written in more than one way are found either way.
    CHECK(fold("\u0415\u0301\u0416") != "" && fold("\u0401\u043b\u043a\u0430") == fold("\u0435\u043b\u043a\u0430"));
    CHECK(fold("\u0623\u062e\u0628\u0627\u0631") == fold("\u0627\u062e\u0628\u0627\u0631"));
}

void test_themes()
{
    using namespace tv;
    for (const Theme &theme : kThemes)
    {
        CHECK(theme_index(theme.code) == static_cast<int>(&theme - kThemes));
        for (const bool black : {false, true})
        {
            for (const bool colorful : {false, true})
            {
                const Palette p = palette(theme, black, colorful);
                CHECK(contrast(p.ink, p.backdrop[2]) > 7.0f && contrast(p.soft, p.backdrop[2]) > 4.5f);
                CHECK(contrast(p.faint, p.backdrop[0]) > 3.0f && contrast(p.ink, p.panel) > 7.0f);
                CHECK(contrast(p.plate_ink, p.plate) > 5.5f && contrast(p.plate_soft, p.plate) > 3.5f);
                CHECK(contrast(p.plate_mark, p.plate) > 2.4f && contrast(p.accent, p.backdrop[2]) > 4.0f);
                CHECK(contrast(p.plate, p.backdrop[2]) > 4.0f && contrast(p.ink, p.toast) > 7.0f);
            }
        }
    }
}

std::string read(const std::string &path)
{
    std::string data;
    CHECK(hui::save::read_file(path, &data, 32u << 20));
    return data;
}

// "key = value" lines of a text file.
std::map<std::string, std::string> pairs_of(const std::string &path)
{
    std::map<std::string, std::string> out;
    const std::string data = read(path);
    for (std::size_t at = 0; at < data.size();)
    {
        const std::size_t end = data.find('\n', at);
        const std::string line = data.substr(at, end - at);
        at = end == std::string::npos ? data.size() : end + 1;
        if (line.empty() || line[0] == '#')
            continue;
        const std::size_t equals = line.find(" = ");
        CHECK(equals != std::string::npos && equals + 3 < line.size());
        CHECK(out.emplace(line.substr(0, equals), line.substr(equals + 3)).second);
    }
    return out;
}

// Run from the project's folder.
void test_texts()
{
    using namespace tv;
    const std::string folder = "assets/languages/";
    const std::map<std::string, std::string> english = pairs_of(folder + "en.txt");
    hui::gfx::Font latin, rtl;
    CHECK(latin.load(read("assets/fonts/inter-regular.huifont")));
    CHECK(rtl.load(read("assets/fonts/hebrew-arabic-regular.huifont")));
    latin.add_fallback(&rtl, 1);
    const auto check_glyphs = [&](const std::string &text)
    {
        for (const std::uint32_t c : hui::gfx::bidi::visual(text))
        {
            if (!latin.has_glyph(c))
            {
                std::printf("no glyph U+%04X in \"%s\"\n", c, text.c_str());
                ++g_failed;
            }
        }
    };
    for (const Language &item : kLanguages)
    {
        const std::map<std::string, std::string> texts = pairs_of(folder + item.code + ".txt");
        CHECK(texts.size() == english.size());
        CHECK(texts.at("name") == item.name);
        for (const auto &[key, value] : english)
        {
            const auto found = texts.find(key);
            if (found == texts.end())
            {
                std::printf("%s lacks %s\n", item.code, key.c_str());
                ++g_failed;
                continue;
            }
            for (const char *hole : {"{1}", "{2}", "{3}"})
                CHECK((value.find(hole) != std::string::npos) == (found->second.find(hole) != std::string::npos));
            check_glyphs(found->second);
        }
        // Buttons side by side need different words.
        CHECK(texts.at("key_clear") != texts.at("do_delete") && texts.at("menu_hide") != texts.at("cancel"));
        CHECK(load_texts("assets/languages", item.code) && texts_language().rtl == item.rtl);
        if (std::string(item.code) == "en")
            continue;
        const std::map<std::string, std::string> names = pairs_of(folder + item.code + ".names.txt");
        CHECK(names.count("country.uk") == 1 && names.count("language.heb") == 1);
        for (const auto &[key, value] : names)
            check_glyphs(value);
    }
    for (int script = 0; script < keys::kScriptCount; ++script)
        check_glyphs(keys::kScripts[script].letters);

    // Every key the code asks for by name exists.
    const std::regex use(R"re("((?:nav|list|menu|set|say|do|key|sort|select|shape|age|ask|help|fail|mark|theme|info|empty|error|welcome|sleep|search|up|next|come|no|off|sound|not|now)_[a-z_]+)")re");
    const std::set<std::string> other = {"no_such"};
    int found = 0;
    for (const auto &file : std::filesystem::directory_iterator("src/tv"))
    {
        const std::string name = file.path().filename().string();
        if (name.rfind("app", 0) != 0 && name != "player.cpp")
            continue;
        const std::string code = read(file.path().string());
        for (std::sregex_iterator at(code.begin(), code.end(), use), end; at != end; ++at)
        {
            const std::string key = (*at)[1];
            ++found;
            if (english.count(key) == 0 && key != "theme_")
            {
                std::printf("%s asks for %s, which no text file has\n", name.c_str(), key.c_str());
                ++g_failed;
            }
        }
    }
    CHECK(found > 100);
    for (const Theme &theme : kThemes)
        CHECK(english.count(std::string("theme_") + theme.code) == 1);

    CHECK(load_texts("assets/languages", "he"));
    CHECK(tr("say_hidden", {"CNN"}).find("\u2068CNN\u2069") != std::string::npos);
    CHECK(load_texts("assets/languages", "en"));
    CHECK(tr("one_of", {"2", "5"}) == "2 of 5" && tr("no key") == "no key");
    CHECK(load_texts("assets/languages", "xx") && std::string(texts_language().code) == "en");

    // Searching works in the viewer's language and in English.
    Catalog catalog;
    std::string error;
    CHECK(parse_catalog(read("assets/catalog.json"), &catalog, &error));
    CHECK(load_texts("assets/languages", "he"));
    const Names names = translate(catalog, [](const std::string &key) { return find_text(key); });
    CHECK(search(catalog, "\u05d9\u05e9\u05e8\u05d0\u05dc", 300, &names).size() > 5);
    CHECK(search(catalog, "israel", 300, &names).size() > 5);
    CHECK(search(catalog, "\u05d9\u05e9\u05e8\u05d0\u05dc", 300).empty());
    CHECK(names.countries.order.size() == catalog.countries.size());
    CHECK(names.countries.names[static_cast<std::size_t>(catalog.country("il"))] == "\u05d9\u05e9\u05e8\u05d0\u05dc");
}

void test_ring()
{
    hui::audio::StreamRing ring(8);
    const float in[16] = {1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8};
    float out[16] = {};
    CHECK(ring.write(in, 6) == 6 && ring.pending() == 6);
    ring.flush();
    CHECK(ring.pending() == 0);
    CHECK(ring.write(in + 12, 2) == 2 && ring.pending() == 2);
    CHECK(ring.read(out, 8) == 2 && out[0] == 7.0f && out[2] == 8.0f);
    CHECK(ring.write(in, 8) == 8);
}

} // namespace

int main()
{
    test_hls();
    test_catalog();
    test_store();
    test_old_state();
    test_lists();
    test_bidi();
    test_keys();
    test_themes();
    test_texts();
    test_ring();
    std::printf(g_failed == 0 ? "all tests passed\n" : "%d checks failed\n", g_failed);
    return g_failed == 0 ? 0 : 1;
}
