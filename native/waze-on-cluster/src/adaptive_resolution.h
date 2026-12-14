// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace woc {

/* One sample per renderer interval. The manual scale never enters the loop.
 * Count time, not callbacks, and reject stale intervals after a pause.
 *
 * Each change remakes the layer and sends a whole frame, so it changes as
 * seldom as it can (an iX3, 2026-12-13: 83 changes in 7 minutes, 100% and
 * 110% in turn, before these rules):
 * - a still map (under half the target rate) says nothing of the cost: it
 *   never brings the detail back;
 * - the detail comes back on the recent peak load (it falls by half in
 *   about 7 s), not the last interval's, and only kStepDownMs after the
 *   last change, a wait that doubles (up to kMaxWaitMs) each time a step
 *   back up follows one down within kBounceMs, and goes back to
 *   kStepDownMs after kCalmMs without a change;
 * - for kSettleMs after a change, the whole frame it sends is not counted
 *   as load (holds behind the target still are). */
class AdaptiveResolution {
public:
    static const uint64_t kSettleMs = 3000, kStepDownMs = 30000, kMaxWaitMs = 240000, kBounceMs = 60000,
                          kCalmMs = 300000;

    static bool valid_scale(unsigned s)
    {
        for (unsigned step : levels())
            if (step == s)
                return true;
        return false;
    }
    unsigned scale() const { return levels()[level_]; }
    static unsigned fps(unsigned profile) { return profile == 0 ? 20 : profile == 2 ? 30 : 25; }
    void reset(unsigned profile)
    {
        limit_ = profile == 0 ? 2 : profile == 2 ? 5 : 3;
        level_ = std::min(level_, limit_);
        restart();
    }
    void restart() { low_ = high_ = slow_ = previous_cap_ = 0; }
    /* the wait before the next step down, now */
    uint64_t wait_ms() const { return wait_; }

    bool sample(unsigned cap, unsigned target, uint64_t frames, uint64_t bytes, uint64_t ms, uint64_t holds,
                uint64_t work_us = 0)
    {
        if (!cap || !ms || ms > 3000) {
            restart();
            return false;
        }
        since_ += ms;
        if (since_ >= kCalmMs)
            wait_ = kStepDownMs;
        const bool cut = previous_cap_ && cap < previous_cap_;
        previous_cap_ = cap;
        const double load = double(bytes) * 1000 / (1024.0 * cap * ms);
        const bool behind = frames * 1000.0 < target * ms * 0.9;
        const bool moving = frames * 1000.0 >= target * ms * 0.5;
        const bool settling = since_ < kSettleMs;
        const bool blocked = holds && behind;
        // Time preparing fresh writes, excluding pacing and flush. Zero
        // from an older peer leaves bandwidth-only behaviour intact.
        const bool expensive = frames && double(work_us) * target >= 600000.0 * frames;
        slow_ = !settling && moving && behind && expensive ? slow_ + ms : 0;
        const bool busy = (!settling && load >= 0.85) || blocked;
        high_ = busy ? high_ + ms : 0;
        if (moving && !settling)
            peak_ = std::max(load, peak_ * std::exp(-double(ms) / 10000.0));
        // Estimate the cost of the larger frame from the recent peak before stepping up.
        const double ratio = level_ ? double(scale()) / levels()[level_ - 1] : 1;
        if (settling || expensive || frames * 1000.0 < target * ms * 0.95)
            low_ = 0;   // idle or CPU-bound intervals cannot justify a larger layer
        else if (!holds && peak_ < 0.60 && peak_ * ratio * ratio < 0.75)
            low_ += ms;
        else
            low_ = 0;
        if ((cut && (bytes || holds)) || high_ >= 1000 || slow_ >= 3000) {
            low_ = high_ = slow_ = 0;
            if (level_ < limit_) {
                if (went_down_ && since_ < kBounceMs)
                    wait_ = std::min<uint64_t>(wait_ * 2, uint64_t(kMaxWaitMs));
                ++level_;
                went_down_ = false;
                since_ = 0;
                return true;
            }
        } else if (low_ >= 5000 && since_ >= wait_ && level_) {
            --level_;
            low_ = high_ = slow_ = 0;
            went_down_ = true;
            since_ = 0;
            peak_ *= ratio * ratio;   /* the larger frame's cost, until measured */
            return true;
        }
        return false;
    }

private:
    static const unsigned (&levels())[6]
    {
        static const unsigned steps[] = {100, 110, 125, 150, 175, 200};
        return steps;
    }
    unsigned level_ = 0, limit_ = 3, previous_cap_ = 0;
    uint64_t low_ = 0, high_ = 0, slow_ = 0;
    /* since the last change (long ago at first), the wait before a step
     * down, and whether the last change was one */
    uint64_t since_ = kCalmMs, wait_ = kStepDownMs;
    bool went_down_ = false;
    double peak_ = 0;
};

}  // namespace woc
