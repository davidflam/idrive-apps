/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef CRS_THREAD_STATS_H
#define CRS_THREAD_STATS_H

#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace crs {

struct ThreadDelta {
    int tid = 0;
    std::string name;
    uint64_t cpu_us = 0, wait_us = 0;
    uint64_t voluntary = 0, involuntary = 0;
};

struct ThreadStatsResult {
    int64_t interval_ms = 0;
    std::vector<ThreadDelta> threads;
    std::string warning;

    std::string compact(int main_tid) const;
};

// Samples Linux's per-thread counters outside the frame path. The first
// sample establishes a baseline. Missing procfs leaves rendering unchanged
// and is reported once until sampling recovers.
class ThreadStats {
public:
    explicit ThreadStats(std::string task_root = "/proc/self/task", int main_tid = 0);

    ThreadStatsResult sample(int64_t now_ms, bool enabled);

private:
    struct Counters {
        std::string name;
        uint64_t cpu_ns = 0, wait_ns = 0;
        uint64_t voluntary = 0, involuntary = 0;
    };

    bool read(std::map<int, Counters> *out, std::string *error) const;

    std::string root_;
    int main_tid_;
    std::map<int, Counters> baseline_;
    int64_t baseline_ms_ = -1, next_ms_ = -1;
    bool unavailable_ = false;
};

} // namespace crs
#endif
