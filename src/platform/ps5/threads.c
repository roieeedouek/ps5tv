/* PS5Tv - Thread calls of the linked libraries, adjusted for the console.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Linked with --wrap=pthread_create and --wrap=pthread_set_name_np. */

#include <pthread.h>
#include <stddef.h>

int __real_pthread_create(pthread_t *thread, const pthread_attr_t *attributes, void *(*entry)(void *), void *argument);

/* FFmpeg starts its decoder threads with the default stack, which is too small
 * here. Threads that ask for a size of their own keep it. */
int __wrap_pthread_create(pthread_t *thread, const pthread_attr_t *attributes, void *(*entry)(void *), void *argument)
{
    if (attributes != NULL)
        return __real_pthread_create(thread, attributes, entry, argument);
    pthread_attr_t larger;
    pthread_attr_init(&larger);
    pthread_attr_setstacksize(&larger, 2u << 20);
    const int result = __real_pthread_create(thread, &larger, entry, argument);
    pthread_attr_destroy(&larger);
    return result;
}

/* Naming a thread hangs on this platform. */
void __wrap_pthread_set_name_np(pthread_t thread, const char *name)
{
    (void)thread;
    (void)name;
}
