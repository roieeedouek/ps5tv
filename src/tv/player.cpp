// PS5Tv - Plays one live stream at a time: network, decoding, sync, recovery.
// SPDX-License-Identifier: GPL-3.0-or-later

#include "tv/player.hpp"

#include "audio/mixer.hpp"
#include "platform/ps5/system.hpp"
#include "tv/hls.hpp"
#include "tv/http.hpp"
#include "tv/thread.hpp"

extern "C"
{
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <mutex>

namespace tv
{

namespace
{

using hui::sys::monotonic_us;

constexpr std::size_t kFrameQueue = 4;
constexpr std::size_t kMaxQueuedBytes = 64u << 20;
constexpr double kMaxQueuedSeconds = 40.0;
constexpr double kStartSeconds = 0.6;  // buffered before the first sound
constexpr double kResumeSeconds = 2.5; // and after running dry
// Sound still inside the console after it leaves the ring: two grains.
constexpr double kOutputLatency = 0.011;
constexpr std::int64_t kSecond = 1000000;

struct Packets
{
    std::deque<AVPacket *> list;
    std::size_t bytes = 0;
    double seconds = 0.0;

    void push(AVPacket *packet, double duration)
    {
        packet->opaque = nullptr;
        bytes += static_cast<std::size_t>(packet->size);
        seconds += duration;
        durations.push_back(duration);
        list.push_back(packet);
    }
    AVPacket *pop()
    {
        AVPacket *packet = list.front();
        list.pop_front();
        bytes -= static_cast<std::size_t>(packet->size);
        seconds = list.empty() ? 0.0 : seconds - durations.front();
        durations.pop_front();
        return packet;
    }
    void clear()
    {
        while (!list.empty())
        {
            AVPacket *packet = pop();
            av_packet_free(&packet);
        }
    }

  private:
    std::deque<double> durations;
};

struct Picture
{
    AVFrame *frame;
    double pts;
};

// FFmpeg reads the rewritten playlist from memory.
struct Memory
{
    const std::string *data;
    std::size_t at;
};

int read_memory(void *user, std::uint8_t *out, int size)
{
    auto *memory = static_cast<Memory *>(user);
    const std::size_t left = memory->data->size() - memory->at;
    if (left == 0)
        return AVERROR_EOF;
    const std::size_t count = std::min(left, static_cast<std::size_t>(size));
    std::memcpy(out, memory->data->data() + memory->at, count);
    memory->at += count;
    return static_cast<int>(count);
}

bool drawable(int format)
{
    switch (format)
    {
    case AV_PIX_FMT_YUV420P:
    case AV_PIX_FMT_YUVJ420P:
    case AV_PIX_FMT_YUV422P:
    case AV_PIX_FMT_YUVJ422P:
    case AV_PIX_FMT_YUV444P:
    case AV_PIX_FMT_YUVJ444P:
    case AV_PIX_FMT_YUV420P10LE:
        return true;
    default:
        return false;
    }
}

// What a viewer can do something with, instead of a library's message.
std::string friendly(const std::string &reason)
{
    const auto has = [&](const char *word) { return reason.find(word) != std::string::npos; };
    if (has("403") || has("401") || has("451"))
        return "The broadcaster doesn't allow this stream here";
    if (has("404") || has("410"))
        return "This stream has been taken down";
    if (has("resolve") || has("NONAME"))
        return "The broadcaster's server can't be found";
    if (has("timed out") || has("Timeout") || has("timeout"))
        return "The broadcaster's server isn't answering";
    if (has("answered 5"))
        return "The broadcaster's server has a problem";
    return "This stream isn't playing right now";
}

void on_library_log(void *, int level, const char *format, va_list arguments)
{
    static std::atomic<int> lines{0};
    if (level > AV_LOG_ERROR || lines.fetch_add(1) > 400)
        return;
    char text[256];
    std::vsnprintf(text, sizeof(text), format, arguments);
    const std::size_t length = std::strlen(text);
    if (length > 0 && text[length - 1] == '\n')
        text[length - 1] = '\0';
    hui::sys::log("[AV] %s", text);
}

} // namespace

// Where sound goes. Only the newest session may write to it.
struct Player::Output
{
    explicit Output(hui::audio::StreamRing &target) : ring(target)
    {
    }
    hui::audio::StreamRing &ring;
    std::mutex mutex;
    const void *owner = nullptr;
    std::atomic<bool> level{true};
};

struct Player::Session : std::enable_shared_from_this<Session>
{
    enum class Ended
    {
        aborted,
        failed,   // never played, or stopped with an error
        finished, // the server closed the stream
        lower,    // reopen in a lower quality
    };

    Session(std::shared_ptr<Output> output, PlayRequest wanted) : out(std::move(output)), request(std::move(wanted))
    {
        info.state = PlayState::opening;
        info.sources = static_cast<int>(request.urls.size());
        max_height = request.max_height;
    }
    ~Session()
    {
        drop_queues();
    }

    // ---- shared with the player ----
    std::shared_ptr<Output> out;
    const PlayRequest request;
    std::atomic<bool> abort{false};

    std::mutex mutex; // everything below, up to the next heading
    std::condition_variable wake;
    PlayInfo info;
    Packets audio_packets;
    Packets video_packets;
    std::deque<Picture> pictures;
    bool end_of_stream = false;
    bool closing = false; // the decoder threads must leave
    bool buffering = true;
    bool ever_played = false;
    bool has_audio = false;
    bool has_video = false;
    double need_seconds = kStartSeconds;
    std::deque<std::int64_t> stall_times;
    bool want_lower = false;
    bool can_lower = false;
    // The clock: the stream time being heard.
    bool clock_valid = false;
    double clock = 0.0;
    std::int64_t clock_time = 0;
    bool audio_started = false;
    double audio_end = 0.0; // stream time of the last sample in the ring
    double video_shift = 0.0;
    std::int64_t playing_since = 0;
    std::int64_t in_sync_time = 0;
    bool showed_picture = false;

    // ---- network thread only ----
    int max_height = 1080;
    std::atomic<std::int64_t> deadline{0};
    AVFormatContext *format = nullptr;
    http::Client client;

    static int interrupted(void *user)
    {
        const auto *self = static_cast<const Session *>(user);
        return self->abort.load() || monotonic_us() > self->deadline.load() ? 1 : 0;
    }

    void drop_queues()
    {
        audio_packets.clear();
        video_packets.clear();
        for (Picture &picture : pictures)
            av_frame_free(&picture.frame);
        pictures.clear();
    }

    void reset_for_open()
    {
        std::lock_guard<std::mutex> lock(mutex);
        drop_queues();
        end_of_stream = closing = false;
        buffering = true;
        ever_played = false;
        has_audio = has_video = false;
        need_seconds = kStartSeconds;
        stall_times.clear();
        want_lower = can_lower = false;
        clock_valid = false;
        audio_started = false;
        video_shift = 0.0;
        showed_picture = false;
        info.state = PlayState::opening;
    }

    // ---- network thread ----

    void run()
    {
        const int sources = static_cast<int>(request.urls.size());
        int source = sources > 0 ? std::clamp(request.first_source, 0, sources - 1) : 0;
        int misses = 0;
        std::string reason = "no address";
        while (!abort && misses < sources + 1 && sources > 0)
        {
            reset_for_open();
            {
                std::lock_guard<std::mutex> lock(mutex);
                info.source = source;
            }
            const std::int64_t started = monotonic_us();
            const Ended ended = play_source(request.urls[static_cast<std::size_t>(source)], &reason);
            if (abort || ended == Ended::aborted)
                return;
            bool played = false;
            {
                std::lock_guard<std::mutex> lock(mutex);
                played = ever_played;
            }
            hui::sys::log("[TV] source %d ended after %.1f s played=%d: %s", source,
                          static_cast<double>(monotonic_us() - started) / 1e6, played ? 1 : 0, reason.c_str());
            if (ended == Ended::lower)
                continue;
            // A stream that played for a while gets a fresh set of tries.
            if (played && monotonic_us() - started > 30 * kSecond)
            {
                misses = 0;
                continue;
            }
            ++misses;
            // With one address, a second try only helps when it had played.
            if (sources == 1 && !played)
                break;
            source = (source + 1) % sources;
        }
        std::lock_guard<std::mutex> lock(mutex);
        info.state = PlayState::failed;
        info.error = friendly(reason);
    }

    Ended play_source(const std::string &url, std::string *reason)
    {
        // The playlist first: FFmpeg gets one quality of it.
        http::Options options;
        options.timeout_seconds = 12;
        options.connect_seconds = 8;
        options.limit = 4u << 20;
        options.verify = false;
        options.cancelled = [this] { return abort.load(); };
        std::string body;
        std::string final_url;
        const bool fetched = client.get(url, options, &body, reason, &final_url);
        if (abort)
            return Ended::aborted;
        const bool playlist = fetched && hls::is_playlist(body);
        // Not a playlist but data: a plain stream, which FFmpeg opens itself.
        if (!playlist && body.size() < 100000)
        {
            if (fetched)
                *reason = "not a stream";
            return Ended::failed;
        }
        bool separate_audio = false;
        if (playlist && hls::is_master(body))
        {
            const hls::Master master = hls::parse_master(body, final_url);
            const int variant = hls::pick(master, max_height);
            if (variant < 0)
            {
                *reason = "empty playlist";
                return Ended::failed;
            }
            const std::vector<int> choices = hls::audio_choices(master, variant);
            int track = 0;
            for (std::size_t i = 0; i < choices.size(); ++i)
            {
                if (master.audio[static_cast<std::size_t>(choices[i])].is_default)
                {
                    track = static_cast<int>(i);
                    break;
                }
            }
            if (request.audio_track >= 0 && request.audio_track < static_cast<int>(choices.size()))
                track = request.audio_track;
            separate_audio = !choices.empty();
            body = hls::single(master, variant, choices.empty() ? -1 : choices[static_cast<std::size_t>(track)]);
            const int height = master.variants[static_cast<std::size_t>(variant)].height;
            std::lock_guard<std::mutex> lock(mutex);
            info.heights.clear();
            for (const hls::Variant &each : master.variants)
            {
                if (each.height > 0 && std::find(info.heights.begin(), info.heights.end(), each.height) == info.heights.end())
                    info.heights.push_back(each.height);
            }
            info.audio_tracks.clear();
            for (const int choice : choices)
            {
                const hls::Rendition &rendition = master.audio[static_cast<std::size_t>(choice)];
                info.audio_tracks.push_back(rendition.name.empty() ? rendition.language : rendition.name);
            }
            info.audio_track = track;
            can_lower = !request.fixed_quality && height > 0 && height > info.heights.back();
            info.height = height;
        }

        Memory memory{&body, 0};
        AVIOContext *pages = nullptr;
        format = avformat_alloc_context();
        format->interrupt_callback = {&Session::interrupted, this};
        format->probesize = 3 << 20;
        format->max_analyze_duration = 3 * AV_TIME_BASE;
        if (playlist)
        {
            constexpr int kPage = 16 * 1024;
            pages = avio_alloc_context(static_cast<unsigned char *>(av_malloc(kPage)), kPage, 0, &memory, &read_memory,
                                       nullptr, nullptr);
            format->pb = pages;
            format->flags |= AVFMT_FLAG_CUSTOM_IO;
        }
        AVDictionary *settings = nullptr;
        av_dict_set(&settings, "user_agent", http::kUserAgent, 0);
        av_dict_set(&settings, "rw_timeout", "10000000", 0);
        av_dict_set(&settings, "protocol_whitelist", "http,https,tcp,tls,crypto,data", 0);
        if (playlist)
            av_dict_set(&settings, "max_reload", "30", 0);
        deadline = monotonic_us() + 20 * kSecond;
        int code = avformat_open_input(&format, playlist ? final_url.c_str() : url.c_str(),
                                       playlist ? av_find_input_format("hls") : nullptr, &settings);
        av_dict_free(&settings);
        Ended ended = Ended::failed;
        if (code >= 0)
        {
            deadline = monotonic_us() + 20 * kSecond;
            code = avformat_find_stream_info(format, nullptr);
        }
        if (code >= 0)
            ended = play_open(separate_audio, &code);
        if (code < 0)
        {
            char text[AV_ERROR_MAX_STRING_SIZE] = {};
            av_strerror(code, text, sizeof(text));
            *reason = code == AVERROR_EXIT ? "timed out" : text;
        }
        avformat_close_input(&format); // also frees it after a failed open
        if (pages != nullptr)
        {
            av_freep(&pages->buffer);
            avio_context_free(&pages);
        }
        return abort ? Ended::aborted : ended;
    }

    AVCodecContext *open_decoder(int index, int threads)
    {
        const AVStream *stream = format->streams[index];
        const AVCodec *codec = avcodec_find_decoder(stream->codecpar->codec_id);
        if (codec == nullptr)
            return nullptr;
        AVCodecContext *context = avcodec_alloc_context3(codec);
        avcodec_parameters_to_context(context, stream->codecpar);
        context->pkt_timebase = stream->time_base;
        context->thread_count = threads;
        context->thread_type = FF_THREAD_FRAME | FF_THREAD_SLICE;
        if (avcodec_open2(context, codec, nullptr) >= 0)
            return context;
        avcodec_free_context(&context);
        return nullptr;
    }

    Ended play_open(bool separate_audio, int *code)
    {
        const int video = av_find_best_stream(format, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
        int audio = av_find_best_stream(format, AVMEDIA_TYPE_AUDIO, -1, video, nullptr, 0);
        if (!separate_audio)
        {
            // Several languages inside one stream.
            std::vector<int> tracks;
            std::vector<std::string> names;
            for (unsigned i = 0; i < format->nb_streams; ++i)
            {
                if (format->streams[i]->codecpar->codec_type != AVMEDIA_TYPE_AUDIO)
                    continue;
                const AVDictionaryEntry *language = av_dict_get(format->streams[i]->metadata, "language", nullptr, 0);
                tracks.push_back(static_cast<int>(i));
                names.push_back(language != nullptr ? language->value : "Track " + std::to_string(tracks.size()));
            }
            if (request.audio_track >= 0 && request.audio_track < static_cast<int>(tracks.size()))
                audio = tracks[static_cast<std::size_t>(request.audio_track)];
            std::lock_guard<std::mutex> lock(mutex);
            info.audio_tracks = names;
            info.audio_track = static_cast<int>(std::find(tracks.begin(), tracks.end(), audio) - tracks.begin());
        }
        for (unsigned i = 0; i < format->nb_streams; ++i)
        {
            const bool used = static_cast<int>(i) == video || static_cast<int>(i) == audio;
            format->streams[i]->discard = used ? AVDISCARD_DEFAULT : AVDISCARD_ALL;
        }
        AVCodecContext *video_decoder = video >= 0 ? open_decoder(video, 6) : nullptr;
        AVCodecContext *audio_decoder = audio >= 0 ? open_decoder(audio, 1) : nullptr;
        if (video_decoder == nullptr && audio_decoder == nullptr)
        {
            *code = AVERROR_DECODER_NOT_FOUND;
            return Ended::failed;
        }
        {
            std::lock_guard<std::mutex> lock(mutex);
            has_video = info.has_video = video_decoder != nullptr;
            has_audio = info.has_audio = audio_decoder != nullptr;
            info.video_codec = has_video ? avcodec_get_name(video_decoder->codec_id) : "";
            info.audio_codec = has_audio ? avcodec_get_name(audio_decoder->codec_id) : "";
            if (has_video)
            {
                const AVRational rate = av_guess_frame_rate(format, format->streams[video], nullptr);
                info.fps = rate.den > 0 ? static_cast<float>(av_q2d(rate)) : 0.0f;
                info.width = video_decoder->width;
                info.height = video_decoder->height;
            }
            info.state = PlayState::buffering;
        }
        Ended ended = Ended::failed;
        {
            Thread pictures_thread;
            Thread sound_thread;
            if (video_decoder != nullptr)
                pictures_thread.start([&] { decode_video(video_decoder, format->streams[video]->time_base); });
            if (audio_decoder != nullptr)
                sound_thread.start([&] { decode_audio(audio_decoder, format->streams[audio]->time_base); });
            ended = read_packets(video_decoder != nullptr ? video : -1, audio_decoder != nullptr ? audio : -1, code);
            {
                std::lock_guard<std::mutex> lock(mutex);
                closing = true;
            }
            wake.notify_all();
        }
        avcodec_free_context(&video_decoder);
        avcodec_free_context(&audio_decoder);
        return ended;
    }

    // Live streams jump in time at ad breaks and encoder restarts. Each stream
    // is moved so that it carries on from where it was.
    struct Track
    {
        double next = 0.0; // stream time expected of the next packet
        double shift = 0.0;
        bool started = false;
    };

    Ended read_packets(int video, int audio, int *code)
    {
        Track tracks[2]; // picture, sound
        double shared_shift = 0.0;
        AVPacket *packet = av_packet_alloc();
        Ended ended = Ended::finished;
        for (;;)
        {
            {
                std::unique_lock<std::mutex> lock(mutex);
                if (want_lower)
                {
                    lower_quality();
                    ended = Ended::lower;
                    break;
                }
                const bool audio_full = !has_audio || audio_packets.seconds > kMaxQueuedSeconds;
                const bool video_full = !has_video || video_packets.seconds > kMaxQueuedSeconds;
                if ((audio_full && video_full) || audio_packets.bytes + video_packets.bytes > kMaxQueuedBytes)
                {
                    check_start();
                    wake.wait_for(lock, std::chrono::milliseconds(20));
                    if (abort)
                        break;
                    continue;
                }
            }
            deadline = monotonic_us() + 20 * kSecond;
            const int result = av_read_frame(format, packet);
            if (abort)
                break;
            if (result == AVERROR(EAGAIN))
            {
                hui::sys::sleep_us(5000);
                continue;
            }
            if (result < 0)
            {
                *code = result == AVERROR_EOF ? 0 : result;
                ended = drain();
                break;
            }
            const bool is_video = packet->stream_index == video;
            if (!is_video && packet->stream_index != audio)
            {
                av_packet_unref(packet);
                continue;
            }
            const double base = av_q2d(format->streams[packet->stream_index]->time_base);
            Track &track = tracks[is_video ? 0 : 1];
            double duration = static_cast<double>(packet->duration) * base;
            if (duration <= 0.0 || duration > 1.0)
                duration = is_video ? 0.04 : 0.0213;
            const std::int64_t stamp = packet->dts != AV_NOPTS_VALUE ? packet->dts : packet->pts;
            if (stamp != AV_NOPTS_VALUE)
            {
                const double raw = static_cast<double>(stamp) * base;
                if (track.started && std::fabs(raw + track.shift - track.next) > 3.0)
                {
                    // Use the other stream's jump if it fits, so both stay together.
                    if (std::fabs(raw + shared_shift - track.next) > 3.0)
                        shared_shift = track.next - raw;
                    track.shift = shared_shift;
                    hui::sys::log("[TV] time jump on %s, shift now %.1f", is_video ? "picture" : "sound", track.shift);
                }
                track.started = true;
                track.next = raw + track.shift + duration;
                const auto move = static_cast<std::int64_t>(std::llround(track.shift / base));
                if (packet->pts != AV_NOPTS_VALUE)
                    packet->pts += move;
                if (packet->dts != AV_NOPTS_VALUE)
                    packet->dts += move;
            }
            {
                std::lock_guard<std::mutex> lock(mutex);
                (is_video ? video_packets : audio_packets).push(packet, duration);
                check_start();
            }
            wake.notify_all();
            packet = av_packet_alloc();
        }
        av_packet_free(&packet);
        return abort ? Ended::aborted : ended;
    }

    // With mutex held: ends buffering once enough has arrived.
    void check_start()
    {
        if (!buffering)
            return;
        const double ready = std::max(audio_packets.seconds, video_packets.seconds);
        const bool both = (!has_audio || !audio_packets.list.empty()) && (!has_video || !video_packets.list.empty());
        const bool full = audio_packets.bytes + video_packets.bytes > kMaxQueuedBytes / 2 || ready > 12.0;
        if (!((both && ready >= need_seconds) || full || end_of_stream))
            return;
        buffering = false;
        need_seconds = kResumeSeconds;
        ever_played = true;
        playing_since = in_sync_time = clock_time = monotonic_us();
        info.state = PlayState::playing;
        wake.notify_all();
    }

    // The server has no more: play out what there is.
    Ended drain()
    {
        std::unique_lock<std::mutex> lock(mutex);
        end_of_stream = true;
        check_start();
        wake.notify_all();
        const std::int64_t limit = monotonic_us() + 60 * kSecond;
        while (!abort && monotonic_us() < limit &&
               (!audio_packets.list.empty() || !video_packets.list.empty() || pictures.size() > 1))
            wake.wait_for(lock, std::chrono::milliseconds(50));
        return Ended::finished;
    }

    // With mutex held.
    void lower_quality()
    {
        for (const int height : info.heights)
        {
            if (height < info.height)
            {
                max_height = height;
                break;
            }
        }
        hui::sys::log("[TV] connection too slow for %dp, going to %dp", info.height, max_height);
        can_lower = false;
    }

    // ---- decoder threads ----

    // The next packet, or null when the thread must leave or (with *flush set)
    // when the stream has ended.
    AVPacket *wait_packet(Packets *packets, bool *flush)
    {
        std::unique_lock<std::mutex> lock(mutex);
        wake.wait(lock, [&] { return abort || closing || end_of_stream || !packets->list.empty(); });
        *flush = false;
        if (abort || closing)
            return nullptr;
        if (packets->list.empty())
        {
            *flush = true;
            return nullptr;
        }
        AVPacket *packet = packets->pop();
        wake.notify_all();
        return packet;
    }

    void decode_video(AVCodecContext *decoder, AVRational base)
    {
        AVFrame *frame = av_frame_alloc();
        SwsContext *scaler = nullptr;
        double last = 0.0;
        for (;;)
        {
            bool flush = false;
            AVPacket *packet = wait_packet(&video_packets, &flush);
            if (packet == nullptr && !flush)
                break;
            avcodec_send_packet(decoder, packet);
            av_packet_free(&packet);
            while (avcodec_receive_frame(decoder, frame) >= 0)
            {
                const bool timed = frame->best_effort_timestamp != AV_NOPTS_VALUE;
                const double pts = timed ? static_cast<double>(frame->best_effort_timestamp) * av_q2d(base) : last + 0.04;
                last = pts;
                AVFrame *ready = av_frame_alloc();
                if (drawable(frame->format))
                    av_frame_move_ref(ready, frame);
                else if (!convert(&scaler, frame, ready))
                {
                    av_frame_free(&ready);
                    av_frame_unref(frame);
                    continue;
                }
                std::unique_lock<std::mutex> lock(mutex);
                info.width = ready->width;
                info.height = ready->height;
                info.interlaced = (ready->flags & AV_FRAME_FLAG_INTERLACED) != 0;
                wake.wait(lock, [&] { return abort || closing || pictures.size() < kFrameQueue; });
                if (abort || closing)
                {
                    av_frame_free(&ready);
                    break;
                }
                pictures.push_back({ready, pts});
                // Falling behind: skip the pictures no other picture needs.
                const bool late = !buffering && clock_valid && pts + video_shift < clock - 0.25;
                decoder->skip_frame = late ? AVDISCARD_NONREF : AVDISCARD_DEFAULT;
            }
            if (flush)
                break;
        }
        sws_freeContext(scaler);
        av_frame_free(&frame);
    }

    static bool convert(SwsContext **scaler, const AVFrame *in, AVFrame *out)
    {
        *scaler = sws_getCachedContext(*scaler, in->width, in->height, static_cast<AVPixelFormat>(in->format), in->width,
                                       in->height, AV_PIX_FMT_YUV420P, SWS_BILINEAR, nullptr, nullptr, nullptr);
        out->format = AV_PIX_FMT_YUV420P;
        out->width = in->width;
        out->height = in->height;
        if (*scaler == nullptr || av_frame_get_buffer(out, 0) < 0)
            return false;
        av_frame_copy_props(out, in);
        sws_scale(*scaler, in->data, in->linesize, 0, in->height, out->data, out->linesize);
        return true;
    }

    // Slow automatic gain: channels differ by 20 dB and more.
    struct Leveler
    {
        double energy = 0.0;
        int count = 0;
        float gain_db = 0.0f;
        float applied = 1.0f;

        void run(float *samples, int frames, bool on)
        {
            constexpr int kWindow = 19200; // 0.4 s
            constexpr float kTarget = -20.0f;
            for (int i = 0; i < frames; ++i)
            {
                const float left = samples[i * 2];
                const float right = samples[i * 2 + 1];
                energy += 0.5 * static_cast<double>(left * left + right * right);
                if (++count == kWindow)
                {
                    const float loudness = 10.0f * static_cast<float>(std::log10(energy / kWindow + 1e-12));
                    // Silence and quiet passages don't pull the level up.
                    if (loudness > -50.0f)
                    {
                        const float wanted = std::clamp(kTarget - loudness, -14.0f, 10.0f);
                        gain_db += (wanted - gain_db) * (wanted < gain_db ? 0.35f : 0.08f);
                    }
                    energy = 0.0;
                    count = 0;
                }
                const float target = on ? std::pow(10.0f, gain_db / 20.0f) : 1.0f;
                if ((i & 63) == 0)
                    step = (target - applied) * 0.0002f;
                applied += step;
                samples[i * 2] = left * applied;
                samples[i * 2 + 1] = right * applied;
            }
        }
        float step = 0.0f;
    };

    void decode_audio(AVCodecContext *decoder, AVRational base)
    {
        AVFrame *frame = av_frame_alloc();
        SwrContext *resampler = nullptr;
        AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;
        AVChannelLayout layout{};
        int format_in = -1;
        int rate_in = 0;
        std::vector<float> samples;
        Leveler leveler;
        double next = 0.0;
        bool running = true;
        while (running)
        {
            bool flush = false;
            AVPacket *packet = wait_packet(&audio_packets, &flush);
            if (packet == nullptr)
                break;
            avcodec_send_packet(decoder, packet);
            av_packet_free(&packet);
            while (running && avcodec_receive_frame(decoder, frame) >= 0)
            {
                if (frame->format != format_in || frame->sample_rate != rate_in ||
                    av_channel_layout_compare(&frame->ch_layout, &layout) != 0)
                {
                    swr_free(&resampler);
                    format_in = frame->format;
                    rate_in = frame->sample_rate;
                    av_channel_layout_copy(&layout, &frame->ch_layout);
                    if (swr_alloc_set_opts2(&resampler, &stereo, AV_SAMPLE_FMT_FLT, hui::audio::kSampleRate, &layout,
                                            static_cast<AVSampleFormat>(format_in), rate_in, 0, nullptr) < 0 ||
                        swr_init(resampler) < 0)
                        swr_free(&resampler);
                }
                if (resampler == nullptr)
                {
                    av_frame_unref(frame);
                    continue;
                }
                const int room = swr_get_out_samples(resampler, frame->nb_samples);
                samples.resize(static_cast<std::size_t>(std::max(room, 0)) * 2);
                auto *target = reinterpret_cast<std::uint8_t *>(samples.data());
                const int got = swr_convert(resampler, &target, room,
                                            const_cast<const std::uint8_t **>(frame->extended_data), frame->nb_samples);
                const double start = frame->best_effort_timestamp != AV_NOPTS_VALUE
                                         ? static_cast<double>(frame->best_effort_timestamp) * av_q2d(base)
                                         : next;
                next = start + static_cast<double>(got) / hui::audio::kSampleRate;
                av_frame_unref(frame);
                if (got <= 0)
                    continue;
                leveler.run(samples.data(), got, out->level.load(std::memory_order_relaxed));
                running = write_sound(samples.data(), got, start);
            }
        }
        swr_free(&resampler);
        av_channel_layout_uninit(&layout);
        av_frame_free(&frame);
    }

    // Puts sound in the ring as it empties. False when the thread must leave.
    bool write_sound(const float *samples, int frames, double start)
    {
        int done = 0;
        while (done < frames)
        {
            {
                std::unique_lock<std::mutex> lock(mutex);
                wake.wait(lock, [&] { return abort || closing || !buffering; });
                if (abort || closing)
                    return false;
                std::lock_guard<std::mutex> sound(out->mutex);
                if (out->owner != this)
                    return false;
                done += static_cast<int>(out->ring.write(samples + done * 2, static_cast<std::size_t>(frames - done)));
                audio_end = start + static_cast<double>(done) / hui::audio::kSampleRate;
                audio_started = true;
            }
            if (done < frames)
                hui::sys::sleep_us(4000);
        }
        return true;
    }

    // ---- screen thread ----

    // With mutex held: the stream time to show at now.
    void advance_clock(std::int64_t now)
    {
        const double step = static_cast<double>(now - clock_time) / 1e6;
        clock_time = now;
        if (buffering)
            return;
        const std::size_t waiting = out->ring.pending();
        if (has_audio && audio_started && waiting > 0)
        {
            const double heard =
                audio_end - static_cast<double>(waiting) / hui::audio::kSampleRate - kOutputLatency;
            const double predicted = clock + step;
            // The ring empties in steps; follow it smoothly.
            const bool jump = !clock_valid || std::fabs(heard - predicted) > 0.1;
            clock = jump ? heard : predicted + (heard - predicted) * 0.05;
            clock_valid = true;
            return;
        }
        // No sound to follow (yet): the picture sets the time.
        const bool sound_missing = !has_audio || audio_started || now - playing_since > 3 * kSecond / 2;
        if (!clock_valid && sound_missing && !pictures.empty())
        {
            clock = pictures.front().pts;
            clock_valid = true;
        }
        else if (clock_valid && !pictures.empty())
            clock += step;
    }

    // With mutex held: notices that everything has run out.
    void check_stall(std::int64_t now)
    {
        if (buffering || end_of_stream || now - playing_since < kSecond)
            return;
        const bool sound_dry = !has_audio || (audio_packets.list.empty() && out->ring.pending() < 480);
        const bool picture_dry = !has_video || (video_packets.list.empty() && pictures.empty());
        if (!(sound_dry && (picture_dry || has_audio) && (picture_dry || video_packets.seconds < 0.5)))
            return;
        buffering = true;
        info.state = PlayState::buffering;
        ++info.stalls;
        stall_times.push_back(now);
        while (now - stall_times.front() > 90 * kSecond)
            stall_times.pop_front();
        if (stall_times.size() >= 3 && can_lower)
            want_lower = true;
        wake.notify_all();
    }

    AVFrame *next_frame(std::int64_t now)
    {
        std::lock_guard<std::mutex> lock(mutex);
        info.buffered = static_cast<float>(has_audio && has_video ? std::min(audio_packets.seconds, video_packets.seconds)
                                                                  : std::max(audio_packets.seconds, video_packets.seconds));
        check_stall(now);
        advance_clock(now);
        if (pictures.empty())
            return nullptr;
        // The first picture shows at once, even before the sound is ready.
        const bool first = !showed_picture;
        const double due = clock + 0.008;
        if (!first && (!clock_valid || buffering))
            return nullptr;
        if (!first)
        {
            const double behind = clock - (pictures.front().pts + video_shift);
            if (std::fabs(behind) < 1.0)
                in_sync_time = now;
            // Some channels' sound and picture never agree: after 3 s, pair them as they come.
            else if (now - in_sync_time > 3 * kSecond && (behind < 0.0 || behind > 2.0))
            {
                video_shift += behind;
                in_sync_time = now;
                hui::sys::log("[TV] picture moved %.2f s to meet the sound", behind);
            }
            while (pictures.size() > 1 && pictures[1].pts + video_shift <= due)
            {
                av_frame_free(&pictures.front().frame);
                pictures.pop_front();
            }
            if (pictures.front().pts + video_shift > due)
            {
                wake.notify_all();
                return nullptr;
            }
        }
        AVFrame *frame = pictures.front().frame;
        pictures.pop_front();
        showed_picture = true;
        wake.notify_all();
        return frame;
    }
};

Player::Player(hui::audio::StreamRing &ring) : output_(std::make_shared<Output>(ring))
{
    av_log_set_callback(&on_library_log);
    avformat_network_init();
}

Player::~Player()
{
    stop();
}

void Player::stop()
{
    if (session_ == nullptr)
        return;
    {
        std::lock_guard<std::mutex> sound(output_->mutex);
        output_->owner = nullptr;
        output_->ring.flush();
    }
    session_->abort = true;
    session_->wake.notify_all();
    session_.reset();
}

void Player::play(const PlayRequest &request)
{
    stop();
    session_ = std::make_shared<Session>(output_, request);
    {
        std::lock_guard<std::mutex> sound(output_->mutex);
        output_->owner = session_.get();
    }
    std::shared_ptr<Session> session = session_;
    if (!start_detached([session] { session->run(); }))
    {
        std::lock_guard<std::mutex> lock(session_->mutex);
        session_->info.state = PlayState::failed;
        session_->info.error = "The console is out of memory";
    }
}

void Player::set_level_volume(bool on)
{
    output_->level = on;
}

PlayInfo Player::info() const
{
    if (session_ == nullptr)
        return {};
    std::lock_guard<std::mutex> lock(session_->mutex);
    return session_->info;
}

AVFrame *Player::next_frame(std::int64_t now_us)
{
    return session_ != nullptr ? session_->next_frame(now_us) : nullptr;
}

void Player::free_frame(AVFrame *frame)
{
    av_frame_free(&frame);
}

} // namespace tv
