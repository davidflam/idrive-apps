/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef CRS_MAP_LOAD_H
#define CRS_MAP_LOAD_H

#include <cstdint>

namespace crs {

// The renderer's own runnable delay, not aggregate CPU utilization. Never
// count waits for the GPU, I/O or a sleeping frame clock as contention.
class MapLoad {
public:
    bool due(int64_t now_ms) const { return now_ms >= next_ms_; }
    bool contended() const { return limited_; }
    bool batch() const { return slow_; }
    unsigned threads(uint64_t blocks) const
    {
        if (limited_)
            return blocks < 16384 ? 1 : 2;
        return blocks < 8192 ? 1 : blocks < 32768 ? 2 : 3;
    }

    // Cumulative schedstat wait in microseconds. A missing or reset counter
    // returns the existing adaptive timing policies to full control.
    void sample(int64_t now_ms, int64_t wait_us)
    {
        const int64_t span = now_ms - last_ms_;
        next_ms_ = now_ms + (wait_us < 0 ? 5000 : 250);
        if (last_wait_ < 0 || wait_us < last_wait_ || span <= 0 || span > 1500) {
            limited_ = false;
            streak_ = 0;
        } else {
            const int64_t wait = wait_us - last_wait_;
            // Two consecutive samples above 50% enter, below 35% leave.
            const bool change = limited_ ? wait < 350 * span : wait > 500 * span;
            if (!change)
                streak_ = 0;
            else if (++streak_ == 2) {
                limited_ = !limited_;
                streak_ = 0;
            }
        }
        last_wait_ = wait_us;
        last_ms_ = now_ms;
    }

    // Render time is already smoothed over several successful frames.
    // Batch RGB conversion when late. Recover with 20% headroom.
    void frame(uint64_t mean_us, unsigned fps)
    {
        const uint64_t cost = mean_us * fps;
        if (!fps || cost < 800000)
            slow_ = false;
        else if (cost > 1000000)
            slow_ = true;
    }

private:
    int64_t last_wait_ = -1, last_ms_ = 0, next_ms_ = 0;
    unsigned streak_ = 0;
    bool limited_ = false, slow_ = false;
};

} // namespace crs
#endif
