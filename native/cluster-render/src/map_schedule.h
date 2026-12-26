/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>

#ifndef CR_MAP_FUSE_ROWS
#define CR_MAP_FUSE_ROWS 0
#endif

namespace crs {

// One independent controller per RD phase. The caller can drain an
// unclaimed job, so a late wake with no wait is cheap. Penalize waiting
// for the last claim relative to the work actually taken by the helper.
class MapSchedule {
public:
    bool share()
    {
        if (!skip_)
            return true;
        --skip_;
        return false;
    }

    void observe(uint64_t elapsed, uint64_t join, unsigned helper_rows, unsigned rows)
    {
        if (!elapsed || !rows)
            return;
        const unsigned wait = unsigned(std::min<uint64_t>(join, 1000000));
        samples_[cursor_] = wait;
        cursor_ = (cursor_ + 1) % samples_.size();
        filled_ = std::min<unsigned>(filled_ + 1, samples_.size());
        // Refresh the empirical tail prices every 16 dispatches. Never
        // charge a rare outlier as both a mean and a full second stall.
        if (++since_ == 16) {
            since_ = 0;
            auto tmp = samples_;
            std::sort(tmp.begin(), tmp.begin() + filled_);
            p95 = tmp[(filled_ * 95 - 1) / 100];
            p99 = tmp[(filled_ * 99 - 1) / 100];
        }
        const uint64_t useful = (elapsed - std::min(join, elapsed)) * helper_rows / rows;
        const uint64_t risk = wait + p95 / 8 + p99 / 32;
        // Only back off when the current join was itself material.
        // A single moderate miss with useful work leaves the next probe
        // eligible. Repeated stalls double the spacing up to eight frames.
        if (wait >= 2000 && risk > useful) {
            misses_ = std::min(4u, misses_ + 1);
            skip_ = (wait >= 8000 || misses_ >= 2) ? 1u << (misses_ - 1) : 0;
        } else if (helper_rows && misses_) {
            --misses_;
        }
    }

    unsigned p95 = 0, p99 = 0; // join microseconds across last 100 dispatches

private:
    std::array<unsigned, 100> samples_{};
    unsigned cursor_ = 0, filled_ = 0, since_ = 0, skip_ = 0, misses_ = 0;
};

} // namespace crs
