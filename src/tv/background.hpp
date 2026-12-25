// PS5Tv - One worker thread for the disk and the channel list.
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "tv/thread.hpp"

#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>

namespace tv
{

class Background
{
  public:
    Background()
    {
        thread_.start([this] { run(); });
    }
    ~Background()
    {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            stop_ = true;
        }
        wake_.notify_all();
        thread_.join();
    }
    // Runs jobs in order; those already queued still finish on destruction.
    void post(std::function<void()> job)
    {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            jobs_.push_back(std::move(job));
        }
        wake_.notify_all();
    }

  private:
    void run()
    {
        for (;;)
        {
            std::function<void()> job;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                wake_.wait(lock, [this] { return stop_ || !jobs_.empty(); });
                if (jobs_.empty())
                    return;
                job = std::move(jobs_.front());
                jobs_.pop_front();
            }
            job();
        }
    }

    std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<std::function<void()>> jobs_;
    bool stop_ = false;
    Thread thread_;
};

} // namespace tv
