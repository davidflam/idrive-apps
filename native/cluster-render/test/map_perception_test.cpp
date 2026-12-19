// SPDX-License-Identifier: GPL-3.0-or-later
#include "map_perception.h"

#include <cmath>
#include <cstdio>
#include <cstring>

static int failures;
static void ok(const char *name, bool condition)
{
    std::printf("%-4s %s\n", condition ? "ok" : "FAIL", name);
    failures += !condition;
}

static void block(uint8_t out[8], uint16_t first, uint16_t second, uint8_t row)
{
    out[0] = uint8_t(first);
    out[1] = uint8_t(first >> 8);
    out[2] = uint8_t(second);
    out[3] = uint8_t(second >> 8);
    std::memset(out+4, row, 4);
}

int main()
{
    uint8_t edge[8], softened[8], flat[8], inverse[8], red[8], blue[8];
    // White and black endpoints. 0x05 is black, black, white, white.
    block(edge, 0xffff, 0, 0x05);
    block(softened, 0xffff, 0, 0x25); // black, black, 170, white
    block(flat, 0, 0, 0);
    block(inverse, 0xffff, 0, 0x50); // white, white, black, black
    block(red, 0xf800, 0xf800, 0);
    block(blue, 0x001f, 0x001f, 0);

    MapPerception metric;
    metric.begin_frame();
    metric.sample(53, softened, edge);
    auto r = metric.result();
    ok("a strong contour with matching polarity is retained", r.strong_edges == 4 && r.edge_recall() == 1);
    ok("gradient error reports lost contrast", r.relative_gradient_error() > .3 && r.relative_gradient_error() < .4);
    ok("the first delivered frame has no temporal residual", r.temporal_samples == 0);
    ok("greyscale distortion has no opponent-colour residual", r.opponent_mae() == 0);

    metric.begin_frame();
    metric.sample(106, red, blue);
    r = metric.result();
    ok("opponent residual detects a chroma substitution", r.opponent_mae() > 200);

    metric.begin_frame();
    metric.sample(53, softened, inverse);
    r = metric.result();
    ok("an unchanged output against a changing reference reports temporal error",
       r.temporal_samples == 16 && r.temporal_luma_mae() > 100);

    metric.begin_frame();
    metric.sample(53, flat, edge);
    r = metric.result();
    ok("a vanished contour is not counted as preserved", r.strong_edges == 4 && r.edge_recall() == 0);

    return failures != 0;
}
