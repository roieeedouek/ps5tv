// PS5Tv - HTTP(S) GET through libcurl.
// SPDX-License-Identifier: GPL-3.0-or-later

#include "tv/http.hpp"

#include <curl/curl.h>
#include <zlib.h>

#if defined(__PROSPERO__)
#include "platform/ps5/console_curl.h"
#endif

namespace tv::http
{

const char *const kUserAgent = "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 "
                               "(KHTML, like Gecko) Chrome/130.0.0.0 Safari/537.36";

namespace
{

struct Sink
{
    std::string *body;
    std::size_t limit;
};

std::size_t on_data(char *data, std::size_t size, std::size_t count, void *user)
{
    auto *sink = static_cast<Sink *>(user);
    const std::size_t bytes = size * count;
    if (sink->body->size() + bytes > sink->limit)
        return 0;
    sink->body->append(data, bytes);
    return bytes;
}

int on_progress(void *user, curl_off_t, curl_off_t, curl_off_t, curl_off_t)
{
    const auto *options = static_cast<const Options *>(user);
    return options->cancelled && options->cancelled() ? 1 : 0;
}

bool is_gzip(const std::string &data)
{
    return data.size() > 18 && data[0] == '\x1f' && data[1] == '\x8b';
}

bool gunzip(const std::string &in, std::size_t limit, std::string *out)
{
    z_stream stream{};
    if (inflateInit2(&stream, 15 + 16) != Z_OK)
        return false;
    stream.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(in.data()));
    stream.avail_in = static_cast<uInt>(in.size());
    std::string chunk(256 * 1024, '\0');
    out->clear();
    int state = Z_OK;
    while (state == Z_OK && out->size() < limit)
    {
        stream.next_out = reinterpret_cast<Bytef *>(chunk.data());
        stream.avail_out = static_cast<uInt>(chunk.size());
        state = inflate(&stream, Z_NO_FLUSH);
        out->append(chunk.data(), chunk.size() - stream.avail_out);
    }
    inflateEnd(&stream);
    return state == Z_STREAM_END;
}

} // namespace

void init()
{
    curl_global_init(CURL_GLOBAL_DEFAULT);
}

Client::Client() : easy_(curl_easy_init())
{
}

Client::~Client()
{
    if (easy_ != nullptr)
        curl_easy_cleanup(static_cast<CURL *>(easy_));
}

bool Client::get(const std::string &url, const Options &options, std::string *body, std::string *error,
                 std::string *final_url)
{
    body->clear();
    auto *easy = static_cast<CURL *>(easy_);
    if (easy == nullptr)
    {
        *error = "The network library couldn't start";
        return false;
    }
    curl_easy_reset(easy); // options only: the connection stays open
#if defined(__PROSPERO__)
    console_curl_setup(easy);
#endif
    Sink sink{body, options.limit};
    char message[CURL_ERROR_SIZE] = {};
    curl_easy_setopt(easy, CURLOPT_URL, url.c_str());
    curl_easy_setopt(easy, CURLOPT_USERAGENT, kUserAgent);
    curl_easy_setopt(easy, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(easy, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(easy, CURLOPT_MAXREDIRS, 8L);
    curl_easy_setopt(easy, CURLOPT_PROTOCOLS_STR, "http,https");
    curl_easy_setopt(easy, CURLOPT_REDIR_PROTOCOLS_STR, "http,https");
    curl_easy_setopt(easy, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(easy, CURLOPT_CONNECTTIMEOUT, options.connect_seconds);
    curl_easy_setopt(easy, CURLOPT_TIMEOUT, options.timeout_seconds);
    curl_easy_setopt(easy, CURLOPT_SSL_VERIFYPEER, options.verify ? 1L : 0L);
    curl_easy_setopt(easy, CURLOPT_SSL_VERIFYHOST, options.verify ? 2L : 0L);
    curl_easy_setopt(easy, CURLOPT_WRITEFUNCTION, on_data);
    curl_easy_setopt(easy, CURLOPT_WRITEDATA, &sink);
    curl_easy_setopt(easy, CURLOPT_XFERINFOFUNCTION, on_progress);
    curl_easy_setopt(easy, CURLOPT_XFERINFODATA, &options);
    curl_easy_setopt(easy, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(easy, CURLOPT_ERRORBUFFER, message);
    const CURLcode code = curl_easy_perform(easy);
    long status = 0;
    curl_easy_getinfo(easy, CURLINFO_RESPONSE_CODE, &status);
    char *effective = nullptr;
    curl_easy_getinfo(easy, CURLINFO_EFFECTIVE_URL, &effective);
    if (final_url != nullptr)
        *final_url = effective != nullptr ? effective : url;
    curl_easy_setopt(easy, CURLOPT_ERRORBUFFER, nullptr);
    if (code != CURLE_OK)
    {
        *error = message[0] != '\0' ? message : curl_easy_strerror(code);
        return false;
    }
    if (status < 200 || status >= 300)
    {
        *error = "The server answered " + std::to_string(status);
        return false;
    }
    // tvgarden.world stores its lists gzipped, and compresses them again.
    for (int layer = 0; layer < 3 && is_gzip(*body); ++layer)
    {
        std::string plain;
        if (!gunzip(*body, options.limit * 4, &plain))
        {
            *error = "The answer was damaged";
            return false;
        }
        body->swap(plain);
    }
    return true;
}

} // namespace tv::http
