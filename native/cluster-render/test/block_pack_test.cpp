/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 Robert Nisipeanu */
/* Host test for the 4x4-block packing (block_pack.h): that the packer's RGB
 * is what the atlas shader draws; the byte layout the shader reads (through
 * its CPU twin); that a flat block and a two-level block come back within
 * the RGB565 step; how close a busy synthetic map frame comes back; and how
 * long a 1088x480 frame takes to pack on this machine. */
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "../kit/block_pack.h"
#include "../kit/yuv_atlas.h"
#include "../src/map_rd.h"

using namespace crk;

static int failures;
static void ok(const char *name, bool cond)
{
    std::printf("%-4s %s\n", cond ? "ok" : "FAIL", name);
    if (!cond) failures++;
}

static const uint32_t W = 1088, H = 480;

/* An atlas whose Y is f(x, y) and whose chroma planes are u(x, y), v(x, y)
 * at half size. */
template <class F, class G, class K>
static std::vector<uint8_t> make_atlas(F f, G u, K v)
{
    std::vector<uint8_t> a((size_t)W * atlas_height(H));
    for (uint32_t y = 0; y < H; y++)
        for (uint32_t x = 0; x < W; x++)
            a[(size_t)y * W + x] = (uint8_t)f(x, y);
    for (uint32_t y = 0; y < H / 2; y++)
        for (uint32_t x = 0; x < W / 2; x++) {
            a[(size_t)(H + y) * W + x] = (uint8_t)u(x, y);
            a[(size_t)(H + y) * W + W / 2 + x] = (uint8_t)v(x, y);
        }
    return a;
}

static void test_rgb_matches_atlas_shader()
{
    std::srand(7);
    const std::vector<uint8_t> a = make_atlas([](uint32_t, uint32_t) { return std::rand() % 256; },
                                              [](uint32_t, uint32_t) { return std::rand() % 256; },
                                              [](uint32_t, uint32_t) { return std::rand() % 256; });
    std::vector<uint8_t> rgb((size_t)W * H * 3);
    atlas_to_rgb(a.data(), W, H, rgb.data());
    int worst = 0;
    for (uint32_t y = 0; y < H; y += 7)
        for (uint32_t x = 0; x < W; x += 5) {
            uint8_t s[3];
            atlas_rgb(a.data(), W, H, (x + 0.5) / W, (y + 0.5) / H, s);
            for (int c = 0; c < 3; c++)
                worst = std::max(worst, std::abs(s[c] - rgb[((size_t)y * W + x) * 3 + c]));
        }
    char name[96];
    std::snprintf(name, sizeof name, "the packer's RGB is the atlas shader's, edges included (worst %d)", worst);
    ok(name, worst <= 1);
}

/* The SSE2 conversion and packing against the scalar ones, byte for byte:
 * random planes (every clamp reached), extreme chroma, a width whose chroma
 * columns leave a tail past the last 8, and smooth gradients. */
static void test_simd_equals_scalar()
{
#if !defined(__SSE2__)
    std::printf("skip SSE2 against scalar: no SSE2 on this host (make test-kit-x86)\n");
    return;
#endif
    std::srand(11);
    bool same = true;
    for (uint32_t w : {W, 1084u, 64u}) {
        const uint32_t h = 32;
        for (int kind = 0; kind < 3 && same; kind++) {
            std::vector<uint8_t> a((size_t)w * atlas_height(h));
            for (uint8_t &v : a)
                v = kind == 0 ? (uint8_t)std::rand() : kind == 1 ? (std::rand() % 2 ? 255 : 0) : (uint8_t)(std::rand() % 2 ? 250 : 5);
            std::vector<uint8_t> fast((size_t)w * h * 3), slow(fast.size());
            atlas_to_rgb(a.data(), w, h, fast.data());
            atlas_to_rgb_scalar(a.data(), w, h, slow.data());
            same = same && fast == slow;
        }
    }
    ok("atlas_to_rgb equals the scalar conversion byte for byte", same);

    same = true;
    for (int kind = 0; kind < 3 && same; kind++) {
        std::vector<uint8_t> a((size_t)W * atlas_height(H));
        for (size_t i = 0; i < a.size(); i++)
            a[i] = kind == 0 ? (uint8_t)std::rand() : kind == 1 ? (uint8_t)(i % 3 ? 255 : 0) : (uint8_t)((i / 7) % 256);
        std::vector<uint8_t> fast(block_bytes(W, H)), slow(fast.size());
        pack_blocks(a.data(), W, H, fast.data(), 3);
        pack_blocks_scalar(a.data(), W, H, slow.data());
        same = same && fast == slow;
    }
    ok("pack_blocks equals the scalar packing byte for byte", same);
}

/* c0 red, c1 blue, row 0's selectors 0, 1, 2, 3: the four palette colours
 * left to right, as the shader reads the bytes. */
static void test_layout()
{
    std::vector<uint8_t> p(block_bytes(W, H), 0);
    p[0] = 0x00; p[1] = 0xF8;   /* c0 = 0xF800, red */
    p[2] = 0x1F; p[3] = 0x00;   /* c1 = 0x001F, blue */
    p[4] = 0xE4;                /* row 0: 0b11 10 01 00 */
    uint8_t c[4][3];
    for (uint32_t x = 0; x < 4; x++)
        block_rgb(p.data(), W, x, 0, c[x]);
    ok("selector 0 is c0", c[0][0] == 255 && c[0][1] == 0 && c[0][2] == 0);
    ok("selector 1 is c1", c[1][0] == 0 && c[1][1] == 0 && c[1][2] == 255);
    ok("selector 2 is (2 c0 + c1) / 3", c[2][0] == 170 && c[2][2] == 85);
    ok("selector 3 is (c0 + 2 c1) / 3", c[3][0] == 85 && c[3][2] == 170);
    uint8_t below[3];
    block_rgb(p.data(), W, 0, 1, below);
    ok("row 1 reads its own byte", below[0] == 255);   /* row 1's selectors are 0 */
    ok("a 1088x480 frame is 261,120 bytes in a 544x120 buffer",
       block_bytes(W, H) == 261120 && block_texels_w(W) == 544 && block_texels_h(H) == 120);
}

/* Largest channel error of the unpacked frame against the packer's RGB, and
 * the PSNR. */
static void roundtrip(const std::vector<uint8_t> &a, int *worst, double *psnr)
{
    std::vector<uint8_t> rgb((size_t)W * H * 3), packed(block_bytes(W, H)), split(block_bytes(W, H));
    atlas_to_rgb(a.data(), W, H, rgb.data());
    pack_blocks(a.data(), W, H, packed.data(), 1);
    pack_blocks(a.data(), W, H, split.data(), 3);
    ok("a larger request capped at two threads packs the same bytes as one", split == packed);
    double se = 0;
    *worst = 0;
    for (uint32_t y = 0; y < H; y++)
        for (uint32_t x = 0; x < W; x++) {
            uint8_t o[3];
            block_rgb(packed.data(), W, x, y, o);
            for (int c = 0; c < 3; c++) {
                const int d = o[c] - rgb[((size_t)y * W + x) * 3 + c];
                *worst = std::max(*worst, std::abs(d));
                se += (double)d * d;
            }
        }
    const double mse = se / ((double)W * H * 3);
    *psnr = mse == 0 ? 99 : 10 * std::log10(255.0 * 255.0 / mse);
}

static void test_flat_and_two_level()
{
    int worst;
    double psnr;
    roundtrip(make_atlas([](uint32_t, uint32_t) { return 90; }, [](uint32_t, uint32_t) { return 170; },
                         [](uint32_t, uint32_t) { return 100; }),
              &worst, &psnr);
    char name[112];
    std::snprintf(name, sizeof name, "a flat frame comes back within the RGB565 step (worst %d)", worst);
    ok(name, worst <= 4);
    /* White strokes on blue: two Y levels, chroma flat over each 2x2. */
    roundtrip(make_atlas([](uint32_t x, uint32_t y) { return (x * 7 + y * 3) % 11 < 3 ? 235 : 80; },
                         [](uint32_t, uint32_t) { return 180; }, [](uint32_t, uint32_t) { return 110; }),
              &worst, &psnr);
    std::snprintf(name, sizeof name, "two levels a block come back within the RGB565 step (worst %d)", worst);
    ok(name, worst <= 4);
}

/* A busy synthetic map: flat areas, soft gradients, a coloured band and thin
 * light strokes over it, with matching chroma. */
static std::vector<uint8_t> busy_frame()
{
    return make_atlas(
        [](uint32_t x, uint32_t y) {
            int v = 60 + (int)(x / 8 + y / 6) % 40;
            if (y > 150 && y < 210) v = 120;
            if ((x / 3 + y) % 23 == 0 || (x * 5 + y * 3) % 37 < 2) v = 230;
            return v;
        },
        [](uint32_t x, uint32_t y) { return y > 75 && y < 105 ? 200 : 128 + (int)(x % 32) / 4; },
        [](uint32_t, uint32_t y) { return y > 75 && y < 105 ? 90 : 128 - (int)(y % 24) / 3; });
}

static void test_busy_frame()
{
    int worst;
    double psnr;
    roundtrip(busy_frame(), &worst, &psnr);
    char name[112];
    std::snprintf(name, sizeof name, "a busy synthetic map frame comes back at %.1f dB (worst %d)", psnr, worst);
    ok(name, psnr > 28.0);
}

static void test_dynamic_pack_chunks()
{
    const unsigned w = 128, h = 128, blocks = w*h/16;
    std::vector<uint8_t> atlas((size_t)w * atlas_height(h));
    for (size_t i = 0; i < atlas.size(); ++i)
        atlas[i] = uint8_t((i*73 + i/19*41) & 255);
    std::vector<uint8_t> ref(block_bytes(w, h)), out(ref.size());
    pack_blocks_scalar(atlas.data(), w, h, ref.data());
    // Repeat before any adaptive job initializes this contention bucket.
    // With UBSan this also detects indexing samples[4] with the unset sentinel.
    PackRun tiny;
    for (int i = 0; i < 16; ++i)
        pack_marked(atlas.data(), w, 64, nullptr, out.data(), 2, nullptr, false, &tiny, 1);
    ok("short packs use one row and leave tuning untouched", tiny.chunk_rows == 1);
    bool exact = true, probed = false;
    for (unsigned i = 0; i < 17; ++i) {
        PackRun run;
        pack_marked(atlas.data(), w, h, nullptr, out.data(), 2, nullptr, false, &run, 1, blocks);
        exact &= out == ref && run.threads == 2 && run.elapsed_us > 0;
        if (!i)
            ok("first adaptive pack keeps the initial chunk after short jobs", run.chunk_rows == 2);
        probed |= run.chunk_rows != 2;
    }
    PackRun severe;
    pack_marked(atlas.data(), w, h, nullptr, out.data(), 2, nullptr, false, &severe, 2, blocks);
    ok("dynamic pack chunks remain byte-exact and expose measured runs", exact && out == ref);
    ok("dynamic pack chunks separate contention and periodically probe", probed && severe.chunk_rows == 1);
}

static void bench()
{
    const std::vector<uint8_t> a = busy_frame();
    std::vector<uint8_t> packed(block_bytes(W, H));
    for (unsigned threads : {1u, kMaxPackThreads}) {
        pack_blocks(a.data(), W, H, packed.data(), threads);
        const int n = 30;
        const auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < n; i++)
            pack_blocks(a.data(), W, H, packed.data(), threads);
        const double ms =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / n;
        std::printf("     packing a 1088x480 frame on %u thread%s takes %.2f ms on this machine\n", threads,
                    threads > 1 ? "s" : "", ms);
    }
    BlockCache cache;
    cache.set_mib(16);
    PackStats warm;
    pack_marked(a.data(), W, H, nullptr, packed.data(), 1, &warm, false, nullptr, 0, 0, &cache);
    const int n = 30;
    const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < n; ++i)
        pack_marked(a.data(), W, H, nullptr, packed.data(), 1, nullptr, false, nullptr, 0, 0, &cache);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / n;
    std::printf("     packing the repeated frame with a 16 MiB cache takes %.2f ms, %llu/%llu exact hits\n", ms,
                (unsigned long long)cache.hits(), (unsigned long long)cache.probes());
}

/* pack_block_rect: a rect of blocks, as pack_blocks gives them; block_differs:
 * a block whose own luma or reached chroma changed, not its untouched
 * neighbours. */
static void test_rect_and_differs()
{
    const std::vector<uint8_t> a = busy_frame();
    std::vector<uint8_t> whole(block_bytes(W, H));
    pack_blocks(a.data(), W, H, whole.data(), 1);
    const uint32_t bx0 = 13, by0 = 7, bx1 = 61, by1 = 40, bw = W / 4;
    std::vector<uint8_t> part((size_t)(bx1 - bx0) * (by1 - by0) * 8);
    pack_block_rect(a.data(), W, H, bx0, by0, bx1, by1, part.data());
    bool same = true;
    for (uint32_t by = by0; by < by1; by++)
        same = same && std::equal(part.begin() + (size_t)(by - by0) * (bx1 - bx0) * 8,
                                  part.begin() + (size_t)(by - by0 + 1) * (bx1 - bx0) * 8,
                                  whole.begin() + ((size_t)by * bw + bx0) * 8);
    ok("pack_block_rect packs a rect of blocks as pack_blocks does", same);
    /* Edge, narrow, and unaligned column spans must match full-frame scalar bit for bit. */
    std::vector<uint8_t> scalar(block_bytes(W, H));
    pack_blocks_scalar(a.data(), W, H, scalar.data());
    struct Span { uint32_t bx0, by0, bx1, by1; };
    const Span spans[] = {{0, 0, 1, 1}, {bw - 1, 0, bw, 4}, {bw - 5, H / 4 - 3, bw, H / 4}, {1, 5, 6, 8}, {0, 0, bw, 1}};
    bool edges_same = true;
    for (const Span &s : spans) {
        std::vector<uint8_t> p((size_t)(s.bx1 - s.bx0) * (s.by1 - s.by0) * 8);
        pack_block_rect(a.data(), W, H, s.bx0, s.by0, s.bx1, s.by1, p.data());
        for (uint32_t by = s.by0; by < s.by1; by++)
            edges_same = edges_same && std::equal(p.begin() + (size_t)(by - s.by0) * (s.bx1 - s.bx0) * 8,
                                                  p.begin() + (size_t)(by - s.by0 + 1) * (s.bx1 - s.bx0) * 8,
                                                  scalar.begin() + ((size_t)by * bw + s.bx0) * 8);
    }
    ok("pack_block_rect matches scalar on narrow, edge and right-boundary spans", edges_same);
    bool pool_same = true;
    static_assert(kMaxPackThreads == 2, "the native packer uses one persistent helper");
    for (unsigned t : {1u, 2u, 3u, 4u, 2u, 3u}) {
        std::vector<uint8_t> out(block_bytes(W, H));
        pack_blocks(a.data(), W, H, out.data(), t);
        pool_same = pool_same && out == scalar;
    }
    ok("two-participant worker pool caps larger requests and matches scalar", pool_same);
    std::vector<uint8_t> mask(scalar.size() / 8);
    bool exact = true;
    for (unsigned t : {3u, 1u, 2u, 3u}) {
        std::vector<uint8_t> out(scalar.size(), 77);
        for (size_t i = 0; i < mask.size(); ++i)
            mask[i] = (i * t % 29 < 17) ? 1 : i % 2 ? 0 : 2;
        pack_marked(a.data(), W, H, mask.data(), out.data(), t);
        for (size_t i = 0; i < out.size(); ++i)
            exact = exact && out[i] == (mask[i / 8] == 1 ? scalar[i] : 77);
    }
    ok("parallel sparse rows match scalar and preserve retained and moved blocks", exact);
    for (unsigned t : {1u, 2u, 3u}) {
        std::vector<uint8_t> out(scalar.size(), 77);
        PackStats stats;
        pack_marked(a.data(), W, H, mask.data(), out.data(), t, &stats, true);
        bool same = true;
        for (size_t i = 0; i < out.size(); ++i)
            same &= out[i] == (mask[i / 8] == 1 ? scalar[i] : 77);
        ok("batched RGB rows preserve copied blocks and match the scalar encoder",
           same && stats.batched && stats.rgb == (size_t)std::count(mask.begin(), mask.end(), 1));
    }
    std::fill(mask.begin(), mask.end(), uint8_t(0));
    for (uint32_t by = 3; by < 19; ++by)
        for (uint32_t bx = 7; bx < bw - 9; ++bx)
            mask[(size_t)by * bw + bx] = 1;
    std::vector<uint8_t> skewed(scalar.size(), 91);
    PackStats skewed_stats;
    pack_marked(a.data(), W, H, mask.data(), skewed.data(), 4, &skewed_stats);
    const size_t skewed_blocks = (size_t)(19 - 3) * (bw - 16);
    bool skewed_exact = skewed_stats.flat + skewed_stats.two + skewed_stats.luma + skewed_stats.rgb == skewed_blocks;
    for (size_t i = 0; i < skewed.size(); ++i)
        skewed_exact = skewed_exact && skewed[i] == (mask[i / 8] ? scalar[i] : 91);
    ok("two-participant packing balances a concentrated band and keeps exact bytes and statistics", skewed_exact);
    std::vector<uint8_t> b = a;
    b[(size_t)41 * W + 101] ^= 1;   /* a luma pixel of block (25, 10) */
    ok("block_differs: the block of a changed luma pixel, not its neighbour",
       block_differs(a.data(), b.data(), W, H, 25, 10) && !block_differs(a.data(), b.data(), W, H, 26, 10) &&
           !block_differs(a.data(), b.data(), W, H, 25, 11));
    b = a;
    b[(size_t)(H + 21) * W + 50] ^= 1;   /* U at column 50, row 21: pixels around 100,42 */
    ok("block_differs: a changed chroma sample's blocks and the one to its left it reaches",
       block_differs(a.data(), b.data(), W, H, 25, 10) && block_differs(a.data(), b.data(), W, H, 24, 10) &&
           !block_differs(a.data(), b.data(), W, H, 26, 10) && !block_differs(a.data(), b.data(), W, H, 25, 12));
}

/* block_rgb_sharp: a flat area comes back as block_rgb draws it; a darker
 * line a pixel wide on a lighter ground comes back darker, its ground beside
 * it lighter, and the picture's edge reads itself for the neighbour past it. */
static void test_sharp()
{
    std::vector<uint8_t> p(block_bytes(W, H), 0);
    for (size_t i = 0; i < p.size(); i += 8) {
        p[i] = 0x10; p[i + 1] = 0x84;   /* c0 = 0x8410, mid grey */
        p[i + 2] = 0x18; p[i + 3] = 0xC6;   /* c1 = 0xC618, light grey */
    }
    uint8_t a[3], b[3];
    block_rgb(p.data(), W, 9, 9, a);
    block_rgb_sharp(p.data(), W, H, 9, 9, b);
    ok("sharp: a flat area is left as it is", a[0] == b[0] && a[1] == b[1] && a[2] == b[2]);
    block_rgb_sharp(p.data(), W, H, 0, 0, b);
    ok("sharp: the corner pixel is drawn, flat", b[0] == a[0]);
    /* block 2's rows: selectors 1 (light) but column 1, 0 (mid grey): a line */
    uint8_t *blk = p.data() + 2 * 8;
    for (int r = 0; r < 4; r++)
        blk[4 + r] = (uint8_t)(1 | 0 << 2 | 1 << 4 | 1 << 6);
    uint8_t line[3], line_s[3], side[3], side_s[3];
    block_rgb(p.data(), W, 9, 1, line);
    block_rgb_sharp(p.data(), W, H, 9, 1, line_s);
    block_rgb(p.data(), W, 10, 1, side);
    block_rgb_sharp(p.data(), W, H, 10, 1, side_s);
    ok("sharp: the line is darker", line_s[0] < line[0]);
    ok("sharp: the ground beside it no darker", side_s[0] >= side[0]);
}

static void test_regions()
{
    // A repeating pattern is byte-reusable even when it has high contrast.
    std::vector<uint8_t> blocks(16 * 8);
    for (unsigned i = 0; i < 16; ++i) {
        blocks[i*8] = 255;
        blocks[i*8+4] = 1;
    }
    RegionStats pattern;
    pattern.sample(blocks.data(), 16, 16, 3, 3);
    ok("regions: repeated texture differs from flat colour",
       !pattern.sizes[0].within8 && !pattern.sizes[1].within8 && !pattern.sizes[2].within8 &&
       pattern.sizes[1].repeat && pattern.sizes[2].repeat);
    blocks[0] = 0;
    RegionStats nested;
    nested.sample(blocks.data(), 16, 16, 2, 3);
    ok("regions: a different sibling only breaks the outer repeat",
       nested.sizes[1].repeat && !nested.sizes[2].repeat);

    // Green level 1 gives 4 at selector 0 and 1 at selector 3.
    bool correct = true;
    for (unsigned anchor = 0; anchor < 16; ++anchor) {
        for (unsigned k = 0; k < 16; ++k) {
            std::memset(blocks.data(), 0, blocks.size());
            blocks[k*8] = 32;
            RegionStats s;
            s.sample(blocks.data(), 16, 16, anchor%4, anchor/4);
            for (unsigned i = 0; i < 3; ++i) {
                const unsigned side = 1u << i;
                const bool inside = anchor%4/side == k%4/side && anchor/4/side == k/4/side;
                const auto &a = s.sizes[i];
                correct &= a.samples == 1 && a.flat == (!inside || !i) && a.within2 == a.flat &&
                           a.within4 && a.within8 && a.repeat == (i && !inside);
            }
        }
    }
    ok("regions: every anchor and outlier position uses aligned squares", correct);
    std::memset(blocks.data()+15*8+4, 0xff, 4);
    RegionStats low;
    low.sample(blocks.data(), 16, 16, 0, 0);
    ok("regions: unused endpoint ignored and small differences retained",
       !low.sizes[2].flat && low.sizes[2].within2);
    blocks[15*8] = 0;
    RegionStats flat;
    flat.sample(blocks.data(), 16, 16, 0, 0);
    ok("regions: same decoded colour can have different bytes", flat.sizes[2].flat && !flat.sizes[2].repeat);
    RegionStats edge;
    edge.sample(blocks.data(), 12, 12, 2, 2);
    edge.sample(blocks.data(), 12, 12, 1, 1);
    ok("regions: partial edge squares excluded from denominators",
       edge.sizes[0].samples == 2 && edge.sizes[1].samples == 1 && !edge.sizes[2].samples);
}

static void test_chroma()
{
    const unsigned w = 12, h = 12;
    std::vector<uint8_t> atlas(w*h*3/2, 128), actual(w*h/2), ref(w*h/2);
    bool ranges = true, error = true;
    for (unsigned plane : {0u, w/2}) {
        for (unsigned row : {1u, 4u}) {
            for (unsigned d = 0; d <= 9; ++d) {
                auto &tap = atlas[(h+row)*w+plane+4];
                tap = 128 + d;
                pack_blocks_scalar(atlas.data(), w, h, actual.data());
                ChromaStats s;
                const auto *block = actual.data() + 32;
                s.sample(atlas.data(), w, h, 1, 1, block, block);
                tap = 128;
                const unsigned index = d <= 2 ? d : d <= 4 ? 3 : d <= 8 ? 4 : 5;
                for (unsigned i = 0; i < 5; ++i)
                    ranges &= s.bins[i].count == (i == index);
                ranges &= s.sampled == 1 && s.same == 1 && !s.near2 && !s.near4;
                if (d > 8)
                    continue;
                auto uniform = atlas;
                for (unsigned y = h; y < h*3/2; ++y)
                    std::memset(uniform.data()+y*w+plane, 128+(d+1)/2, w/2);
                pack_blocks_scalar(uniform.data(), w, h, ref.data());
                unsigned sum = 0, peak = 0;
                for (unsigned y = 4; y < 8; ++y)
                    for (unsigned x = 4; x < 8; ++x) {
                        uint8_t a[3], b[3];
                        block_rgb(actual.data(), w, x, y, a);
                        block_rgb(ref.data(), w, x, y, b);
                        for (int c = 0; c < 3; ++c) {
                            unsigned diff = std::abs(a[c]-b[c]);
                            sum += diff;
                            if (diff > peak)
                                peak = diff;
                        }
                    }
                const auto &bin = s.bins[index];
                error &= bin.abs_error == sum && bin.over8 == (peak > 8) &&
                         bin.identical == !std::memcmp(block, ref.data()+32, 8);
            }
        }
    }
    ok("chroma: both planes, vertical halo, right tap and all ranges", ranges);
    ok("chroma: error matches a full scalar midpoint pack", error);
    ChromaStats temporal;
    uint8_t dark[8] = {}, green[8] = {32}, blue[8] = {1};
    // Selector 3 mixes one third of the first endpoint into black.
    std::memset(green + 4, 0xff, 4);
    std::memset(blue + 4, 0xff, 4);
    temporal.sample(atlas.data(), w, h, 0, 0, dark, green);
    temporal.sample(atlas.data(), w, h, 0, 0, dark, blue);
    ok("chroma: temporal thresholds overlap for small channel changes",
       !temporal.same && temporal.near2 == 1 && temporal.near4 == 2);
    ChromaStats edges;
    pack_blocks_scalar(atlas.data(), w, h, actual.data());
    uint8_t black[8] = {};
    edges.sample(atlas.data(), w, h, 0, 0, actual.data(), black);
    edges.sample(atlas.data(), w, h, 2, 2, actual.data()+64, black);
    ok("chroma: clamp corner taps and reject large temporal changes",
       edges.bins[0].identical == 2 && !edges.same && !edges.near2 && !edges.near4);
}

static void test_hybrid()
{
    // Constant chroma with flat fills, two-tone text and a gradient.
    const unsigned w = 48, h = 16, n = w*h/16;
    std::vector<uint8_t> a(w*h*3/2, 128), ref(n*8), out(n*8), mask(n, 1);
    for (unsigned y = 0; y < h; ++y)
        for (unsigned x = 0; x < w; ++x)
            a[y*w+x] = x < 16 ? 17 : x < 32 ? ((x+y)%2 ? 12 : 240) : x+y*5;
    PackStats stats;
    pack_blocks_scalar(a.data(), w, h, ref.data());
    pack_blocks(a.data(), w, h, out.data(), 3, &stats);
    ok("hybrid: flat, two-colour and gradients have the reference bytes", out == ref);
#if defined(__SSE4_1__)
    ok("hybrid: worker counts include all three constant-chroma paths",
       stats.flat == 16 && stats.two == 16 && stats.luma == 16 && !stats.rgb);
#else
    ok("hybrid: portable fallback counts every block", stats.rgb == n);
#endif
    mask[0] = 0;
    mask[n-1] = 2;
    pack_marked(a.data(), w, h, mask.data(), out.data(), 2, &stats);
#if defined(__SSE4_1__)
    ok("hybrid: two three-block tails are part of RGB", stats.tail == 6 && stats.rgb == 6);
#endif
    ok("hybrid: counts exclude retained and moved blocks",
       stats.flat + stats.two + stats.luma + stats.rgb == 2*n - 2);
    // Dense masked rows bypass the constant-chroma classifier. A uniform
    // frame therefore exercises the RGB transpose's fused flat-block path.
    const unsigned fw = 128, fh = 16, fn = fw*fh/16;
    std::vector<uint8_t> flat_atlas(fw*fh*3/2, 128), flat_ref(fn*8), flat_out(fn*8, 91), flat_mask(fn, 1);
    for (unsigned i = 5; i < fn; i += fw/4)
        flat_mask[i] = 0;
    PackStats fused;
    pack_blocks_scalar(flat_atlas.data(), fw, fh, flat_ref.data());
    pack_marked(flat_atlas.data(), fw, fh, flat_mask.data(), flat_out.data(), 1, &fused, true);
    bool fused_exact = fused.batched &&
                       fused.rgb == (size_t)std::count(flat_mask.begin(), flat_mask.end(), uint8_t(1));
    for (size_t i = 0; i < flat_out.size(); ++i)
        fused_exact &= flat_out[i] == (flat_mask[i / 8] ? flat_ref[i] : 91);
    ok("hybrid: fused flat RGB blocks match scalar and preserve retained blocks", fused_exact);
#if defined(__SSE4_1__)
    ok("hybrid: RGB telemetry separates fused flat blocks from general fits",
       fused.rgb_flat == fused.rgb && !fused.rgb_fit);
#endif
    bool same = true;
    for (unsigned plane : {0u, w/2}) {
        for (unsigned y : {1u, 4u}) {
            auto b = a;
            b[(h+y)*w+8+plane] = 255;
            pack_blocks_scalar(b.data(), w, h, ref.data());
            pack_block_rect(b.data(), w, h, 0, 1, 4, 2, out.data());
            same &= !std::memcmp(out.data(), ref.data()+w*2, 32);
        }
    }
    ok("hybrid: rightmost chroma tap on both filter rows and planes", same);
    unsigned seed = 17;
    auto byte = [&]() { seed = 1664525*seed + 1013904223; return seed >> 24; };
    for (unsigned i = 0; i < 2048; ++i) {
        const unsigned u = byte(), v = byte(), light = byte(), dark = byte();
        for (unsigned j = 0; j < w*h; ++j)
            a[j] = i%3 ? ((byte() & 1) ? light : dark) : byte();
        for (unsigned j = w*h; j < a.size(); ++j)
            a[j] = j%w < w/2 ? u : v;
        pack_blocks_scalar(a.data(), w, h, ref.data());
        pack_blocks(a.data(), w, h, out.data(), 1);
        same &= out == ref;
    }
    ok("hybrid: saturated colours and close endpoints match scalar", same);

    // Force the general RGB path across vector batches and a narrow tail.
    // It includes saturated endpoints, close colours and every selector row.
    const unsigned nw = 68, nh = 12, nn = nw*nh/16;
    std::vector<uint8_t> noisy(nw*nh*3/2), noisy_ref(nn*8), noisy_out(nn*8, 0);
    for (size_t i = 0; i < noisy.size(); ++i)
        noisy[i] = uint8_t((i*37 + i/17*91 + (i%5)*53) & 255);
    PackStats noisy_stats;
    pack_blocks_scalar(noisy.data(), nw, nh, noisy_ref.data());
    pack_blocks(noisy.data(), nw, nh, noisy_out.data(), 1, &noisy_stats);
    ok("hybrid: nonuniform vector batches and narrow tails match scalar",
       noisy_out == noisy_ref && noisy_stats.rgb_flat + noisy_stats.rgb_fit == noisy_stats.rgb &&
       noisy_stats.rgb_fit == noisy_stats.rgb);
}

static void test_block_cache()
{
    BlockCache cache;
    ok("cache: unsupported sizes are rejected", !cache.set_mib(2) && !cache.bytes());
    ok("cache: one MiB profile allocates exactly its budget", cache.set_mib(1) && cache.bytes() == 1024 * 1024);

    uint8_t rgb[48], changed[48], packed[8], found[8]{};
    for (unsigned i = 0; i < sizeof rgb; ++i)
        rgb[i] = uint8_t(i * 37 + 11);
    std::memcpy(changed, rgb, sizeof rgb);
    changed[47] ^= 1;
    for (unsigned i = 0; i < sizeof packed; ++i)
        packed[i] = uint8_t(i * 19 + 3);
    ok("cache: a miss counts as a probe", !cache.lookup(rgb, found) && cache.probes() == 1 && !cache.hits());
    cache.remember(rgb, packed);
    ok("cache: an exact key restores all packed bytes",
       cache.lookup(rgb, found) && !std::memcmp(found, packed, 8) && cache.hits() == 1);
    ok("cache: a changed effective RGB byte cannot reuse the entry", !cache.lookup(changed, found));
    ok("cache: caller and helper tables are independent", !cache.lookup(rgb, found, 1));
    cache.remember(rgb, packed, 1);
    ok("cache: helper table restores its own exact entry", cache.lookup(rgb, found, 1));
    cache.clear();
    ok("cache: clear drops entries and cumulative counters",
       !cache.lookup(rgb, found) && cache.probes() == 1 && !cache.hits());

    const unsigned w = 68, h = 16, n = w * h / 16;
    std::vector<uint8_t> atlas(w * h * 3 / 2), ref(n * 8), out(n * 8);
    for (size_t i = 0; i < atlas.size(); ++i)
        atlas[i] = uint8_t(i * 37 + i / 17 * 91 + (i % 5) * 53);
    pack_blocks_scalar(atlas.data(), w, h, ref.data());
    cache.clear();
    PackStats first, second;
    pack_marked(atlas.data(), w, h, nullptr, out.data(), 1, &first, false, nullptr, 0, 0, &cache);
    const bool first_exact = out == ref;
    std::fill(out.begin(), out.end(), 0);
    pack_marked(atlas.data(), w, h, nullptr, out.data(), 1, &second, false, nullptr, 0, 0, &cache);
    ok("cache: repeated frame remains byte-exact", first_exact && out == ref);
    ok("cache: repeated general RGB blocks avoid their fits",
       second.cached > 0 && second.rgb_fit + second.cached == second.rgb && cache.hits() == second.cached);

    // Exercise concurrent caller/helper access to their disjoint tables.
    for (unsigned i = 0; i < 8; ++i)
        pack_marked(atlas.data(), w, h, nullptr, out.data(), 2, nullptr, false, nullptr, 0, n, &cache);
    ok("cache: dual packing remains exact under repeated concurrent use", out == ref);
    ok("cache: disabling releases its full budget", cache.set_mib(0) && !cache.bytes());
}

static void test_map_motion()
{
    constexpr unsigned w = 1920, h = 720;
    constexpr size_t blocks = size_t(w / 4) * (h / 4);
    std::vector<uint8_t> atlas(size_t(w) * h * 3 / 2);
    std::vector<uint8_t> scalar(blocks * 8), fast(blocks * 8);
    unsigned seed = 0x1537a91u;
    bool same = true;
    for (unsigned trial = 0; trial < 3 && same; ++trial) {
        for (auto &value : atlas) {
            seed = seed * 1664525u + 1013904223u;
            value = uint8_t(seed >> 24);
        }
        pack_map_motion(atlas.data(), nullptr, scalar.data(), false);
        pack_map_motion(atlas.data(), nullptr, fast.data(), true);
        same = scalar == fast;
    }
    ok("native motion packer matches its scalar reference on arbitrary input", same);

    std::vector<uint8_t> mask(blocks), before(blocks * 8), expected;
    for (size_t i = 0; i < blocks; ++i)
        mask[i] = i % 11 == 0 ? 1 : i % 7 == 0 ? 2 : 0;
    for (auto &value : before) {
        seed = seed * 1664525u + 1013904223u;
        value = uint8_t(seed >> 24);
    }
    expected = before;
    fast = before;
    pack_map_motion(atlas.data(), mask.data(), expected.data(), false);
    pack_map_motion(atlas.data(), mask.data(), fast.data(), true);
    bool preserved = fast == expected;
    for (size_t i = 0; i < blocks && preserved; ++i)
        if (mask[i] != 1)
            preserved = !std::memcmp(fast.data() + i * 8, before.data() + i * 8, 8);
    ok("native motion mask preserves unmarked and copied blocks", preserved);

    fast = before;
    struct Job { const uint8_t *src, *previous; uint8_t *dst, *mask; };
    Job fit{atlas.data(), nullptr, fast.data(), mask.data()};
    PackRun run;
    run_map_rows([](void *p, unsigned first, unsigned end) {
        const auto &j = *static_cast<Job *>(p);
        pack_motion_rows(j.src, j.mask, j.dst, first, end);
    }, &fit, run);
    ok("shared motion rows preserve the same masked blocks as scalar",
       fast == expected && run.caller_rows + run.helper_rows == h / 4);

    using crs::MapRD;
#if CR_MAP_FOCUS
    {
        std::vector<uint8_t> src(w*4), old(w*4), dst(w*4, 42);
        src[3*w+15] = CR_MAP_EDGE;
        const bool quiet = !MapRD::has_edge(src.data());
        ++src[3*w+15];
        ok("guard checks even the final pixel and preserves thin strokes",
           quiet && MapRD::has_edge(src.data()));
        constexpr unsigned low = CR_MAP_LUMA_ONLY ? 24 : 32;
        constexpr unsigned high = CR_MAP_LUMA_ONLY ? 248 : 240;
        for (unsigned y = 0; y < 4; ++y) {
            std::fill_n(src.data()+y*w, 8, 24);
            std::fill_n(src.data()+y*w+8, 8, 255);
            std::fill_n(old.data()+y*w, 8, low);
            std::fill_n(old.data()+y*w+8, 8, high);
        }
        old[1] = old[w+14] = old[3*w+6] = 0;
        const auto cbits = MapRD::faded<2>(src.data(), old.data(), dst.data());
        ok("chroma mask uses pairs, respects boundaries and saturates",
           cbits == 129 && dst[1] == low && dst[w+15] == high &&
           dst[16] == 42 && dst[w*2] == 42);
        const auto ybits = MapRD::faded<4>(src.data(), old.data(), dst.data());
        ok("luma mask uses four-sample blocks and both horizontal cells",
           ybits == 11 && dst[3*w+1] == low && dst[3*w+15] == high && dst[3*w+16] == 42);
    }
#endif
    auto shown = atlas;
    for (size_t i = 0; i < shown.size(); i += 73)
        shown[i] ^= 127;
    std::vector<uint8_t> serial(atlas.size()), shared(atlas.size()), activity(blocks);
    MapRD::prepare(atlas.data(), shown.data(), serial.data(), mask.data(), {}, 0, h / 4);
    Job plan{atlas.data(), shown.data(), shared.data(), activity.data()};
    run_map_rows([](void *p, unsigned first, unsigned end) {
        const auto &j = *static_cast<Job *>(p);
        MapRD::prepare(j.src, j.previous, j.dst, j.mask, {}, first, end);
    }, &plan, run);
    ok("shared luma and both chroma planes agree across row boundaries",
       serial == shared && activity == mask && run.caller_rows + run.helper_rows == h / 4 &&
       MapRD::count(activity) == unsigned(std::count(mask.begin(), mask.end(), uint8_t(1))));

    // A strip can be fitted as soon as its two chroma rows and luma
    // mask are ready. Poison all other rows to catch a neighbour read.
    expected = fast = before;
    pack_map_motion(serial.data(), mask.data(), expected.data(), false);
    std::fill(shared.begin(), shared.end(), 0xa5);
    std::fill(activity.begin(), activity.end(), 0xff);
    struct Fused { Job plan; uint8_t *packed; } fused{plan, fast.data()};
    run_map_rows([](void *p, unsigned first, unsigned end) {
        const auto &job = *static_cast<Fused *>(p);
        const auto &j = job.plan;
        MapRD::prepare(j.src, j.previous, j.dst, j.mask, {}, first, end);
        pack_motion_rows(j.dst, j.mask, job.packed, first, end);
    }, &fused, run);
    ok("fused scan and fit match independent scalar packing on all three planes",
       serial == shared && activity == mask && fast == expected &&
       run.caller_rows + run.helper_rows == h / 4);

    // Exercise the weak-edge mode explicitly. Uniform random pixels almost
    // always select the high-contrast path. Include both ends of the range.
    std::fill(atlas.begin(), atlas.end(), 128);
    const uint8_t rows[][4] = {{0, 4, 8, 12}, {112, 120, 136, 148},
                               {104, 116, 132, 144}, {239, 243, 251, 255}};
    for (unsigned y = 0; y < 4; ++y)
        std::memcpy(atlas.data() + y*w, rows, sizeof(rows));
    pack_map_motion(atlas.data(), nullptr, scalar.data(), false);
    pack_map_motion(atlas.data(), nullptr, fast.data(), true);
#if defined(CR_MAP_DETAIL) && CR_MAP_DETAIL
    ok("detail motion retains four luma levels through the binary span limit",
       fast == scalar && fast[4] == 0x2d && fast[12] == 0x2d && fast[28] == 0x2d);
#else
    ok("native motion preserves edge polarity through the binary span limit",
       fast == scalar && fast[4] == 0x05 && fast[12] == 0x05 && fast[28] == 0x05);
#endif
    ok("higher contrast retains both intermediate shades", fast[20] == 0x2d);
    uint8_t dark[3], light[3];
    block_rgb(fast.data(), w, 12, 0, dark);
    block_rgb(fast.data(), w, 15, 0, light);
    ok("bright edge endpoints saturate without wrapping", dark[1] > 224 && light[1] > dark[1]);

    // Contrast selects the chroma grid. A strong edge with the same
    // chroma retains a tint that a weak edge can share with neutral.
    std::fill(atlas.begin(), atlas.end(), 128);
    for (unsigned y = 0; y < 4; ++y)
        for (unsigned x = 0; x < 24; ++x)
            if (x % 4 < 2)
                atlas[y*w+x] = x < 8 ? 112 : 96;
    for (unsigned y = h; y < h+2; ++y)
        for (unsigned x = 0; x < 12; ++x)
            atlas[y*w+x] = x >= 10 ? 160 : x >= 8 ? 156 : x % 4 < 2 ? 128 : 132;
    pack_map_motion(atlas.data(), nullptr, fast.data());
#if defined(CR_MAP_DETAIL) && CR_MAP_DETAIL == 3
    ok("fine chroma retains the weak tint as well as the strong tint",
       std::memcmp(fast.data(), fast.data()+8, 8) && std::memcmp(fast.data()+16, fast.data()+24, 8));
#else
    ok("weak chroma ties share an ID and strong edges keep their tint",
       !std::memcmp(fast.data(), fast.data()+8, 8) && std::memcmp(fast.data()+16, fast.data()+24, 8));
#endif
    ok("saturated chroma retains distinct endpoints", std::memcmp(fast.data()+32, fast.data()+40, 8));
}

int main()
{
    test_rect_and_differs();
    test_rgb_matches_atlas_shader();
    test_simd_equals_scalar();
    test_regions();
    test_chroma();
    test_hybrid();
    test_block_cache();
    test_map_motion();
    test_layout();
    test_sharp();
    test_flat_and_two_level();
    test_busy_frame();
    test_dynamic_pack_chunks();
    bench();
    if (failures) {
        std::printf("%d FAILED\n", failures);
        return 1;
    }
    std::printf("all ok\n");
    return 0;
}
