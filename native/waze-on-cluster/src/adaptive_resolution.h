// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cstdint>

namespace woc {

/* One sample per renderer interval. The manual scale never enters the loop.
 * Count time, not callbacks, and reject stale intervals after a pause. */
class AdaptiveResolution {
public:
    unsigned scale() const { return levels()[level_]; }
    static unsigned fps(unsigned profile) { return profile == 0 ? 20 : profile == 2 ? 30 : 25; }
    void reset(unsigned profile)
    {
        limit_ = profile == 0 ? 2 : profile == 2 ? 5 : 3;
        level_ = std::min(level_, limit_);
        restart();
    }
    void restart() { low_ = high_ = previous_cap_ = 0; }

    bool sample(unsigned cap, unsigned target, uint64_t frames, uint64_t bytes, uint64_t ms, uint64_t holds)
    {
        if (!cap || !ms || ms > 3000) {
            restart();
            return false;
        }
        const bool cut = previous_cap_ && cap < previous_cap_;
        previous_cap_ = cap;
        const double load = double(bytes) * 1000 / (1024.0 * cap * ms);
        const bool behind = frames * 1000.0 < target * ms * 0.9;
        const bool blocked = holds && behind;
        const bool busy = load >= 0.85 || blocked;
        high_ = busy ? high_ + ms : 0;
        // Estimate the cost of the larger frame before stepping up.
        const double ratio = level_ ? double(scale()) / levels()[level_ - 1] : 1;
        low_ = !holds && load < 0.60 && load * ratio * ratio < 0.85 ? low_ + ms : 0;
        if ((cut && (bytes || holds)) || high_ >= 1000) {
            low_ = high_ = 0;
            if (level_ < limit_) {
                ++level_;
                return true;
            }
        } else if (low_ >= 5000 && level_) {
            --level_;
            low_ = high_ = 0;
            return true;
        }
        return false;
    }

private:
    static const unsigned *levels()
    {
        static const unsigned steps[] = {100, 110, 125, 150, 175, 200};
        return steps;
    }
    unsigned level_ = 0, limit_ = 3, previous_cap_ = 0;
    uint64_t low_ = 0, high_ = 0;
};

}  // namespace woc
