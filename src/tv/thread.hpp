// PS5Tv - Threads with a stack size of our choosing, and small time helpers.
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <functional>
#include <pthread.h>

namespace tv
{

// Runs work on a new thread that nobody joins. The console's default stack is
// too small for TLS and video decoding, so it is set here.
inline bool start_detached(std::function<void()> work, std::size_t stack = 2u << 20)
{
    auto *boxed = new std::function<void()>(std::move(work));
    pthread_attr_t attributes;
    pthread_attr_init(&attributes);
    pthread_attr_setstacksize(&attributes, stack);
    pthread_attr_setdetachstate(&attributes, PTHREAD_CREATE_DETACHED);
    pthread_t thread;
    const int failed = pthread_create(
        &thread, &attributes,
        [](void *user) -> void *
        {
            auto *entry = static_cast<std::function<void()> *>(user);
            (*entry)();
            delete entry;
            return nullptr;
        },
        boxed);
    pthread_attr_destroy(&attributes);
    if (failed != 0)
        delete boxed;
    return failed == 0;
}

// A thread that is joined when it goes out of scope.
class Thread
{
  public:
    Thread() = default;
    Thread(const Thread &) = delete;
    Thread &operator=(const Thread &) = delete;
    ~Thread()
    {
        join();
    }
    bool start(std::function<void()> work, std::size_t stack = 2u << 20)
    {
        work_ = std::move(work);
        pthread_attr_t attributes;
        pthread_attr_init(&attributes);
        pthread_attr_setstacksize(&attributes, stack);
        running_ = pthread_create(&thread_, &attributes,
                                  [](void *user) -> void *
                                  {
                                      static_cast<Thread *>(user)->work_();
                                      return nullptr;
                                  },
                                  this) == 0;
        pthread_attr_destroy(&attributes);
        return running_;
    }
    void join()
    {
        if (running_)
            pthread_join(thread_, nullptr);
        running_ = false;
    }

  private:
    std::function<void()> work_;
    pthread_t thread_{};
    bool running_ = false;
};

} // namespace tv
