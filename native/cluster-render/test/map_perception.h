// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef CRS_TEST_MAP_PERCEPTION_H
#define CRS_TEST_MAP_PERCEPTION_H

#include "block_pack.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

// Diagnostics complementary to per-frame SSIM. The benchmark calls sample()
// for the same deterministic visible blocks it already uses for PSNR/SSIM.
// Temporal error is measured between delivered frames, so it includes
// flicker introduced by retaining or changing a block at the wrong time.
class MapPerception {
public:
    struct Result {
        uint64_t patches = 0, strong_edges = 0, preserved_edges = 0;
        uint64_t temporal_samples = 0, opponent_samples = 0;
        double gradient_error = 0, gradient_reference = 0;
        double temporal_error = 0, opponent_error = 0;

        double edge_recall() const
        {
            return strong_edges ? double(preserved_edges) / strong_edges : 1;
        }
        double relative_gradient_error() const
        {
            return gradient_reference ? gradient_error / gradient_reference : 0;
        }
        double temporal_luma_mae() const
        {
            return temporal_samples ? temporal_error / temporal_samples : 0;
        }
        double opponent_mae() const
        {
            return opponent_samples ? opponent_error / opponent_samples : 0;
        }
    };

    void begin_frame() { frame_ = {}; }

    void sample(size_t block, const uint8_t *actual, const uint8_t *reference)
    {
        std::array<int16_t, 16> a{}, r{};
        for (unsigned i = 0; i < 16; ++i) {
            uint8_t rgb_a[3], rgb_r[3];
            crk::block_rgb(actual, 4, i % 4, i / 4, rgb_a);
            crk::block_rgb(reference, 4, i % 4, i / 4, rgb_r);
            a[i] = luma(rgb_a);
            r[i] = luma(rgb_r);
            // R-Y and B-Y are cheap opponent-colour diagnostics. This is
            // intentionally not labelled Delta E: no display colour model is
            // implied by these two residuals.
            frame_.opponent_error += std::abs((int(rgb_a[0])-a[i]) - (int(rgb_r[0])-r[i]));
            frame_.opponent_error += std::abs((int(rgb_a[2])-a[i]) - (int(rgb_r[2])-r[i]));
            frame_.opponent_samples += 2;
        }
        ++frame_.patches;
        for (unsigned y = 0; y < 4; ++y)
            for (unsigned x = 0; x < 4; ++x) {
                const unsigned at = 4*y+x;
                if (x != 3)
                    edge(a[at+1]-a[at], r[at+1]-r[at]);
                if (y != 3)
                    edge(a[at+4]-a[at], r[at+4]-r[at]);
            }

        const size_t slot = block / 53;
        if (slot >= history_.size())
            history_.resize(slot+1);
        History &h = history_[slot];
        if (h.valid) {
            for (unsigned i = 0; i < 16; ++i)
                frame_.temporal_error += std::abs((a[i]-h.actual[i]) - (r[i]-h.reference[i]));
            frame_.temporal_samples += 16;
        }
        h.actual = a;
        h.reference = r;
        h.valid = true;
    }

    const Result &result() const { return frame_; }

private:
    static int luma(const uint8_t rgb[3])
    {
        return (77*rgb[0] + 150*rgb[1] + 29*rgb[2] + 128) >> 8;
    }

    void edge(int actual, int reference)
    {
        const int magnitude = std::abs(reference);
        if (magnitude < 24)
            return;
        ++frame_.strong_edges;
        // Keep polarity and at least half of the reference contrast. This
        // distinguishes a preserved contour from a merely non-flat block.
        frame_.preserved_edges += actual * reference > 0 && 2*std::abs(actual) >= magnitude;
        frame_.gradient_error += std::abs(actual-reference);
        frame_.gradient_reference += magnitude;
    }

    struct History {
        std::array<int16_t, 16> actual{}, reference{};
        bool valid = false;
    };
    Result frame_;
    std::vector<History> history_;
};

#endif
