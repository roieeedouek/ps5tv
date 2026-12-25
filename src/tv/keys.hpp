// PS5Tv - The search keyboard: a grid that the D-pad crosses quickly.
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <string>

namespace tv::keys
{

constexpr int kColumns = 7;
constexpr int kCount = 39;
constexpr int kRows = (kCount + kColumns - 1) / kColumns;
constexpr int kSpace = 36;
constexpr int kErase = 37;
constexpr int kClear = 38;
inline const std::string kLabels[kCount] = {
    "a", "b", "c", "d", "e", "f", "g", "h", "i", "j", "k", "l", "m", "n", "o", "p",     "q",      "r",    "s", "t",
    "u", "v", "w", "x", "y", "z", "0", "1", "2", "3", "4", "5", "6", "7", "8", "9", "Space", "Delete", "Clear"};

} // namespace tv::keys
