/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Robert Nisipeanu */
/* kit/palette.h: the index layout (4 pixels in 3 bytes, 6 bits each), the
 * nearest colour, a fit that keeps a picture of few colours as it is and a
 * map-like one within a few levels, a rect's packing the same bytes as the
 * whole picture's there, and the error it reports. */
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <vector>

#include "block_pack.h"
#include "palette.h"
#include "yuv_atlas.h"

using namespace crk;

static int failures = 0;
static void ok(const char *what, bool good)
{
    std::printf("%s %s\n", good ? "ok  " : "FAIL", what);
    failures += !good;
}

static const uint32_t W = 256, H = 128;

template <typename F, typename G, typename K> static std::vector<uint8_t> make_atlas(F f, G u, K v)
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

static void test_layout()
{
    std::vector<uint8_t> idx(palette_bytes(W, H), 0);
    /* row 1, group 2: indexes 5, 63, 0, 42 */
    const uint32_t v = 5 | 63 << 6 | 0 << 12 | 42 << 18;
    uint8_t *p = idx.data() + palette_texels_w(W) * 1 + 2 * 3;
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    ok("layout: 4 pixels in 3 bytes, 6 bits each, the left pixel in the low bits",
       palette_index(idx.data(), W, 8, 1) == 5 && palette_index(idx.data(), W, 9, 1) == 63 &&
           palette_index(idx.data(), W, 10, 1) == 0 && palette_index(idx.data(), W, 11, 1) == 42 &&
           palette_index(idx.data(), W, 8, 0) == 0);
    ok("a 1920x720 map is 1440x720 texels, 1,036,800 bytes",
       palette_texels_w(1920) == 1440 && palette_bytes(1920, 720) == 1036800);
    Palette pal;
    const uint8_t rgb[] = {0, 0, 0, 255, 255, 255, 200, 30, 30};
    pal.set(rgb, 3);
    ok("nearest colour", pal.index_of(10, 10, 10) == 0 && pal.index_of(240, 250, 230) == 1 &&
                             pal.index_of(190, 60, 40) == 2 && pal.index_of(150, 160, 150) == 1);
    ok("the texture: RGBA, opaque, unused colours black",
       pal.rgba()[4] == 255 && pal.rgba()[11] == 255 && pal.rgba()[8] == 200 && pal.rgba()[12] == 0 &&
           pal.rgba()[63 * 4 + 3] == 255);
}

/* error of the drawn picture against the atlas's RGB, as PSNR */
static double psnr_of(const std::vector<uint8_t> &a, Palette &pal, std::vector<uint8_t> *idx, uint64_t *err)
{
    idx->assign(palette_bytes(W, H), 0);
    *err = pal.pack_rect(a.data(), W, H, 0, 0, W / 4, H / 4, idx->data(), palette_texels_w(W));
    std::vector<uint8_t> rgb((size_t)W * H * 3);
    atlas_to_rgb(a.data(), W, H, rgb.data());
    double se = 0;
    uint64_t se_int = 0;
    for (uint32_t y = 0; y < H; y++)
        for (uint32_t x = 0; x < W; x++) {
            uint8_t o[3];
            palette_rgb(idx->data(), pal.rgba(), W, x, y, o);
            for (int c = 0; c < 3; c++) {
                const int d = o[c] - rgb[((size_t)y * W + x) * 3 + c];
                se += (double)d * d;
                se_int += (uint64_t)(d * d);
            }
        }
    ok("pack_rect's error is the drawn picture's", se_int == *err);
    const double mse = se / ((double)W * H * 3);
    return mse == 0 ? 99 : 10 * std::log10(255.0 * 255.0 / mse);
}

static void test_fit()
{
    /* a few flat colours in 8x8 squares (chroma flat over each square) */
    const int ys[] = {20, 90, 160, 235}, us[] = {100, 128, 160}, vs[] = {110, 128, 170};
    auto few = make_atlas([&](uint32_t x, uint32_t y) { return ys[(x / 8 + y / 8) % 4]; },
                          [&](uint32_t x, uint32_t y) { return us[(x / 4 + y / 4) % 3]; },
                          [&](uint32_t x, uint32_t y) { return vs[(x / 4 + 2 * (y / 4)) % 3]; });
    Palette pal;
    pal.fit(few.data(), W, H);
    std::vector<uint8_t> idx;
    uint64_t err;
    const double p1 = psnr_of(few, pal, &idx, &err);
    char name[120];
    std::snprintf(name, sizeof name, "a picture of flat colours (%u fitted, %zu bins): %.1f dB", pal.size(), pal.bins(), p1);
    ok(name, pal.size() > 0 && pal.size() <= kPaletteColours && p1 > 34);
    /* map-like: dark ground, light lines a pixel wide, a blue route, noise */
    std::srand(3);
    auto map = make_atlas(
        [](uint32_t x, uint32_t y) {
            return (x % 23 == 5 || y % 17 == 3) ? 180 : (std::abs((int)x - 2 * (int)y) < 6 ? 110 : 30 + std::rand() % 6);
        },
        [](uint32_t x, uint32_t y) { return std::abs((int)(2 * x) - 2 * (int)(2 * y)) < 6 ? 200 : 132; },
        [](uint32_t x, uint32_t y) { return std::abs((int)(2 * x) - 2 * (int)(2 * y)) < 6 ? 90 : 124; });
    pal.fit(map.data(), W, H);
    const double p2 = psnr_of(map, pal, &idx, &err);
    std::snprintf(name, sizeof name, "a map-like picture: %.1f dB with %u colours (%zu bins)", p2, pal.size(), pal.bins());
    ok(name, p2 > 33);
    /* a rect packs what the whole packing has there */
    std::vector<uint8_t> part((size_t)5 * 3 * 4 * 3, 0);
    pal.pack_rect(map.data(), W, H, 7, 4, 12, 7, part.data(), 5 * 3);
    bool same = true;
    for (uint32_t y = 0; y < 12; y++)
        for (uint32_t i = 0; i < 15; i++)
            same = same && part[y * 15 + i] == idx[(size_t)(16 + y) * palette_texels_w(W) + 21 + i];
    ok("a rect's indexes are the whole picture's there", same);
    /* a fit is the same for the same picture */
    Palette again;
    again.fit(map.data(), W, H);
    bool equal = again.size() == pal.size();
    for (size_t i = 0; equal && i < kPaletteTextureBytes; i++)
        equal = again.rgba()[i] == pal.rgba()[i];
    ok("fit is deterministic", equal);
}

static void bench()
{
    const uint32_t w = 1920, h = 720;
    std::vector<uint8_t> a((size_t)w * atlas_height(h));
    std::srand(5);
    for (size_t i = 0; i < a.size(); i++)
        a[i] = (uint8_t)((i % 1920) / 30 * 7 + (i / 1920) % 13 * 3 + std::rand() % 4);
    std::vector<uint8_t> idx(palette_bytes(w, h));
    Palette pal;
    timespec t0, t1, t2;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    pal.fit(a.data(), w, h);
    clock_gettime(CLOCK_MONOTONIC, &t1);
    pal.pack_rect(a.data(), w, h, 0, 0, w / 4, h / 4, idx.data(), palette_texels_w(w));
    clock_gettime(CLOCK_MONOTONIC, &t2);
    timespec t3;
    pal.pack_rect(a.data(), w, h, 0, 0, w / 4, h / 4, idx.data(), palette_texels_w(w));
    clock_gettime(CLOCK_MONOTONIC, &t3);
    auto ms = [](timespec a, timespec b) { return (b.tv_sec - a.tv_sec) * 1e3 + (b.tv_nsec - a.tv_nsec) / 1e6; };
    std::printf("     fitting a 1920x720 frame (%zu bins) takes %.2f ms, indexing it whole %.2f ms (again, its colours "
                "looked up: %.2f ms) on this machine\n",
                pal.bins(), ms(t0, t1), ms(t1, t2), ms(t2, t3));
}

/* A map-like picture of w x h: streets on a grid, their shade varying, so
 * any shift is told from another; scrolled: its rows moved down by dy, the
 * rows it gained new. */
static std::vector<uint8_t> street_atlas(uint32_t w, uint32_t h, int dy, uint32_t seed)
{
    std::vector<uint8_t> a((size_t)w * atlas_height(h), 128);
    for (uint32_t y = 0; y < h; y++) {
        const int fy = (int)y - dy;   /* the row it shows of the picture before */
        for (uint32_t x = 0; x < w; x++) {
            unsigned v = 40;
            if (fy < 0)
                v = (x * 7 + y * 13 + seed) % 200;   /* gained: new */
            else if (fy % 23 < 3 || (x + fy / 2) % 37 < 4)
                v = 200 + (x / 9 + fy / 5) % 50;
            a[(size_t)y * w + x] = (uint8_t)v;
        }
    }
    return a;
}

static void test_motion()
{
    const uint32_t w = 640, h = 240;
    const std::vector<uint8_t> a = street_atlas(w, h, 0, 1);
    bool found = true;
    for (int dy : {2, 6, 14, 30, -8, -20}) {
        const std::vector<uint8_t> b = street_atlas(w, h, dy, 2);
        found = found && scroll_estimate(a.data(), b.data(), w, h, 32) == dy;
    }
    ok("scroll_estimate: the rows a picture moved, down or up", found);
    ok("scroll_estimate: none for the same picture", scroll_estimate(a.data(), a.data(), w, h, 32) == 0);
    std::vector<uint8_t> other = a;
    for (size_t i = 0; i < (size_t)w * h; i++)
        other[i] = (uint8_t)((i * 2654435761u) >> 24);
    ok("scroll_estimate: none for another picture", scroll_estimate(a.data(), other.data(), w, h, 32) == 0);
    ok("scroll_estimate: none past max", scroll_estimate(a.data(), street_atlas(w, h, 40, 2).data(), w, h, 32) == 0);

    std::vector<uint8_t> r = a, scratch;
    roll_atlas(r.data(), w, h, 10, &scratch);
    bool rolled = true;
    for (uint32_t y = 0; y < h; y++)
        rolled = rolled && r[(size_t)y * w + 3] == a[(size_t)((y + h - 10) % h) * w + 3];
    for (uint32_t c = 0; c < h / 2; c++)
        rolled = rolled && r[(size_t)(h + c) * w + 5] == a[(size_t)(h + (c + h / 2 - 5) % (h / 2)) * w + 5];
    roll_atlas(r.data(), w, h, -10, &scratch);
    ok("roll_atlas: luma rows by dy, chroma by dy / 2, the foot's at the top; and back", rolled && r == a);

    std::vector<uint8_t> half((size_t)(w / 2) * atlas_height(h / 2));
    std::vector<uint8_t> flat((size_t)w * atlas_height(h));
    for (uint32_t y = 0; y < h; y++)
        for (uint32_t x = 0; x < w; x++)
            flat[(size_t)y * w + x] = (uint8_t)((x / 2) * 2 + (y & 1));   /* a 2x2 mean of x/2*2 + 0.5 */
    for (uint32_t y = 0; y < h / 2; y++)
        for (uint32_t x = 0; x < w; x++)
            flat[(size_t)(h + y) * w + x] = (uint8_t)(x < w / 2 ? 100 : 200);
    half_atlas(flat.data(), w, h, half.data());
    bool means = true;
    for (uint32_t y = 0; y < h / 2; y++)
        for (uint32_t x = 0; x < w / 2; x++)
            means = means && half[(size_t)y * (w / 2) + x] == (uint8_t)((4 * 2 * x + 2 + 2) / 4);
    for (uint32_t y = 0; y < h / 4; y++)
        for (uint32_t x = 0; x < w / 2; x++)
            means = means && half[(size_t)(h / 2 + y) * (w / 2) + x] == (x < w / 4 ? 100 : 200);
    ok("half_atlas: each sample the mean of 2x2, U and V kept apart", means);

    /* the motion twin: rolled and glided indexes read back as written */
    std::vector<uint8_t> idx(palette_bytes(w, h)), hidx(palette_bytes(w / 2, h / 2));
    for (size_t i = 0; i < idx.size(); i++)
        idx[i] = (uint8_t)(i * 37 + 11);
    for (size_t i = 0; i < hidx.size(); i++)
        hidx[i] = (uint8_t)(i * 53 + 7);
    uint8_t pal[256];
    for (int i = 0; i < 64; i++)
        pal[4 * i] = pal[4 * i + 1] = pal[4 * i + 2] = (uint8_t)(i * 4), pal[4 * i + 3] = 255;
    bool twin = true;
    const uint32_t roll = 18, glide = 5, fx0 = 160, fx1 = 480;
    for (uint32_t y = 0; y < h; y += 7)
        for (uint32_t x = 0; x < w; x += 3) {
            uint8_t rgb[3];
            palette_motion_rgb(idx.data(), hidx.data(), pal, w, h, roll, glide, fx0, fx1, x, y, rgb);
            const uint32_t r = (y + glide) % h;
            const unsigned q = x >= fx0 && x < fx1 ? palette_index(idx.data(), w, x, (r + roll) % h)
                                                   : palette_index(hidx.data(), w / 2, x / 2, (r / 2 + roll / 2) % (h / 2));
            twin = twin && rgb[0] == q * 4;
        }
    ok("palette_motion_rgb: frame row (y + glide) at texel row + roll, the sides at half size", twin);
}

int main()
{
    test_layout();
    test_fit();
    test_motion();
    bench();
    if (failures) {
        std::printf("%d FAILED\n", failures);
        return 1;
    }
    std::printf("all ok\n");
    return 0;
}
