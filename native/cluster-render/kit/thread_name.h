/* SPDX-License-Identifier: MPL-2.0 */
#pragma once

#if defined(__linux__)
#include <pthread.h>
#endif

namespace crk {
// Linux task names are limited to 15 bytes plus the terminator.
inline void name_thread(const char *name)
{
#if defined(__linux__)
    pthread_setname_np(pthread_self(), name);
#else
    (void)name;
#endif
}
}
