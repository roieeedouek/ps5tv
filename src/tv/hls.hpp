// PS5Tv - Reading HLS master playlists: picture sizes and audio languages.
// SPDX-License-Identifier: GPL-3.0-or-later
//
// FFmpeg opens and probes every quality of a master playlist before it shows
// anything, which takes many seconds. The player reads the master itself,
// picks one quality, and hands FFmpeg a master that lists only that one.

#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace tv::hls
{

struct Variant
{
    std::string url;
    long bandwidth = 0;
    int width = 0;
    int height = 0;
    std::string codecs;
    std::string audio_group;
};

struct Rendition
{
    std::string group;
    std::string name;
    std::string language;
    std::string url; // empty: the sound is inside the picture's stream
    bool is_default = false;
};

struct Master
{
    std::vector<Variant> variants; // best first
    std::vector<Rendition> audio;
};

bool is_playlist(std::string_view text);
bool is_master(std::string_view text);
Master parse_master(std::string_view text, const std::string &base_url);
std::string resolve(const std::string &base, const std::string &reference);

// The best variant no taller than max_height, or the smallest one there is.
// Variants without a size count by their bandwidth. -1 when there are none.
int pick(const Master &master, int max_height);

// The renditions a variant can play, in playlist order.
std::vector<int> audio_choices(const Master &master, int variant);
// A master playlist with one variant and at most one audio rendition
// (audio -1: none listed).
std::string single(const Master &master, int variant, int audio);

} // namespace tv::hls
