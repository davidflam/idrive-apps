// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <cmath>
#include "rgb_channel.h"

namespace crs {

// Predict the critical path in microseconds. The number of atlas rows
// depends on the distribution of changes, even for equal block counts.
class PackCost {
public:
    // The worker alternates two SSBO sets in 8,192-block chunks. Bound a job
    // to four chunks so readback overlaps the following dispatch without an
    // unbounded queue growing while the compositor is already waiting.
    static constexpr unsigned max_gpu_blocks = 32768;
    struct Choice {
        unsigned gpu;
        double cpu_us, predicted_us;
        bool probe;
    };

    Choice choose(unsigned blocks, const uint32_t *ids = nullptr) const
    {
        const double cpu = rate(blocks) * blocks;
        Choice best{0, cpu, cpu, false};
        if (blocks < 8192)
            return best;
        const bool probe = jobs_ < 3 || skipped_ >= 47;
        const unsigned trial_part = jobs_ == 0 ? 4 : 2;
        for (unsigned part = 1; part <= 4; ++part) {
            const unsigned n = std::min(max_gpu_blocks, blocks * part / 4);
            const unsigned first = (blocks - n) / 2;
            const RgbRows rows(ids ? ids[first] : 0, ids ? ids[first+n-1] : RgbChannel::blocks-1);
            const double gpu = worker(n, rows.y_bytes + rows.uv_bytes) + jitter_ * .5;
            const double other = split_rate_ * (blocks - n);
            const double wall = overhead_ + std::max(other, gpu);
            if ((probe && part == trial_part) || (!probe && wall < best.predicted_us && wall < cpu * .95))
                best = {n, cpu, wall, probe};
        }
        return best;
    }

    // Bound the total worker budget, including time already spent on
    // parallel CPU work. A zero wait still polls for a completed result.
    int wait_ms(unsigned gpu, size_t bytes, long parallel_us) const
    {
        const double budget = std::min(32000., std::max(12000., worker(gpu, bytes) + 3*jitter_ + 3000));
        return std::max(0, int(std::ceil((budget - parallel_us) / 1000.)));
    }

    void cpu(unsigned blocks, double us)
    {
        if (blocks >= 8192) {
            update(rate(blocks), us / blocks);
            ++skipped_;
        }
    }

    void complete(unsigned blocks, unsigned gpu, bool audit, double cpu_us,
                  double worker_us, double wall_us, size_t bytes = 2073600, double upload_us = 0)
    {
        ++jobs_;
        skipped_ = 0;
        if (audit)
            update(rate(blocks), cpu_us / blocks);
        else if (blocks > gpu)
            update(split_rate_, cpu_us / (blocks - gpu));
        const double residual = std::abs(worker_us - worker(gpu, bytes));
        jitter_ = .8*jitter_ + .2*std::min(10000., residual);
        if (upload_us > 0)
            update(upload_rate_, upload_us / bytes);
        const double error = worker_us - worker(gpu, bytes);
        update(fixed_, fixed_ + error * .5);
        update(gpu_rate_, gpu_rate_ + error * .5 / gpu);
        update(overhead_, wall_us - std::max(cpu_us, worker_us));
    }
private:
    double worker(unsigned gpu, size_t bytes) const
    {
        return fixed_ + gpu_rate_ * gpu + upload_rate_ * bytes;
    }
    // Keep separate CPU cost histories for small and large batches.
    double &rate(unsigned n) { return cpu_rate_[n >= 32768]; }
    double rate(unsigned n) const { return cpu_rate_[n >= 32768]; }
    static void update(double &mean, double sample)
    {
        mean += .25 * (std::max(mean * .5, std::min(mean * 2, sample)) - mean);
    }
    double cpu_rate_[2] = {.55, .55};
    double split_rate_ = .70, fixed_ = 1800, gpu_rate_ = .13, overhead_ = 1400;
    double upload_rate_ = .001, jitter_ = 3500;
    unsigned jobs_ = 0, skipped_ = 0;
};
}
