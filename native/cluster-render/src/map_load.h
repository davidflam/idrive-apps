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
    bool severe() const { return severe_; }
    bool conserve_workers() const { return severe_; }

    // Compare wall time per block, including the join. Do not train on
    // tiny jobs, partial GPU jobs or a missing helper.
    unsigned threads(uint64_t blocks) const
    {
        return eligible(blocks) && !conserve_workers() ? 2 : 1;
    }

    unsigned choose(uint64_t blocks) const
    {
        if (!eligible(blocks) || conserve_workers())
            return 1;
        const History &h = history_[bucket(blocks)];
        if (h.calls < 10)
            return 1 + (h.calls & 1);
        const bool probe = (h.calls % 32 == 31);
        return h.parallel != probe ? 2 : 1;
    }

    void packed(uint64_t blocks, unsigned actual, uint64_t elapsed_us)
    {
        // Forced serial work says nothing about the helper's cost. Preserve
        // both learned modes so recovery can use them immediately.
        if (conserve_workers() || !eligible(blocks) || actual != choose(blocks) || !elapsed_us)
            return;
        History &h = history_[bucket(blocks)];
        // Discard one warm-up pair, including lazy thread creation.
        if (++h.calls <= 2)
            return;
        const double cost = double(elapsed_us) / blocks;
        double &mean = h.us_per_block[actual - 1];
        mean = mean ? (3 * mean + cost) / 4 : cost;
        if (h.calls >= 10) {
            const double margin = h.parallel ? 1.0 : 0.95;
            h.parallel = h.us_per_block[1] < margin * h.us_per_block[0];
        }
    }

    // Cumulative schedstat wait in microseconds. A missing or reset counter
    // returns the existing adaptive timing policies to full control.
    void sample(int64_t now_ms, int64_t wait_us)
    {
        const int64_t span = now_ms - last_ms_;
        next_ms_ = now_ms + (wait_us < 0 ? 5000 : 250);
        if (last_wait_ < 0 || wait_us < last_wait_ || span <= 0 || span > 1500) {
            severe_ = limited_ = false;
            severe_streak_ = streak_ = 0;
        } else {
            const int64_t wait = wait_us - last_wait_;
            // Severe pressure temporarily suppresses helper trials.
            const bool severe_change = severe_ ? wait < 500 * span : wait >= 600 * span;
            if (!severe_change)
                severe_streak_ = 0;
            else if (++severe_streak_ == 2) {
                severe_ = !severe_;
                severe_streak_ = 0;
            }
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
    struct History {
        uint64_t calls = 0;
        double us_per_block[2] = {};
        bool parallel = false;
    };
    bool eligible(uint64_t blocks) const
    {
        return blocks >= 8192;
    }
    unsigned bucket(uint64_t blocks) const
    {
        // Never compare a dense batched job with a sparse or unbatched one.
        const unsigned pressure = severe_ ? 2 : limited_ ? 1 : 0;
        return 8 * pressure + 4 * unsigned(slow_) +
               (blocks >= 16384) + (blocks >= 24576) + (blocks >= 40960);
    }
    History history_[24];
    unsigned streak_ = 0, severe_streak_ = 0;
    bool limited_ = false, severe_ = false, slow_ = false;
};

} // namespace crs
#endif
