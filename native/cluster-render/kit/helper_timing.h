/* SPDX-License-Identifier: MPL-2.0 */
#ifndef CRK_HELPER_TIMING_H
#define CRK_HELPER_TIMING_H

#include <cstdint>
#include <cstdio>
#include <ctime>
#ifdef __linux__
#include <fcntl.h>
#include <unistd.h>
#endif

namespace crk {

// Sample on the worker itself, outside the row/group loop. Queue delay
// excludes time asleep on the condition variable. Caller join overlaps
// this work and is recorded separately by each dispatcher.
class HelperTiming {
public:
    void sample()
    {
        cpu_ = wait_ = -1;
#ifdef CLOCK_THREAD_CPUTIME_ID
        timespec t;
        if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t) == 0)
            cpu_ = int64_t(t.tv_sec) * 1000000 + t.tv_nsec / 1000;
#endif
#ifdef __linux__
        int fd = open("/proc/thread-self/schedstat", O_RDONLY | O_CLOEXEC);
        if (fd < 0)
            return;
        char data[128];
        const auto n = read(fd, data, sizeof data - 1);
        close(fd);
        if (n > 0) {
            data[n] = 0;
            unsigned long long run, wait;
            if (std::sscanf(data, "%llu %llu", &run, &wait) == 2)
                wait_ = wait / 1000;
        }
#endif
    }

    void elapsed(uint64_t &cpu_us, uint64_t &wait_us) const
    {
        HelperTiming end;
        end.sample();
        delta_to(end, cpu_us, wait_us);
    }

    void delta_to(const HelperTiming &end, uint64_t &cpu_us, uint64_t &wait_us) const
    {
        cpu_us = cpu_ >= 0 && end.cpu_ > cpu_ ? uint64_t(end.cpu_ - cpu_) : 0;
        wait_us = wait_ >= 0 && end.wait_ > wait_ ? uint64_t(end.wait_ - wait_) : 0;
    }

private:
    int64_t cpu_ = -1, wait_ = -1;
};

} // namespace crk
#endif
