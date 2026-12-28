// PS5Tv - The few things only the console (or the PC preview) can answer.
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstdint>

namespace tv::console
{

// Seconds since 1970.
std::int64_t unix_time();
// The wall clock in the console's time zone.
void local_time(int *hour, int *minute);
// Tells the system a video is playing: no dimming, no rest mode. Call it
// every few seconds while one is.
void tick_video();
// The system language as a two-letter code; "en" when the app has none for it.
const char *system_language();

} // namespace tv::console
