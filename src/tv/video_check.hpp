// PS5Tv - Draws made-up pictures and compares the pixels that come out.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

namespace tv
{

// Every size and pixel format that channels use, logged one per line.
// Returns the number of wrong ones. Needs a current OpenGL context.
int check_video();

} // namespace tv
