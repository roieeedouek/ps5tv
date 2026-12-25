// PS5Tv - Unit tests for the parts without a screen. Exits 1 if any fails.
// SPDX-License-Identifier: GPL-3.0-or-later

#include "audio/stream_ring.hpp"
#include "tv/catalog.hpp"
#include "tv/hls.hpp"
#include "tv/store.hpp"

#include <cstdio>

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
    test_ring();
    std::printf(g_failed == 0 ? "all tests passed\n" : "%d checks failed\n", g_failed);
    return g_failed == 0 ? 0 : 1;
}
