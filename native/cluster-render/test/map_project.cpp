// SPDX-License-Identifier: GPL-3.0-or-later
// Test-only entry points for map_optics.py. Use the same CPU twins as the
// GLES shader checks. Never quantize or pack the NV12 reference.
#include "block_pack.h"
#include "yuv_atlas.h"
#include <algorithm>
#include <cmath>
#include <vector>

namespace {
constexpr unsigned W = 1920, H = 720;
}

extern "C" void project_map(const uint8_t *nv12, const uint8_t *blocks,
                            unsigned x0, unsigned y0, unsigned w, unsigned h,
                            unsigned height, bool sharp, bool linear, uint8_t *reference, uint8_t *actual)
{
    std::vector<uint8_t> atlas(W*H*3/2);
    crk::pack_nv12_atlas(nv12, W, nv12+W*H, W, W, H, atlas.data(), 0);
    for (unsigned y = y0; y < y0+h; ++y) {
        const double v = (y+.5)/height;
        const unsigned sy = unsigned(v*H);
        for (unsigned x = x0; x < x0+w; ++x) {
            crk::atlas_rgb(atlas.data(), W, H, (x+.5)/W, v, reference);
            auto sample = [&](unsigned row, uint8_t *rgb) {
                if (sharp)
                    crk::block_rgb_sharp(blocks, W, H, x, row, rgb);
                else
                    crk::block_rgb(blocks, W, x, row, rgb);
            };
            // Optional two-tap preview. The packed production shader takes
            // one sample. Sample across the 4x4 boundary at fractional v.
            if (linear && height != H) {
                const double src = v*H-.5;
                const unsigned row = unsigned(src);
                uint8_t a[3], b[3];
                sample(row, a);
                sample(std::min(H-1, row+1), b);
                for (unsigned c = 0; c < 3; ++c)
                    actual[c] = uint8_t(std::lround(a[c]+(src-row)*(b[c]-a[c])));
            } else
                sample(sy, actual);
            reference += 3;
            actual += 3;
        }
    }
}
