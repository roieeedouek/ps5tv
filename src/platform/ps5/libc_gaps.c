/* PS5Tv - libc functions that FFmpeg's archives ask for and the title's libc lacks.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * They are reached only through text conversion and log times, which this app
 * doesn't rely on: a UTF-8 "C" locale and UTC are right answers. */

#include <stddef.h>
#include <time.h>

int ___mb_cur_max(void)
{
    return 1;
}

char *nl_langinfo(int item)
{
    (void)item;
    return (char *)"UTF-8";
}

struct tm *localtime_r(const time_t *when, struct tm *out)
{
    return gmtime_r(when, out);
}
