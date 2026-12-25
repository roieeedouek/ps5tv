// PS5Tv - HTTP(S) GET through libcurl.
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <functional>
#include <string>

namespace tv::http
{

// The browser name sent to servers; many stream hosts refuse unknown players.
extern const char *const kUserAgent;

void init();

struct Options
{
    long timeout_seconds = 30;
    long connect_seconds = 10;
    std::size_t limit = 32u << 20;
    // Stream hosts often have broken certificates; the channel list does not.
    bool verify = true;
    std::function<bool()> cancelled;
};

// Keeps its connection open between requests to the same host. One thread at
// a time.
class Client
{
  public:
    Client();
    ~Client();
    Client(const Client &) = delete;
    Client &operator=(const Client &) = delete;

    // True for a 2xx answer. final_url (optional) is where redirects ended.
    // A gzip file is unpacked, also when the server didn't say it was one.
    bool get(const std::string &url, const Options &options, std::string *body, std::string *error,
             std::string *final_url = nullptr);

  private:
    void *easy_ = nullptr;
};

} // namespace tv::http
