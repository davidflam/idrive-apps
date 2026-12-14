// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>

namespace crs {

// All costs in microseconds. Estimate CPU work and GPU work separately:
// the slower branch determines completion, plus staging and merge costs.
class PackCost {
public:
    struct Choice {
        unsigned gpu;
        double cpu_us, predicted_us;
        bool probe;
    };

    Choice choose(unsigned blocks) const
    {
        const double cpu = cpu_rate_ * blocks;
        Choice best{0, cpu, cpu, false};
        if (blocks < 8192)
            return best;
        // Keep learning even if the last few transfers were unusually slow.
        const bool probe = jobs_ < 3 || skipped_ >= 47;
        const unsigned trial_part = jobs_ == 0 ? 4 : 2;
        for (unsigned part = 1; part <= 4; ++part) {
            const unsigned n = blocks * part / 4;
            const double gpu = fixed_ + gpu_rate_ * n;
            const double other = split_rate_ * (blocks - n);
            const double wall = overhead_ + std::max(other, gpu);
            if ((probe && part == trial_part) || (!probe && wall < best.predicted_us && wall < cpu * .95))
                best = {n, cpu, wall, probe};
        }
        return best;
    }

    void cpu(unsigned blocks, double us)
    {
        if (blocks >= 8192) {
            update(cpu_rate_, us / blocks);
            ++skipped_;
        }
    }

    void complete(unsigned blocks, unsigned gpu, bool audit, double cpu_us,
                  double worker_us, double wall_us)
    {
        ++jobs_;
        skipped_ = 0;
        if (audit)
            update(cpu_rate_, cpu_us / blocks);
        else if (blocks > gpu)
            update(split_rate_, cpu_us / (blocks - gpu));
        // Split the error between fixed driver overhead and variable work.
        // Bound each update so a single cold driver call cannot lock out GPU use.
        const double error = worker_us - fixed_ - gpu_rate_ * gpu;
        update(fixed_, fixed_ + error * .5);
        update(gpu_rate_, gpu_rate_ + error * .5 / gpu);
        update(overhead_, wall_us - std::max(cpu_us, worker_us));
    }
private:
    static void update(double &mean, double sample)
    {
        mean += .25 * (std::max(mean * .5, std::min(mean * 2, sample)) - mean);
    }
    double cpu_rate_ = .55, split_rate_ = .70, fixed_ = 3000, gpu_rate_ = .13, overhead_ = 1400;
    unsigned jobs_ = 0, skipped_ = 0;
};
}
