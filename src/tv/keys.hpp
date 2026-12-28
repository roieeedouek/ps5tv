// PS5Tv - The search keyboard: a grid that the D-pad crosses quickly.
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <string>
#include <vector>

namespace tv::keys
{

constexpr int kColumns = 10;

struct Script
{
    const char *sample; // the label of the key that switches to it
    const char *letters;
    const char *language;
    bool rtl;
};
inline constexpr Script kScripts[] = {
    {"ABC", "abcdefghijklmnopqrstuvwxyz", "en", false},
    {"אבג", "אבגדהוזחטיכלמנסעפצקרשתךםןףץ", "he", true},
    {"ابت", "ابتثجحخدذرزسشصضطظعغفقكلمنهويةىءئؤ", "ar", true},
    {"АБВ", "абвгдежзийклмнопрстуфхцчшщъыьэюя", "ru", false},
};
constexpr int kScriptCount = 4;

enum class Act
{
    letter,
    space,
    erase,
    clear,
    script,
};
struct Key
{
    Act act;
    std::string label; // empty for space, erase, clear
    int row;
    float x, width; // in columns
};

// The keys of a script. mirrored: the screen is drawn mirrored, so rows that
// run from left to right are turned round here to come out right.
std::vector<Key> layout(int script, bool mirrored);
// The key next to `from`, or -1 at the edge.
int step(const std::vector<Key> &keys, int from, int dx, int dy);
int script_for(const std::string &language);

} // namespace tv::keys
