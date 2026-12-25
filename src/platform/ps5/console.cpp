// PS5Tv - System services of the console.
// SPDX-License-Identifier: GPL-3.0-or-later

#include "tv/console.hpp"

#include <ctime>

extern "C"
{
    int sceKernelConvertUtcToLocaltime(std::time_t utc, std::time_t *local, void *zone, unsigned long *summer);
    int sceSystemServicePowerTick(void);
    int sceSystemServiceTickVideoPlayback(void);
}

namespace tv::console
{

std::int64_t unix_time()
{
    return static_cast<std::int64_t>(std::time(nullptr));
}

void local_time(int *hour, int *minute)
{
    std::time_t local = std::time(nullptr);
    // struct timesec: two words and a time; more room than it needs.
    alignas(8) unsigned char zone[64] = {};
    unsigned long summer = 0;
    std::time_t converted = 0;
    if (sceKernelConvertUtcToLocaltime(local, &converted, zone, &summer) == 0 && converted != 0)
        local = converted;
    *hour = static_cast<int>(local / 3600 % 24);
    *minute = static_cast<int>(local / 60 % 60);
}

void tick_video()
{
    sceSystemServicePowerTick();
    sceSystemServiceTickVideoPlayback();
}

} // namespace tv::console
