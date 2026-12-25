// PS5Tv - Plays one live stream at a time: network, decoding, sync, recovery.
// SPDX-License-Identifier: GPL-3.0-or-later
//
// play() returns at once. Each channel gets a session of its own with three
// threads (network, picture, sound); changing channel abandons the old session,
// which winds down by itself, so a slow server never holds up the next one.

#pragma once

#include "audio/stream_ring.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

struct AVFrame;

namespace tv
{

enum class PlayState : int
{
    idle,
    opening,
    buffering,
    playing,
    failed,
};

struct PlayInfo
{
    PlayState state = PlayState::idle;
    std::string error;          // for the viewer, when failed
    int source = 0;             // which of the channel's addresses is playing
    int sources = 0;
    int width = 0;              // of the picture being decoded
    int height = 0;
    float fps = 0.0f;
    bool interlaced = false;
    bool has_video = false;
    bool has_audio = false;
    std::string video_codec;
    std::string audio_codec;
    std::vector<int> heights;   // qualities offered, best first; empty: only one
    std::vector<std::string> audio_tracks;
    int audio_track = 0;
    float buffered = 0.0f;      // seconds ready to play
    int stalls = 0;
};

struct PlayRequest
{
    std::vector<std::string> urls;
    int first_source = 0;
    int max_height = 1080;
    // The viewer chose this quality: it isn't lowered on a slow connection.
    bool fixed_quality = false;
    int audio_track = -1; // -1: the stream's default
};

class Player
{
  public:
    // Sound goes into ring as 48 kHz stereo; the mixer reads it.
    explicit Player(hui::audio::StreamRing &ring);
    ~Player();
    Player(const Player &) = delete;
    Player &operator=(const Player &) = delete;

    void play(const PlayRequest &request);
    void stop();
    void set_level_volume(bool on);

    PlayInfo info() const;
    // Call once per screen frame. Gives the picture to show from now on, or
    // null to keep the current one. The caller frees it with free_frame().
    AVFrame *next_frame(std::int64_t now_us);
    static void free_frame(AVFrame *frame);

  private:
    struct Output;
    struct Session;
    std::shared_ptr<Output> output_;
    std::shared_ptr<Session> session_;
};

} // namespace tv
