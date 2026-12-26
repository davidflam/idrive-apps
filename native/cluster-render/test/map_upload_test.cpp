/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 Robert Nisipeanu */
/* Host test for the map quad placement (map_geometry.h), the dirty-tile
 * upload plan (dirty_tiles.h) and the upload pacer (upload_pacer.h): where
 * the quad goes in the Map slot, the whole-panel slot and the HUD; which
 * tiles a change dirties, how runs merge, when the plan becomes the whole
 * frame; that writing a plan's rectangles over the previous frame always
 * yields the new one, with disjoint rectangles and no unchanged tile; that
 * the noise filter leaves only differences within its threshold, adds up
 * drift, and writes settled tiles on time; that a refused write stops there
 * and reports the bytes taken; and that paced uploads keep to their byte
 * rate, and how many whole and partial writes the default budget lets
 * through a second. */
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "../kit/dirty_tiles.h"
#include "../kit/map_geometry.h"
#include "../kit/upload_pacer.h"
#include "../src/map_upload.h"
#include "../src/map_rd.h"
#include "../src/map_schedule.h"
#include "temporal_decode.h"

using namespace crk;
using crs::MapUpload;

static int failures;
static void ok(const char *name, bool cond)
{
    std::printf("%-4s %s\n", cond ? "ok" : "FAIL", name);
    if (!cond) failures++;
}

static bool quad_is(const QuadRect &q, uint32_t x, uint32_t y, uint32_t w, uint32_t h)
{
    if (q.x == x && q.y == y && q.w == w && q.h == h)
        return true;
    std::printf("     got %u,%u %ux%u, want %u,%u %ux%u\n", q.x, q.y, q.w, q.h, x, y, w, h);
    return false;
}

static bool rect_is(const PixelRect &r, uint32_t x, uint32_t y, uint32_t w, uint32_t h)
{
    if (r.x == x && r.y == y && r.w == w && r.h == h)
        return true;
    std::printf("     got %u,%u %ux%u, want %u,%u %ux%u\n", r.x, r.y, r.w, r.h, x, y, w, h);
    return false;
}

struct Frame {
    uint32_t w, h, bpp;
    std::vector<uint8_t> px;
    Frame(uint32_t w_, uint32_t h_, uint32_t bpp_, uint8_t fill = 0) : w(w_), h(h_), bpp(bpp_), px((size_t)w_ * h_ * bpp_, fill) {}
    uint8_t *at(uint32_t x, uint32_t y) { return px.data() + ((size_t)y * w + x) * bpp; }
};

/* Writes the plan's rectangles from cur over tex, through pack_rect, the way
 * the producer writes them into the texture. */
static void apply_plan(const UploadPlan &p, const Frame &cur, Frame *tex)
{
    std::vector<uint8_t> scratch;
    for (const PixelRect &r : p.rects) {
        const uint8_t *src = pack_rect(cur.px.data(), cur.w, cur.bpp, r, &scratch);
        for (uint32_t y = 0; y < r.h; y++)
            std::memcpy(tex->at(r.x, r.y + y), src + (size_t)y * r.w * cur.bpp, (size_t)r.w * cur.bpp);
    }
}

static void test_geometry()
{
    ok("map slot 1088x480, native texture: fills the scene 1:1", quad_is(map_quad(1088, 480, 1088, 480), 0, 0, 1088, 480));
    ok("whole-panel 1920x720: the map area, centred", quad_is(map_quad(1920, 720, 1088, 480), 416, 120, 1088, 480));
    ok("map slot, 720x320 texture: height-limited, centred", quad_is(map_quad(1088, 480, 720, 320), 4, 0, 1080, 480));
    ok("whole-panel, 720x320 texture: inside the map area", quad_is(map_quad(1920, 720, 720, 320), 420, 120, 1080, 480));
    ok("map slot, 816x360 texture (34:15): exact fill", quad_is(map_quad(1088, 480, 816, 360), 0, 0, 1088, 480));
    ok("HUD 800x480 keeps its original smaller map", quad_is(map_quad(800, 480, 1088, 480), 173, 140, 453, 200));
    ok("square texture in the map slot: pillarboxed", quad_is(map_quad(1088, 480, 480, 480), 304, 0, 480, 480));

    ok("1088x480 is a valid texture", texture_size_error(1088, 480) == nullptr);
    ok("720x320 is a valid texture", texture_size_error(720, 320) == nullptr);
    ok("larger than the map area is refused", texture_size_error(1090, 480) != nullptr);
    ok("odd size is refused", texture_size_error(1087, 480) != nullptr);
    ok("width not a multiple of 4 is refused", texture_size_error(750, 330) != nullptr);
    ok("smaller than 64x32 is refused", texture_size_error(60, 30) != nullptr);

    /* full_panel: the map covers the whole panel */
    ok("full panel, 1920x720 texture: fills the panel 1:1", quad_is(map_quad(1920, 720, 1920, 720, true), 0, 0, 1920, 720));
    ok("full panel, 1088x480 texture: height-limited, centred", quad_is(map_quad(1920, 720, 1088, 480, true), 144, 0, 1632, 720));
    ok("full panel on the map slot: as without it", quad_is(map_quad(1088, 480, 1088, 480, true), 0, 0, 1088, 480));
    ok("full panel on the HUD: as without it", quad_is(map_quad(800, 480, 1088, 480, true), 173, 140, 453, 200));
    ok("full panel: 1920x720 is a valid texture", texture_size_error(1920, 720, true) == nullptr);
    ok("full panel: larger than the panel is refused", texture_size_error(1924, 720, true) != nullptr);
    ok("map area: 1920x720 is still refused", texture_size_error(1920, 720) != nullptr);
}

static void test_plan()
{
    const uint32_t W = 1088, H = 480, B = 3, T = kTileSize;
    Frame a(W, H, B, 7), b(W, H, B, 7);

    UploadPlan p = plan_upload(a.px.data(), b.px.data(), W, H, B, T, T);
    ok("1088x480 has 17x8 = 136 tiles", p.tiles == 136);
    ok("equal frames: nothing to write", p.rects.empty() && p.dirty_tiles == 0 && p.bytes == 0 && !p.whole);

    b.at(100, 70)[1] = 9;
    p = plan_upload(a.px.data(), b.px.data(), W, H, B, T, T);
    ok("one changed pixel dirties its one tile",
       p.dirty_tiles == 1 && p.rects.size() == 1 && rect_is(p.rects[0], 64, 64, 64, 64) && p.bytes == 64 * 64 * 3);

    b = a;
    b.at(10, 470)[0] = 1;
    p = plan_upload(a.px.data(), b.px.data(), W, H, B, T, T);
    ok("the last tile row is partial (32 rows)", p.rects.size() == 1 && rect_is(p.rects[0], 0, 448, 64, 32));

    b = a;
    b.at(64, 0)[0] = 1;
    b.at(191, 63)[2] = 1;
    b.at(1087, 0)[0] = 1;
    p = plan_upload(a.px.data(), b.px.data(), W, H, B, T, T);
    ok("adjacent tiles merge into one run; a separate tile is its own",
       p.dirty_tiles == 3 && p.rects.size() == 2 && rect_is(p.rects[0], 64, 0, 128, 64) && rect_is(p.rects[1], 1024, 0, 64, 64));

    b = a;
    for (uint32_t x = 0; x < W; x += T) {
        b.at(x, 64)[0] = 1;
        b.at(x, 128)[0] = 1;
    }
    p = plan_upload(a.px.data(), b.px.data(), W, H, B, T, T);
    ok("two full tile rows merge into one full-width rect",
       p.dirty_tiles == 34 && !p.whole && p.rects.size() == 1 && rect_is(p.rects[0], 0, 64, W, 128));
    std::vector<uint8_t> scratch;
    ok("a full-width rect is written straight from the frame",
       pack_rect(b.px.data(), W, B, p.rects[0], &scratch) == b.px.data() + (size_t)64 * W * B && scratch.empty());

    b = a;
    for (uint32_t y = 0; y < 3 * T; y += T) {
        b.at(128, y)[0] = 1;
        b.at(191 + 64, y)[0] = 1;
    }
    b.at(640, 0)[0] = 1;
    b.at(640 + 64, 64)[0] = 1;
    p = plan_upload(a.px.data(), b.px.data(), W, H, B, T, T);
    ok("runs of the same columns in three tile rows merge into one rect",
       p.rects.size() == 3 && rect_is(p.rects[0], 128, 0, 128, 192));
    ok("tiles in different columns of adjacent rows stay apart",
       rect_is(p.rects[1], 640, 0, 64, 64) && rect_is(p.rects[2], 704, 64, 64, 64) && p.bytes == (size_t)8 * 64 * 64 * B);

    /* The whole-frame threshold: 101 of 136 tiles (74%) is a tile plan, 102
     * (75%) the whole frame. Even tile columns first, then odd ones. */
    auto dirty_n = [&](uint32_t n) {
        Frame c = a;
        uint32_t k = 0;
        for (uint32_t pass = 0; pass < 2 && k < n; pass++)
            for (uint32_t ty = 0; ty < 8 && k < n; ty++)
                for (uint32_t tx = pass; tx < 17 && k < n; tx += 2, k++)
                    c.at(tx * T, ty * T)[0] = 1;
        return c;
    };
    Frame c = dirty_n(101);
    p = plan_upload(a.px.data(), c.px.data(), W, H, B, T, T);
    ok("101 of 136 tiles changed: tiles", p.dirty_tiles == 101 && !p.whole && p.rects.size() > 1);
    c = dirty_n(102);
    p = plan_upload(a.px.data(), c.px.data(), W, H, B, T, T);
    ok("102 of 136 tiles changed: the whole frame",
       p.dirty_tiles == 102 && p.whole && p.rects.size() == 1 && rect_is(p.rects[0], 0, 0, W, H) && p.bytes == (size_t)W * H * B);

    p = plan_upload(nullptr, b.px.data(), W, H, B, T, T);
    ok("no previous frame: the whole frame", p.whole && p.rects.size() == 1 && rect_is(p.rects[0], 0, 0, W, H));
    UploadPlanner high(W, H, B, T, T, 255, 0);
    p = high.plan(nullptr, b.px.data(), 0);
    ok("no previous frame, any threshold: the whole frame", p.whole && !high.quiet());

    /* Whole-frame mode: one tile the size of the frame. */
    p = plan_upload(a.px.data(), a.px.data(), W, H, B, W, H);
    ok("whole-frame mode, equal frames: nothing", p.tiles == 1 && p.rects.empty());
    b = a;
    b.at(5, 5)[0] = 2;
    p = plan_upload(a.px.data(), b.px.data(), W, H, B, W, H);
    ok("whole-frame mode, any change: the whole frame", p.whole && rect_is(p.rects[0], 0, 0, W, H));

    /* A width that is not a multiple of the tile: 748 = 11*64 + 44. */
    Frame d(748, 330, 4, 0), e(748, 330, 4, 0);
    e.at(747, 329)[3] = 1;
    p = plan_upload(d.px.data(), e.px.data(), 748, 330, 4, T, T);
    ok("partial last column and row", p.tiles == 12 * 6 && p.rects.size() == 1 && rect_is(p.rects[0], 704, 320, 44, 10));
    Frame got = d;
    apply_plan(p, e, &got);
    ok("the packed partial tile lands where it belongs", got.px == e.px);
}

/* xorshift64: random bytes eight at a time, for whole frames of noise. */
static uint64_t xorshift(uint64_t *s)
{
    *s ^= *s << 13;
    *s ^= *s >> 7;
    *s ^= *s << 17;
    return *s;
}

/* Random edits of random sizes, both formats: the plan written over the
 * previous frame always gives the new frame, and leaves alone every pixel it
 * does not cover. */
static void test_random()
{
    std::srand(12345);
    uint64_t xs = 88172645463325252ull;
    bool all = true;
    for (int iter = 0; iter < 200 && all; iter++) {
        const uint32_t bpp = iter % 3 == 0 ? 1 : iter % 3 == 1 ? 3 : 4;   /* 1: the atlas */
        const uint32_t w = 1088, h = 480;
        Frame prev(w, h, bpp);
        for (size_t k = 0; k < prev.px.size(); k += 8) {
            const uint64_t r = xorshift(&xs);
            std::memcpy(&prev.px[k], &r, std::min<size_t>(8, prev.px.size() - k));
        }
        Frame cur = prev;
        const int edits = std::rand() % 12;
        for (int i = 0; i < edits; i++) {
            const uint32_t x = std::rand() % w, y = std::rand() % h;
            const uint32_t ew = 1 + std::rand() % (iter % 7 == 0 ? w : 90), eh = 1 + std::rand() % (iter % 7 == 0 ? h : 90);
            for (uint32_t yy = y; yy < y + eh && yy < h; yy++)
                for (uint32_t xx = x; xx < x + ew && xx < w; xx++)
                    cur.at(xx, yy)[xorshift(&xs) % bpp] ^= 0x5a;
        }
        UploadPlan p = plan_upload(prev.px.data(), cur.px.data(), w, h, bpp, kTileSize, kTileSize);
        Frame tex = prev;
        apply_plan(p, cur, &tex);
        size_t covered = 0;
        for (const PixelRect &r : p.rects)
            covered += (size_t)r.w * r.h * bpp;
        /* Unless the plan is whole, it writes exactly the tiles that differ:
         * each pixel at most once, and no unchanged tile. */
        size_t changed = 0;
        for (uint32_t ty = 0; ty < h; ty += kTileSize)
            for (uint32_t tx = 0; tx < w; tx += kTileSize) {
                const uint32_t tw = std::min(kTileSize, w - tx), th = std::min(kTileSize, h - ty);
                bool differs = false;
                for (uint32_t y = ty; y < ty + th && !differs; y++)
                    differs = std::memcmp(prev.at(tx, y), cur.at(tx, y), (size_t)tw * bpp) != 0;
                changed += differs ? (size_t)tw * th * bpp : 0;
            }
        std::vector<uint8_t> writes((size_t)w * h, 0);
        for (const PixelRect &r : p.rects)
            for (uint32_t y = r.y; y < r.y + r.h; y++)
                for (uint32_t x = r.x; x < r.x + r.w; x++)
                    writes[(size_t)y * w + x]++;
        const bool once = *std::max_element(writes.begin(), writes.end()) <= 1;
        all = tex.px == cur.px && covered == p.bytes && (edits > 0 || p.rects.empty()) && once &&
              (p.whole || covered == changed);
        if (!all)
            std::printf("     iteration %d (bpp %u, %d edits) differs\n", iter, bpp, edits);
    }
    ok("200 random edits: prev + plan == cur, bytes = covered area, disjoint, only changed tiles", all);
}

static void test_max_abs_diff()
{
    std::srand(777);
    bool all = true;
    std::vector<uint8_t> a(4096), b(4096);
    for (int iter = 0; iter < 2000 && all; iter++) {
        const size_t off = std::rand() % 64, n = std::rand() % 1000;
        for (size_t i = 0; i < n; i++) {
            a[off + i] = (uint8_t)std::rand();
            b[off + i] = iter % 3 ? (uint8_t)(a[off + i] + (std::rand() % 7) - 3) : (uint8_t)std::rand();
        }
        uint8_t want = 0;
        for (size_t i = 0; i < n; i++) {
            const int d = std::abs((int)a[off + i] - (int)b[off + i]);
            want = d > want ? (uint8_t)d : want;
        }
        all = max_abs_diff(a.data() + off, b.data() + off, n) == want &&
              max_abs_diff(b.data() + off, a.data() + off, n) == want;
        if (!all)
            std::printf("     iteration %d (offset %zu, %zu bytes): want %u\n", iter, off, n, want);
    }
    ok("max_abs_diff matches a byte-by-byte reference at any length and alignment", all);
    a.assign(64, 0);
    b.assign(64, 0);
    b[63] = 255;
    ok("max_abs_diff: the full range, in the last byte", max_abs_diff(a.data(), b.data(), 64) == 255);
}

static void test_noise_filter()
{
    const uint32_t W = 1088, H = 480, B = 3, T = kTileSize;
    Frame shown(W, H, B, 100), cur = shown;

    UploadPlanner pl(W, H, B, T, T, 8, 1000);
    cur.at(70, 70)[0] = 108;
    UploadPlan p = pl.plan(shown.px.data(), cur.px.data(), 0);
    ok("a difference of the threshold is quiet: nothing written",
       p.rects.empty() && p.quiet_tiles == 1 && p.dirty_tiles == 0 && pl.quiet() && pl.settle_due_ms() == 1000);
    cur.at(200, 70)[2] = 91;
    p = pl.plan(shown.px.data(), cur.px.data(), 10);
    ok("one past the threshold is written, the quiet tile stays",
       p.rects.size() == 1 && rect_is(p.rects[0], 192, 64, 64, 64) && p.quiet_tiles == 1 && pl.settle_due_ms() == 1000);
    copy_rects(shown.px.data(), cur.px.data(), W, B, p.rects);
    p = pl.plan(shown.px.data(), cur.px.data(), 999);
    ok("the quiet tile is not written before it settles", p.rects.empty() && p.quiet_tiles == 1);
    p = pl.plan(shown.px.data(), cur.px.data(), 1000);
    ok("after settle_ms it is written",
       p.rects.size() == 1 && rect_is(p.rects[0], 64, 64, 64, 64) && p.settled_tiles == 1 && p.dirty_tiles == 1 &&
       p.quiet_tiles == 0 && !pl.quiet() && pl.settle_due_ms() == -1);
    copy_rects(shown.px.data(), cur.px.data(), W, B, p.rects);
    ok("written plans leave the texture equal to the frame", shown.px == cur.px);

    /* A tile that goes back to equal starts its quiet time again. */
    cur.at(5, 5)[1] = 103;
    pl.plan(shown.px.data(), cur.px.data(), 2000);
    cur.at(5, 5)[1] = 100;
    pl.plan(shown.px.data(), cur.px.data(), 2500);
    ok("a tile back to equal is not quiet", !pl.quiet() && pl.settle_due_ms() == -1);
    cur.at(5, 5)[1] = 97;
    pl.plan(shown.px.data(), cur.px.data(), 2600);
    ok("quiet again: settles from the new start", pl.settle_due_ms() == 3600);

    /* Drift: one level a frame is written once it adds up past the
     * threshold, and the texture never strays further. */
    Frame tex(W, H, B, 50), frame = tex;
    UploadPlanner drift(W, H, B, T, T, 8, 0);
    int writes = 0, first = -1;
    uint8_t worst = 0;
    for (int i = 1; i <= 40; i++) {
        frame.at(300, 300)[1] = (uint8_t)(50 + i);
        p = drift.plan(tex.px.data(), frame.px.data(), i * 33);
        if (!p.rects.empty()) {
            writes++;
            if (first < 0)
                first = i;
        }
        copy_rects(tex.px.data(), frame.px.data(), W, B, p.rects);
        const uint8_t e = max_abs_diff(tex.px.data(), frame.px.data(), tex.px.size());
        worst = e > worst ? e : worst;
    }
    ok("drift is written each time it adds up past the threshold", first == 9 && writes == 4);
    ok("drift never leaves the texture more than the threshold off", worst <= 8);
    ok("settle_ms 0: quiet tiles are never due", drift.quiet() && drift.settle_due_ms() == -1);

    /* The whole frame writes the quiet tiles too. */
    UploadPlanner whole(W, H, B, T, T, 8, 1000);
    Frame w0(W, H, B, 0), w1 = w0;
    w1.at(0, 0)[0] = 3;
    whole.plan(w0.px.data(), w1.px.data(), 0);
    for (uint32_t ty = 0; ty < 8; ty++)
        for (uint32_t tx = 0; tx < 17; tx++)
            if (tx || ty)
                w1.at(tx * T + 1, ty * T)[0] = 200;
    p = whole.plan(w0.px.data(), w1.px.data(), 10);
    ok("a whole-frame write leaves nothing quiet", p.whole && p.quiet_tiles == 0 && !whole.quiet() && whole.settle_due_ms() == -1);

    /* The tiles by largest difference. */
    UploadPlanner bins(W, H, B, T, T, 0, 0);
    Frame h0(W, H, B, 128), h1 = h0;
    h1.at(0, 0)[0] = 129;       /* 1 */
    h1.at(64, 0)[0] = 125;      /* 3 */
    h1.at(128, 0)[2] = 132;     /* 4 */
    h1.at(192, 0)[1] = 0;       /* 128 */
    h1.at(256, 0)[1] = 255;     /* 127 */
    p = bins.plan(h0.px.data(), h1.px.data(), 0);
    const uint32_t want[kDeltaBins] = {1, 1, 1, 0, 0, 0, 1, 1};
    ok("differing tiles land in their bins", std::memcmp(p.delta_tiles, want, sizeof want) == 0);
    ok("threshold 0 writes every difference", p.dirty_tiles == 5 && p.quiet_tiles == 0);

    /* Whole-frame mode: the threshold is the frame's largest difference. */
    UploadPlanner one(W, H, B, W, H, 8, 0);
    Frame o0(W, H, B, 10), o1 = o0;
    o1.at(1000, 400)[0] = 18;
    p = one.plan(o0.px.data(), o1.px.data(), 0);
    ok("whole-frame mode: within the threshold, nothing", p.rects.empty() && p.tiles == 1 && p.quiet_tiles == 1);
    o1.at(3, 3)[0] = 1;
    p = one.plan(o0.px.data(), o1.px.data(), 0);
    ok("whole-frame mode: past it, the whole frame", p.whole && rect_is(p.rects[0], 0, 0, W, H));
}

/* Random noise and edits over many frames, the way the producer runs: each
 * plan written over the texture (its rectangles, or the whole frame), and the
 * texture is never more than the threshold off the frame, and equal to it
 * once every quiet tile has settled. */
static void test_random_noise()
{
    std::srand(4242);
    const uint32_t w = 1088, h = 480, bpp = 3, thr = 6;
    const int64_t settle = 500;
    Frame frame(w, h, bpp), tex(w, h, bpp);
    for (uint8_t &v : frame.px)
        v = (uint8_t)std::rand();
    tex = frame;
    UploadPlanner pl(w, h, bpp, kTileSize, kTileSize, thr, settle);
    bool bounded = true, packed = true;
    int64_t now = 0;
    for (int f = 0; f < 120 && bounded; f++, now += 33) {
        const int noisy = std::rand() % 40;
        for (int i = 0; i < noisy; i++) {
            uint8_t *px = frame.at(std::rand() % w, std::rand() % h);
            px[std::rand() % bpp] += (uint8_t)((std::rand() % 5) - 2);
        }
        if (f % 10 == 0) {
            const uint32_t x = std::rand() % (w - 100), y = std::rand() % (h - 100);
            for (uint32_t yy = y; yy < y + 1 + std::rand() % 100; yy++)
                for (uint32_t xx = x; xx < x + 1 + std::rand() % 100; xx++)
                    frame.at(xx, yy)[0] ^= 0x80;
        }
        UploadPlan p = pl.plan(tex.px.data(), frame.px.data(), now);
        Frame via_pack = tex;
        apply_plan(p, frame, &via_pack);
        if (p.whole)
            tex = frame;
        else
            copy_rects(tex.px.data(), frame.px.data(), w, bpp, p.rects);
        packed = packed && via_pack.px == tex.px;
        bounded = max_abs_diff(tex.px.data(), frame.px.data(), tex.px.size()) <= thr;
        if (!bounded)
            std::printf("     frame %d: texture off by more than %u\n", f, thr);
    }
    ok("120 noisy frames: the texture stays within the threshold", bounded);
    ok("copy_rects writes what the packed rectangles write", packed);
    const int64_t due = pl.settle_due_ms();
    ok("quiet tiles are due within settle_ms", pl.quiet() && due > now - 33 - settle && due <= now - 33 + settle);
    UploadPlan p = pl.plan(tex.px.data(), frame.px.data(), now + settle);
    copy_rects(tex.px.data(), frame.px.data(), w, bpp, p.rects);
    ok("once every quiet tile settles the texture equals the frame", tex.px == frame.px && !pl.quiet());
}

/* The buffer's write model on the 1088x720 R8 4:2:0 atlas of a 1088x480
 * map, with the default threshold (8) and 64x64 tiles. A change in one luma area plans
 * partial rectangles whose packed bytes, written as setData writes them,
 * leave the buffer equal to shown_ after copy_rects; a pan plans the whole
 * atlas, 783,360 B. */
static void test_r8_atlas_writes()
{
    const uint32_t w = 1088, h = 720, thr = 8;
    Frame shown(w, h, 1, 100), buffer(w, h, 1, 100), cur(w, h, 1, 100);
    UploadPlanner pl(w, h, 1, kTileSize, kTileSize, thr, 1000);
    for (uint32_t y = 200; y < 300; y++)   /* a 100x100 luma change */
        for (uint32_t x = 500; x < 600; x++)
            *cur.at(x, y) = 180;
    for (uint32_t y = 580; y < 600; y++)   /* and its chroma, in the U half */
        for (uint32_t x = 250; x < 300; x++)
            *cur.at(x, y) = 60;
    const UploadPlan p = pl.plan(shown.px.data(), cur.px.data(), 0);
    size_t area = 0;
    for (const PixelRect &r : p.rects)
        area += (size_t)r.w * r.h;
    ok("a local change plans partial rectangles", !p.rects.empty() && !p.whole);
    ok("their raw bytes are far under the whole atlas", area < (size_t)w * h / 10);
    apply_plan(p, cur, &buffer);
    copy_rects(shown.px.data(), cur.px.data(), w, 1, p.rects);
    ok("setData of the packed rectangles leaves the buffer equal to shown", buffer.px == shown.px);
    ok("and shown equal to the frame", shown.px == cur.px);

    for (uint8_t &v : cur.px)   /* a pan: every tile changes */
        v = (uint8_t)(v + 40);
    const UploadPlan pan = pl.plan(shown.px.data(), cur.px.data(), 33);
    ok("a pan plans the whole atlas, 783,360 raw bytes", pan.whole && pan.rects.size() == 1 && pan.bytes == 783360);
}

static bool same_rects(const UploadPlan &a, const UploadPlan &b)
{
    if (a.rects.size() != b.rects.size())
        return false;
    for (size_t i = 0; i < a.rects.size(); ++i)
        if (!rect_is(a.rects[i], b.rects[i].x, b.rects[i].y, b.rects[i].w, b.rects[i].h))
            return false;
    return true;
}

static void test_compute_budget()
{
    const uint32_t w = 1920, picture_h = 720, h = picture_h * 3 / 2;
    std::vector<uint8_t> base((size_t)w * h, 100), next = base, mask;

    // Mandatory centre detail remains exact, while the strongest peripheral
    // change wins the one remaining slot even when bytes could carry both.
    next[16] += 20;
    next[96] += 30;
    next[960] += 20;
    UploadPlanner compute(w, h, 1, 16, 16, 8, 1000);
    UploadPlan p = compute.plan(base.data(), next.data(), 0, nullptr, nullptr, false,
                                picture_h, 1000000, picture_h, &mask, 0, false, false, true, 2);
    copy_rects(base.data(), next.data(), w, 1, p.rects);
    ok("compute target preserves mandatory detail and ranks optional distortion",
       p.optional_tiles == 2 && p.optional_admitted == 1 && p.dirty_tiles == 2 &&
       base[960] == next[960] && base[96] == next[96] && base[16] != next[16]);

    // With equal distortion, older optional detail is selected first. A new
    // mandatory centre change consumes the target while each candidate is
    // introduced, leaving their different ages observable on the next pass.
    base.assign((size_t)w * h, 100);
    next = base;
    UploadPlanner age(w, h, 1, 16, 16, 8, 1000);
    next[16] += 20;
    next[960] += 20;
    p = age.plan(base.data(), next.data(), 0, nullptr, nullptr, false,
                 picture_h, 1000000, picture_h, &mask, 0, false, false, true, 1);
    copy_rects(base.data(), next.data(), w, 1, p.rects);
    next[96] += 20;
    next[976] += 20;
    p = age.plan(base.data(), next.data(), 50, nullptr, nullptr, false,
                 picture_h, 1000000, picture_h, &mask, 0, false, false, true, 1);
    copy_rects(base.data(), next.data(), w, 1, p.rects);
    p = age.plan(base.data(), next.data(), 100, nullptr, nullptr, false,
                 picture_h, 1000000, picture_h, &mask, 0, false, false, true, 1);
    copy_rects(base.data(), next.data(), w, 1, p.rects);
    ok("compute target ranks older optional detail before a newer peer",
       p.optional_tiles == 2 && p.optional_admitted == 1 &&
       base[16] == next[16] && base[96] != next[96]);
}

/* The serial flag is the renderer's high-contention policy. Dense native
 * frames may bypass policy branches only for tiles that are unconditionally
 * writable. Compare with the ordinary serial scanner across a strong pan and
 * a following frame containing weak side changes, including planner history. */
static void test_dense_serial_policy()
{
    const uint32_t w = 1920, picture_h = 720, h = picture_h * 3 / 2;
    Frame shown(w, h, 1, 96), cur(w, h, 1, 144);
    UploadPlanner regular(w, h, 1, 16, 16, 8, 150, 1);
    UploadPlanner contended(w, h, 1, 16, 16, 8, 150, 1);
    std::vector<uint8_t> regular_blocks, contended_blocks;
    auto plan = [&](UploadPlanner &planner, bool serial, std::vector<uint8_t> *blocks, int64_t now) {
        return planner.plan(shown.px.data(), cur.px.data(), now, nullptr, nullptr, false,
                            picture_h, 160 * 1024, picture_h, blocks, 0, serial);
    };
    auto equal = [](const UploadPlan &a, const UploadPlan &b) {
        return a.whole == b.whole && a.dirty_tiles == b.dirty_tiles &&
               a.quiet_tiles == b.quiet_tiles && a.settled_tiles == b.settled_tiles &&
               a.deferred == b.deferred && a.optional_tiles == b.optional_tiles &&
               a.optional_admitted == b.optional_admitted && a.hidden_tiles == b.hidden_tiles &&
               a.bytes == b.bytes && same_rects(a, b);
    };

    UploadPlan a = plan(regular, false, &regular_blocks, 0);
    UploadPlan b = plan(contended, true, &contended_blocks, 0);
    ok("dense contended policy: every unconditional tile takes the fast path",
       b.fast_policy_tiles == b.tiles && b.dirty_tiles == b.tiles);
    bool exact = equal(a, b) && regular_blocks == contended_blocks &&
                 regular.quiet() == contended.quiet() &&
                 regular.settle_due_ms() == contended.settle_due_ms();

    copy_rects(shown.px.data(), cur.px.data(), w, 1, a.rects);
    cur = shown;
    // Retain a dense majority while making some peripheral tiles moderate.
    // Those tiles still take the complete optional-budget policy.
    for (uint32_t ty = 0; ty < h / 16; ++ty)
        for (uint32_t tx = 0; tx < w / 16; tx++) {
            const uint8_t delta = (tx % 7 == 0 && (tx < 30 || tx >= 90)) ? 12 : 48;
            for (uint32_t y = ty * 16; y < (ty + 1) * 16; ++y)
                std::memset(cur.at(tx * 16, y), uint8_t(144 + delta), 16);
        }
    a = plan(regular, false, &regular_blocks, 33);
    b = plan(contended, true, &contended_blocks, 33);
    exact = exact && equal(a, b) && regular_blocks == contended_blocks &&
            regular.quiet() == contended.quiet() &&
            regular.settle_due_ms() == contended.settle_due_ms() &&
            b.fast_policy_tiles > b.tiles * 3 / 5 && b.fast_policy_tiles < b.tiles;
    ok("dense contended policy: exact plan and history match the full policy", exact);

    copy_rects(shown.px.data(), cur.px.data(), w, 1, a.rects);
    cur = shown;
    for (uint32_t y = 0; y < h; y += 16) {
        cur.px[y*w] ^= 64;
        cur.px[y*w+32] ^= 4;
    }
    a = plan(regular, false, &regular_blocks, 66);
    b = plan(contended, true, &contended_blocks, 66);
    ok("contended exact mask: strong, weak and unchanged tiles preserve bytes and history",
       !regular_blocks.empty() && b.fast_policy_tiles && equal(a, b) &&
       regular_blocks == contended_blocks && regular.quiet() == contended.quiet() &&
       regular.settle_due_ms() == contended.settle_due_ms());
}

static void test_write_rects()
{
    Frame f(1088, 720, 1);
    for (size_t i = 0; i < f.px.size(); i++)
        f.px[i] = (uint8_t)(i * 7);
    const std::vector<PixelRect> rects{{0, 0, 1088, 128}, {64, 128, 128, 64}, {1024, 640, 64, 80}};
    std::vector<uint8_t> scratch;
    std::vector<PixelRect> calls;
    bool all = false, same = true;
    size_t taken = write_rects(f.px.data(), f.w, 1, rects, &scratch,
                               [&](const uint8_t *px, const PixelRect &r) {
                                   calls.push_back(r);
                                   for (uint32_t y = 0; y < r.h; y++)
                                       same = same && std::memcmp(px + (size_t)y * r.w, f.at(r.x, r.y + y), r.w) == 0;
                                   return true;
                               },
                               &all);
    ok("write_rects: every rectangle, in order, its pixels rows packed",
       all && calls.size() == 3 && same && rect_is(calls[2], 1024, 640, 64, 80));
    ok("write_rects: the bytes taken are the rectangles'", taken == 1088 * 128 + 128 * 64 + 64 * 80);

    calls.clear();
    taken = write_rects(f.px.data(), f.w, 1, rects, &scratch,
                        [&](const uint8_t *, const PixelRect &r) {
                            calls.push_back(r);
                            return calls.size() < 2;
                        },
                        &all);
    ok("write_rects: a refusal stops there", !all && calls.size() == 2);
    ok("write_rects: the bytes taken before it are reported", taken == 1088 * 128);
}

/* Persistent compact dictionaries update only selected two-byte IDs and
 * newly appended eight-byte entries. Reconstruct the texture after every
 * plan and check the exact bytes saved by the fine-grained plan. */
static void test_incremental_dictionary()
{
    const unsigned cols = 48, rows = 64, n = cols * rows;
    MapUpload plane(cols * 4, rows * 4);
    MapUpload::Bytes raw(n * 8), gpu(n * 8), mask(n);
    const PixelRect all{0, 0, cols, rows};
    auto put = [&](unsigned i, uint64_t value) { std::memcpy(raw.data() + 8 * i, &value, 8); };
    auto apply = [&](const UploadPlan &p) {
        copy_rects(gpu.data(), plane.pixels(0).data(), plane.width(), plane.bpp(), p.rects);
    };
    auto reconstructs = [&]() {
        const size_t prefix = ((rows + 3) / 4) * cols * 8;
        for (unsigned i = 0; i < n; ++i) {
            const unsigned id = gpu[2 * i] | gpu[2 * i + 1] << 8;
            if (prefix + 8 * id + 8 > gpu.size() ||
                std::memcmp(gpu.data() + prefix + 8 * id, raw.data() + 8 * i, 8))
                return false;
        }
        return true;
    };

    for (unsigned i = 0; i < n; ++i)
        put(i, i % 32);
    auto plan = plane.patch(raw, {all}, 0, true);
    apply(plan);
    bool same = plane.indexed(0) && reconstructs();

    // Three changed prefix pixels in one row. The first two are close
    // enough that four clean bytes cost less than a second write, while the
    // distant third pixel remains separate.
    for (unsigned i : {8u, 9u, 12u, 13u, 80u, 81u}) {
        mask[i] = 1;
        put(i, 17);
    }
    plan = plane.patch(raw, {all}, 0, true, mask.data());
    apply(plan);
    ok("persistent dictionary: dynamic grouping minimizes nearby selector writes",
       same && plan.rects.size() == 2 && plan.bytes == 16 &&
       plan.grouped_writes == 1 && plan.grouped_extra_bytes == 4 && reconstructs());
    std::fill(mask.begin(), mask.end(), 0);

    // Merging the first row horizontally would destroy the cheaper vertical
    // merge at x=24. Compare complete plans and retain the exact one.
    const unsigned prefix_row = cols * 4;
    for (unsigned i : {48u, 49u, 52u, 53u, prefix_row + 48, prefix_row + 49}) {
        mask[i] = 1;
        put(i, 19);
    }
    plan = plane.patch(raw, {all}, 0, true, mask.data());
    apply(plan);
    ok("persistent dictionary: grouping preserves a cheaper vertical merge",
       plan.rects.size() == 2 && plan.bytes == 12 && !plan.grouped_writes &&
       !plan.grouped_extra_bytes && reconstructs());
    std::fill(mask.begin(), mask.end(), 0);

    // Four IDs in two vertically adjacent RGBA pixels change to existing
    // entries. One 1x2 rectangle is eight bytes.
    const unsigned per_prefix_row = cols * 4;
    for (unsigned i : {0u, 1u, per_prefix_row, per_prefix_row + 1}) {
        mask[i] = 1;
        put(i, 17);
    }
    plan = plane.patch(raw, {all}, 0, true, mask.data());
    apply(plan);
    ok("persistent dictionary: existing IDs send only their RGBA prefix pixels",
       same && plan.bytes == 8 && plan.rects.size() == 1 && reconstructs());

    std::fill(mask.begin(), mask.end(), 0);
    // Three changed IDs occupy two prefix pixels and allocate three
    // contiguous dictionary entries: 8 prefix + 24 dictionary bytes.
    for (unsigned i : {2u, 3u, per_prefix_row + 2})
        mask[i] = 1;
    put(2, 1001);
    put(3, 1002);
    put(per_prefix_row + 2, 1003);
    plan = plane.patch(raw, {all}, 0, true, mask.data());
    apply(plan);
    ok("persistent dictionary: new entries send exact prefix and appended bytes",
       plan.bytes == 32 && plan.rects.size() <= 4 && reconstructs());

    const auto repeat = plane.patch(raw, {all}, 0, true, mask.data());
    ok("persistent dictionary: repeated masked values send no bytes", repeat.bytes == 0 && repeat.rects.empty());

    std::fill(mask.begin(), mask.end(), 0);
    for (unsigned y = 0; y < (rows + 3) / 4; ++y)
        for (unsigned x = 1; x < cols; x += 3) {
            const unsigned i = y * cols * 4 + 2 * x;
            mask[i] = 1;
            put(i, (i + 1) % 32);
        }
    plan = plane.patch(raw, {all}, 0, true, mask.data());
    apply(plan);
    ok("persistent dictionary: dense scattered IDs stay bounded and trim the prefix",
       plane.indexed(0) && plan.rects.size() <= 64 && plan.bytes < n * 2 &&
       !plan.grouped_writes && !plan.grouped_extra_bytes && reconstructs());

    std::fill(mask.begin(), mask.end(), 0);
    // Exercise a sparse row that starts the alternative grouped plan followed
    // by a dense row, which deliberately stays on the exact path.
    for (unsigned i : {8u, 9u, 12u, 13u}) {
        mask[i] = 1;
        put(i, 17);
    }
    for (unsigned i = per_prefix_row; i < 2 * per_prefix_row; i += 2) {
        mask[i] = 1;
        put(i, 23 + (i & 2));
    }
    plan = plane.patch(raw, {all}, 0, true, mask.data());
    apply(plan);
    ok("persistent dictionary: sparse grouping followed by a dense exact row reconstructs",
       plane.indexed(0) && plan.rects.size() <= 64 && reconstructs());
}

static void test_parallel_dictionary_lookup()
{
    const unsigned cols = 480, rows = 180, n = cols * rows;
    const PixelRect all{0, 0, cols, rows};
    MapUpload parallel(cols * 4, rows * 4), serial(cols * 4, rows * 4);
    MapUpload::Bytes raw((size_t)n * 8);
    auto put = [&](unsigned i, uint64_t value) { std::memcpy(raw.data() + 8 * i, &value, 8); };
    for (unsigned i = 0; i < n; ++i)
        put(i, i % 128);
    parallel.patch(raw, {all}, 0, true);
    serial.patch(raw, {all}, 0, true);
    // Leave unrelated dirty spans before a masked update.
    parallel.patch(raw, {{0, rows - 1, 1, 1}}, 0, true);

    // More than 4096 selected blocks trains and then takes the parallel
    // lookup path. Runs of sixteen also cover the SIMD shortcut; the rest
    // of the frame stays masked out. Apply the same selectors to the
    // reference in serial-size batches and require identical output after
    // every update.
    constexpr unsigned changed = 6144, batch = 2048;
    std::vector<uint8_t> mask(n);
    bool same = true;
    for (unsigned pass = 0; pass < 6; ++pass) {
        for (unsigned i = 0; i < changed; ++i) {
            mask[i] = 1;
            put(i, (i / 16 + 17 + pass) % 128);
        }
        parallel.patch(raw, {all}, 0, true, mask.data());
        std::fill(mask.begin(), mask.end(), 0);
        for (unsigned first = 0; first < changed; first += batch) {
            std::fill(mask.begin() + first, mask.begin() + first + batch, 1);
            serial.patch(raw, {all}, 0, true, mask.data());
            std::fill(mask.begin() + first, mask.begin() + first + batch, 0);
        }
        same = same && parallel.pixels(0) == serial.pixels(0);
    }
    const auto &stats = parallel.index_stats();
    ok("persistent dictionary: parallel old-ID lookup exactly matches serial batches",
       parallel.indexed(0) && serial.indexed(0) && same);
    ok("persistent dictionary: adaptive lookup reuses one parallel worker and reports savings",
       stats.probes == 6 && stats.parallel >= 2 && stats.parallel < stats.probes &&
       stats.candidates == (uint64_t)changed * stats.probes && stats.hits == stats.candidates &&
       stats.probe_us && stats.decisions == 8 && stats.indexed == stats.decisions &&
       stats.indexed_bytes < stats.direct_bytes);
    for (unsigned i = 0; i < changed; ++i) {
        mask[i] = i % 3 ? 1 : 2;
        put(i, (i * 47) % 256);
    }
    parallel.patch(raw, {all}, 0, true, mask.data(), true);
    serial.patch(raw, {all}, 0, true, mask.data());
    ok("contended dictionary: skip prepass and retain exact IDs on hits and misses",
       stats.probes == 6 && parallel.pixels(0) == serial.pixels(0) && parallel.indexed(0));
}

static void test_single_pass_dictionary_index()
{
    constexpr unsigned cols = 480, rows = 180, n = cols * rows;
    const PixelRect all{0, 0, cols, rows};
    MapUpload batched(1920, 720, false, true, true);
    MapUpload reference(1920, 720, false, true, true);
    MapUpload::Bytes raw(n * 8);
    std::vector<uint8_t> mask(n);
    auto put = [&](unsigned i, uint64_t value) { std::memcpy(raw.data() + 8*i, &value, 8); };
    for (unsigned i = 0; i < n; ++i)
        put(i, i % 128);
    batched.patch(raw, {all}, 0, true, nullptr);
    reference.patch(raw, {all}, 0, true, nullptr);

    // Reorder a compact working set so adjacent entries differ. The
    // contended path resolves it in one pass; the reference uses the old-ID
    // prepass. Both must produce the exact same texture and upload plan.
    for (unsigned i = 0; i < n; ++i) {
        mask[i] = i % 3 != 0;
        if (mask[i])
            put(i, (i * 37) % 64);
    }
    const auto fast = batched.patch(raw, {all}, 0, true, mask.data(), true);
    const auto exact = reference.patch(raw, {all}, 0, true, mask.data(), false);
    bool same_rects = fast.rects.size() == exact.rects.size();
    for (size_t i = 0; same_rects && i < fast.rects.size(); ++i)
        same_rects = std::memcmp(&fast.rects[i], &exact.rects[i], sizeof(PixelRect)) == 0;
    ok("contended dictionary: batched first-slot lookup matches the prepass byte for byte",
       batched.indexed(0) && batched.layout(0) == reference.layout(0) &&
       fast.bytes == exact.bytes && same_rects && batched.pixels(0) == reference.pixels(0));
}

#if CR_MAP_TEMPORAL
static void test_temporal_dictionary()
{
    constexpr unsigned n = 480*180;
    MapUpload plane(1920, 720, false, true, true);
    MapUpload::Bytes raw(n*8), gpu(n*8, 0xa5), mask(n);
    auto put = [&](unsigned i, uint32_t colour, uint32_t pattern) {
        std::memcpy(&raw[i*8], &colour, 4);
        std::memcpy(&raw[i*8+4], &pattern, 4);
    };
    auto stage = [&]() {
        return plane.patch(raw, {{0, 0, 480, 180}}, 0, true, mask.data(), false, false, false, true);
    };
    auto check = [&](const UploadPlan &plan) {
        size_t bytes = 0;
        for (const auto &r : plan.rects) {
            if (!r.w || !r.h || r.x+r.w > 960 || r.y+r.h > 180)
                return false;
            bytes += 4*r.w*r.h;
        }
        copy_rects(gpu.data(), plane.pixels(0).data(), 960, 4, plan.rects);
        plane.commit(0, true);
        if (plane.layout(0) != 4 || plane.paired(0) || bytes != plan.bytes)
            return false;
        uint8_t word[8];
        for (unsigned i = 0; i < n; ++i)
            if (!decode_temporal(gpu, i, word) || std::memcmp(word, &raw[8*i], 8))
                return false;
        return true;
    };
    // A frequent word, new IDs and non-local references in the same group.
    for (unsigned i = 0; i < n; ++i)
        put(i, i%3 ? 0 : i%83, i%3 ? 0 : i%211);
    const auto cold = stage();
    ok("temporal: cold start ignores a sparse mask and reconstructs the whole plane", check(cold));
    const auto previous = gpu;
    const auto idle = stage();
    ok("temporal: a clean mask preserves every ID without uploading a prefix",
       !idle.bytes && idle.rects.empty() && check(idle));
    for (unsigned i : {0u, 31u, 32u, 63u, 64u, n-1}) {
        mask[i] = 255;
        put(i, 1000, 2000+i%2);
    }
    const auto delta = stage();
    size_t appended = 0;
    for (const auto &r : delta.rects)
        if (r.y >= 58)
            appended += r.w*r.h;
    ok("temporal: overlapping halves append two words, one colour and two patterns",
       check(delta) && appended == 5 && delta.bytes < cold.bytes &&
       !std::memcmp(&previous[58*3840], &gpu[58*3840], 4*1000));
    put(31, 1001, 1);
    stage();
    plane.commit(0, false);
    std::fill(gpu.begin(), gpu.end(), 0xcc);
    std::fill(mask.begin(), mask.end(), 0);
    ok("temporal: a refused write invalidates all references", check(stage()));
    plane.reset();
    std::fill(gpu.begin(), gpu.end(), 0xee);
    ok("temporal: reset forces a full dictionary upload", check(stage()));
    const auto direct = plane.patch(raw, {{0, 0, 1, 1}}, 0, false);
    copy_rects(gpu.data(), plane.pixels(0).data(), 960, 4, direct.rects);
    ok("temporal: leaving the layout replaces even unmarked pixels", !plane.indexed(0) && gpu == raw);
    for (unsigned i = 0; i < n; ++i)
        put(i, i, i);
    const auto overflow = stage();
    copy_rects(gpu.data(), plane.pixels(0).data(), 960, 4, overflow.rects);
    ok("temporal: too many unique words fall back to direct pixels", !plane.indexed(0) && gpu == raw);
    std::fill(raw.begin(), raw.end(), 0);
    ok("temporal: a later frame can restart from direct pixels", check(stage()));
    gpu[11520] = gpu[2] = gpu[3] = 255;
    uint8_t word[8];
    ok("temporal: decoder rejects a spill outside the prefix", !decode_temporal(gpu, 0, word));
}
#endif

static void test_paired_dictionary(bool rebuild)
{
    constexpr unsigned cols = 480, rows = 180, n = cols*rows, stride = 8*cols;
    const PixelRect all{0, 0, cols, rows};
    MapUpload plane(1920, 720, false, true, rebuild);
    MapUpload::Bytes raw(n*8), gpu(n*8, 0xa5), mask(n, 1);
    auto put = [&](unsigned i, uint64_t value) { std::memcpy(&raw[i*8], &value, 8); };
    auto apply = [&](int layout, bool masked, bool diagnostics = false) {
        const auto plan = plane.patch(raw, {all}, 0, true, masked ? mask.data() : nullptr, false, diagnostics);
        copy_rects(gpu.data(), plane.pixels(0).data(), plane.width(), plane.bpp(), plan.rects);
        if (plane.layout(0) != layout || plan.rects.size() > 64)
            return false;
        if (!layout)
            return gpu == raw;
        auto read = [&](unsigned pos) { return unsigned(gpu[pos]) + 256*gpu[pos+1]; };
        for (unsigned i = 0; i < n; ++i) {
            unsigned pos = 2*i;
            if (layout == 3) {
                const unsigned x = i%cols, y = i/cols;
                const unsigned square = read((y/2 * (cols/2) + x/2) * 2);
                if (square >= 33*480)
                    return false;
                pos = 12*stride + 8*square + 4*(y%2) + 2*(x%2);
            } else if (layout == 2) {
                const unsigned pair = read(i & ~1u);
                if (pair >= 22*960)
                    return false;
                pos = 23*stride + 4*pair + 2*(i%2);
            }
            const unsigned off = 45*stride + 8*read(pos);
            if (off+8 > gpu.size() || std::memcmp(&raw[8*i], &gpu[off], 8))
                return false;
        }
        return true;
    };
    for (unsigned i = 0; i < n; ++i)
        put(i, i%4096);
    ok("squares: two IDs per texel and all four members of each group", apply(3, false));
    std::fill(mask.begin(), mask.end(), 0);
    for (unsigned i : {0u, 3u, 480u, 483u, 1919u, 1920u, n-1}) {
        put(i, n+i);
        mask[i] = 1;
    }
    ok("squares: sparse changes preserve unmarked members and groups", apply(3, true));
    ok("paired: an unchanged patch sends nothing",
       plane.patch(raw, {all}, 0, true, mask.data()).bytes == 0);
    if (rebuild) {
        // Two different keys with the same folded hash. Both the initial
        // lookup and a mixed mask across vector boundaries must compare
        // the whole key, even when the tag and bucket match.
        constexpr uint64_t collision = 0xf1de83e07a8a74fdull;
        for (unsigned i = 0; i < n; ++i)
            put(i, i & 1 ? collision : 0);
        std::fill(mask.begin(), mask.end(), 1);
        ok("dense squares: equal hashes retain different colours", apply(3, true));
        std::fill(mask.begin(), mask.end(), 0);
        for (unsigned i : {15u, 16u, n-1}) {
            mask[i] = 2;
            put(i, i & 1 ? 0 : collision);
        }
        ok("dense squares: all nonzero mask bytes update across lanes", apply(3, true));
        for (unsigned i = 0; i < n; ++i)
            put(i, i);
        std::fill(mask.begin(), mask.end(), 1);
        ok("dense squares: colour overflow falls back to raw pixels", apply(0, true));
        for (unsigned i = 0; i < n; ++i)
            put(i, i % 128);
        ok("dense squares: recover the indexed bank after overflow", apply(3, false));
    }
    // Make the top pair depend on the column and the bottom pair on
    // the row. Many different squares, but few horizontal pairs.
    auto squares = [&](unsigned count, unsigned offset) {
        for (unsigned i = 0; i < n/4; ++i) {
            const unsigned j = i/240 * 960 + 2*(i%240);
            const unsigned key = i%count + offset;
            put(j, key % 240);
            put(j+1, 241);
            put(j+cols, key / 240);
            put(j+cols+1, 242);
        }
    };
    std::fill(mask.begin(), mask.end(), 1);
    squares(12000, 0);
    ok("squares: first large table fits", apply(3, true));
    if (rebuild) {
        squares(12000, 12000);
        ok("dense squares rebuild without persistent references",
           apply(3, true) && !plane.index_stats().pair_recycled && !plane.index_stats().pair_prepare_calls);
        squares(n/4, 0);
        ok("dense square overflow retains horizontal pairs", apply(2, true));
        for (unsigned i = 0; i < n/2; ++i) {
            put(2*i, i%512);
            put(2*i+1, i/512);
        }
        ok("dense pair overflow retains individual IDs", apply(1, true));
        plane.commit(0, false);
        std::fill(gpu.begin(), gpu.end(), 0xa5);
        std::fill(raw.begin(), raw.end(), 0);
        ok("dense square retry after failed upload rebuilds all selectors", apply(3, true));
        return;
    }
    const auto old = gpu;
    squares(12000, 12000);
    ok("squares: a disjoint scene recycles dead entries without a rebuild",
       apply(3, true) && plane.index_stats().pair_rebuilds == 0 &&
       plane.index_stats().pair_recycled >= 12000 &&
       std::equal(gpu.begin()+12*stride+8*12000, gpu.begin()+45*stride,
                  old.begin()+12*stride+8*12000));
    bool churn = true;
    for (unsigned pass = 0; pass < 10; ++pass) {
        squares(12000, pass % 2 ? 12000 : 0);
        churn = apply(3, true) && churn;
    }
    ok("squares: tombstones support repeated table recycling",
       churn && plane.index_stats().pair_rebuilds == 0 &&
       plane.index_stats().pair_recycled >= 132000);
    squares(n/4, 0);
    ok("squares: overflow retains horizontal pairs", apply(2, true));
    std::fill(mask.begin(), mask.end(), 0);
    put(n-1, 333);
    mask[n-1] = 1;
    ok("paired: sparse patch retains the working pair layout", apply(2, true));
    // More unique pairs than the prefix can hold, but only 512 different
    // blocks. The ordinary dictionary can represent the frame losslessly.
    std::fill(mask.begin(), mask.end(), 1);
    for (unsigned i = 0; i < n/2; ++i) {
        put(2*i, i%512);
        put(2*i+1, i/512);
    }
    ok("paired: overflow switches back to individual IDs", apply(1, true) &&
       plane.index_stats().pair_rebuilds == 2 && plane.index_stats().pair_fallbacks == 1);
    for (unsigned i = 0; i < n; ++i)
        put(i, i%128);
    ok("paired: repeated blocks allow a return to squares", apply(3, true));
    plane.commit(0, false);
    std::fill(gpu.begin(), gpu.end(), 0xa5);
    put(n-1, 999);
    ok("squares: a failed flush invalidates the layout and retries the full texture",
       !plane.paired(0) && plane.layout(0) == 0 && plane.pixels(0).empty() && apply(3, true));
    for (unsigned i = 0; i < n; ++i)
        put(i, i);
    ok("paired: block table overflow falls back to direct", apply(0, true));
    plane.reset();
    std::fill(gpu.begin(), gpu.end(), 0xa5);
    std::fill(raw.begin(), raw.end(), 0);
    ok("paired: a new scene starts with a complete texture", apply(3, false));

    const auto stats_before = plane.index_stats();
    ok("squares: recent-ID cache and diagnostics stay off unless requested",
       !stats_before.pair_cache_hits && !stats_before.pair_cache_calls[0] &&
       !stats_before.pair_cache_calls[1] && !stats_before.pair_prepare_calls);
    bool sampled = true;
    for (unsigned pass = 0; pass < 8; ++pass) {
        for (unsigned i = 0; i < n; ++i)
            put(i, pass & 1 ? 7 : 9);
        sampled = apply(3, true, true) && sampled;
    }
    const auto &sampled_stats = plane.index_stats();
    const uint64_t uncached_calls = sampled_stats.pair_cache_calls[0] - stats_before.pair_cache_calls[0];
    const uint64_t cached_calls = sampled_stats.pair_cache_calls[1] - stats_before.pair_cache_calls[1];
    const uint64_t uncached_groups = sampled_stats.pair_cache_groups[0] - stats_before.pair_cache_groups[0];
    const uint64_t cached_groups = sampled_stats.pair_cache_groups[1] - stats_before.pair_cache_groups[1];
    const uint64_t sampled_hits = sampled_stats.pair_cache_hits - stats_before.pair_cache_hits;
    ok("squares: cache timing alternates equal comparable workloads",
       sampled && uncached_calls == 4 && cached_calls == 4 &&
       uncached_groups == cached_groups && cached_groups == uint64_t(4) * n / 4 &&
       sampled_hits >= cached_groups - 2 * cached_calls &&
       sampled_stats.pair_cache_us[0] > stats_before.pair_cache_us[0] &&
       sampled_stats.pair_cache_us[1] > stats_before.pair_cache_us[1]);
    const uint64_t prepare_serial = sampled_stats.pair_prepare_mode_calls[0] -
                                    stats_before.pair_prepare_mode_calls[0];
    const uint64_t prepare_parallel = sampled_stats.pair_prepare_mode_calls[1] -
                                      stats_before.pair_prepare_mode_calls[1];
    ok("squares: grouped-key adaptation accounts for complete serial and parallel trials",
       sampled_stats.pair_prepare_calls - stats_before.pair_prepare_calls == 8 &&
       prepare_serial + prepare_parallel == 8 &&
       sampled_stats.pair_prepare_parallel - stats_before.pair_prepare_parallel == prepare_parallel &&
       sampled_stats.pair_prepare_groups - stats_before.pair_prepare_groups == uint64_t(8) * n / 4 &&
       sampled_stats.pair_prepare_mode_groups[0] + sampled_stats.pair_prepare_mode_groups[1] -
           stats_before.pair_prepare_mode_groups[0] - stats_before.pair_prepare_mode_groups[1] ==
           uint64_t(8) * n / 4 &&
       sampled_stats.pair_prepare_caller_groups + sampled_stats.pair_prepare_helper_groups -
           stats_before.pair_prepare_caller_groups - stats_before.pair_prepare_helper_groups ==
           uint64_t(8) * n / 4 &&
       // A caller can finish before the worker is scheduled on a busy host.
       (sampled_stats.pair_prepare_helper_groups != stats_before.pair_prepare_helper_groups ||
        sampled_stats.pair_prepare_caller_groups - stats_before.pair_prepare_caller_groups == uint64_t(8)*n/4) &&
       sampled_stats.pair_prepare_us > stats_before.pair_prepare_us);

    const auto probe_before = plane.index_stats();
    for (unsigned pass = 0; pass < 16; ++pass) {
        for (unsigned i = 0; i < n; ++i)
            put(i, pass & 1 ? 11 : 13);
        sampled = apply(3, true, true) && sampled;
    }
    const auto &probe_stats = plane.index_stats();
    ok("squares: steady diagnostics enable the cache once per 16 calls",
       sampled && probe_stats.pair_cache_calls[0] - probe_before.pair_cache_calls[0] == 15 &&
       probe_stats.pair_cache_calls[1] - probe_before.pair_cache_calls[1] == 1 &&
       probe_stats.pair_cache_groups[0] - probe_before.pair_cache_groups[0] == uint64_t(15) * n / 4 &&
       probe_stats.pair_cache_groups[1] - probe_before.pair_cache_groups[1] == n / 4);
}

static void test_pacer()
{
    UploadPacer none;
    bool all = true;
    for (int i = 0; i < 100; i++) {
        all = all && none.ready(i);
        none.spend(10000000);
    }
    ok("pacer: rate 0 never holds a frame back", all);

    UploadPacer p(1000000);
    ok("pacer: the first ready starts with a second's allowance", p.ready(0));
    p.spend(1500000);
    ok("pacer: a frame over the allowance holds the next back", !p.ready(0) && !p.ready(499));
    ok("pacer: until the debt is refilled", !p.ready(500) && p.ready(501));
    ok("pacer: the allowance is what may go now", p.allowance() == 1000);
    p.spend(5000);
    ok("pacer: and negative while in debt", p.allowance() == -4000);
    ok("pacer: unlimited allows anything", none.allowance() == INT64_MAX);

    UploadPacer idle(1000000);
    idle.ready(0);
    bool capped = idle.ready(60000);
    idle.spend(1000000);
    ok("pacer: idle allowance is kept up to one second's worth", capped && !idle.ready(60000));

    UploadPacer slow(100000);
    slow.ready(0);
    slow.spend(1566720);   /* 14.7 s of debt */
    ok("pacer: debt over a second is kept", !slow.ready(10000) && !slow.ready(14600));
    UploadPacer slow2(100000);
    slow2.ready(0);
    slow2.spend(1566720);
    ok("pacer: one long gap repays debt over a second", slow2.ready(60000));

    UploadPacer huge(~uint64_t(0));
    huge.ready(0);
    huge.spend(1000000000);
    ok("pacer: an absurd rate and gap do not overflow", huge.limited() && huge.ready(INT64_MAX / 2) && huge.ready(INT64_MAX - 1));

    /* Frames of 1,566,720 B offered at 30 fps for 20 s against 4000 KB/s,
     * far over the rate: the bytes sent stay within the rate plus the
     * starting second and one frame, and the pacer uses what it is allowed. */
    const uint64_t rate = 4000 * 1024, frame = 1566720;
    UploadPacer v(rate);
    uint64_t sent = 0;
    int frames = 0;
    for (int64_t t = 0; t < 20000; t += 33) {
        if (v.ready(t)) {
            v.spend(frame);
            sent += frame;
            frames++;
        }
    }
    const bool bounded = sent <= rate * 20 + rate + frame && sent >= rate * 19;
    if (!bounded)
        std::printf("     sent %llu B in %d frames over 20 s at %llu B/s\n", (unsigned long long)sent, frames,
                    (unsigned long long)rate);
    ok("pacer: 30 fps of whole frames keeps to the byte rate", bounded);

    /* The default 5500 KB/s against raw writes: a whole 1088x480 atlas is
     * 783,360 B, and a partial write of 320 KB is about what the car's
     * synthetic motion wrote (8.2 MB/s at 26 updates a second). Offered at
     * 30 a second, counted over 20 s after the first 5 (past the starting
     * allowance), whole writes go at 5500 x 1024 / 783360 = 7.2 a second,
     * 320 KB ones at 5500 / 320 = 17.2. */
    const uint64_t def = 5500 * 1024;
    for (uint64_t size : {uint64_t(783360), uint64_t(320 * 1024)}) {
        UploadPacer d(def, 250);
        int offered = 0, gone = 0;
        for (int64_t t = 0; t < 25000; t += 33) {
            const bool counted = t >= 5000;
            offered += counted;
            if (d.ready(t)) {
                d.spend(size);
                gone += counted;
            }
        }
        const double ups = gone / 20.0;
        char name[112];
        std::snprintf(name, sizeof name, "pacer: 5500 KB/s passes %u KB writes at %.1f of %.1f a second",
                      (unsigned)(size / 1024), ups, offered / 20.0);
        ok(name, size == 783360 ? ups >= 6.5 && ups <= 7.8 : ups >= 16.5 && ups <= 18.0);
    }
}

/* The HUD's share: up to half of each refill, the rest back to the source. */
static void test_share_pacer()
{
    const uint64_t rate = 5500 * 1024;
    char name[160];
    /* With the share off, the source's spenders decide exactly as alone,
     * whatever the share pacer spends: a map writing 0.5 to 1.2 MB a frame
     * at 30 fps, some frames unchanged. */
    {
        UploadPacer alone(rate, 250), shared(rate, 250), hud;
        hud.share_of(&shared);
        uint32_t seed = 7;
        int same = 0, ticks = 0;
        for (int64_t t = 0; t < 60000; t += 33) {
            seed = seed * 1664525u + 1013904223u;
            const uint64_t want = (seed >> 28) < 4 ? 0 : 500000 + (seed >> 8) % 700000;
            const bool a = alone.ready(t), b = shared.ready(t);
            same += a == b && alone.allowance() == shared.allowance();
            ticks++;
            if (want && a)
                alone.spend(want);
            if (want && b)
                shared.spend(want);
            if (t % 99 == 0 && hud.ready(t))
                hud.spend(136000);
        }
        std::snprintf(name, sizeof name, "share pacer, off: the source decides as alone (%d of %d ticks)", same, ticks);
        ok(name, same == ticks);
    }
    /* On, both greedy for 60 s: the HUD at most half, the source at least
     * half; together within the rate. */
    {
        UploadPacer map(rate, 250), hud;
        hud.share_of(&map);
        map.set_share(50);
        uint64_t mb = 0, hb = 0;
        for (int64_t t = 0; t < 60000; t += 10) {
            while (map.ready(t) && map.allowance() > 0) {
                map.spend(783360);
                mb += 783360;
            }
            while (hud.ready(t) && hud.allowance() > 0) {
                hud.spend(136000);
                hb += 136000;
            }
        }
        std::snprintf(name, sizeof name, "share pacer, both greedy: map %llu KB, HUD %llu KB in 60 s", (unsigned long long)(mb / 1024),
                      (unsigned long long)(hb / 1024));
        ok(name, hb <= rate * 30 + rate / 8 + 136000 && mb >= rate * 30 - 783360 && mb + hb <= rate * 60 + rate / 2 + 783360 + 136000);
    }
    /* On, a HUD that writes a 136 KB frame ten times a second (1.3 MB/s):
     * the rest of its half flows back, the map gets the remainder. */
    {
        UploadPacer map(rate, 250), hud;
        hud.share_of(&map);
        map.set_share(50);
        uint64_t mb = 0, hb = 0;
        for (int64_t t = 0; t < 60000; t += 10) {
            while (map.ready(t) && map.allowance() > 0) {
                map.spend(783360);
                mb += 783360;
            }
            if (t % 100 == 0 && hud.ready(t)) {
                hud.spend(136000);
                hb += 136000;
            }
        }
        std::snprintf(name, sizeof name, "share pacer, a HUD at 10 a second: it gets %llu KB, the map the rest, %llu KB",
                      (unsigned long long)(hb / 1024), (unsigned long long)(mb / 1024));
        ok(name, hb >= 590 * 136000 && mb + hb >= rate * 60 - 783360 && mb >= rate * 60 - hb - 783360);
    }
    /* On, a HUD that writes nothing: after its half burst fills, the map has
     * the whole rate. */
    {
        UploadPacer alone(rate, 250), map(rate, 250), hud;
        hud.share_of(&map);
        map.set_share(50);
        uint64_t ab = 0, mb = 0;
        for (int64_t t = 0; t < 60000; t += 10) {
            while (alone.ready(t) && alone.allowance() > 0) {
                alone.spend(783360);
                ab += 783360;
            }
            while (map.ready(t) && map.allowance() > 0) {
                map.spend(783360);
                mb += 783360;
            }
        }
        std::snprintf(name, sizeof name, "share pacer, an idle HUD: the map loses at most the HUD's half burst (%llu of %llu KB)",
                      (unsigned long long)(mb / 1024), (unsigned long long)(ab / 1024));
        ok(name, mb + rate / 8 + 783360 >= ab && hud.ready(60000) && hud.allowance() <= (int64_t)(rate / 8));
    }
    /* On, both still for 10 s, then both greedy for 10 s: the two together
     * never hold more than one burst, so in any window t they send at most
     * the burst and t of the rate, plus the frame each that goes into debt. */
    {
        const int64_t cap = rate / 4;
        UploadPacer map(rate, 250), hud;
        hud.share_of(&map);
        map.set_share(50);
        bool held = true;
        std::vector<uint64_t> sent;   /* per 10 ms tick, once moving */
        for (int64_t t = 0; t < 20000; t += 10) {
            map.ready(t);
            hud.ready(t);
            held = held && std::max<int64_t>(map.allowance(), 0) + std::max<int64_t>(hud.allowance(), 0) <= cap;
            if (t < 10000)
                continue;
            uint64_t b = 0;
            for (; map.ready(t); b += 783360)
                map.spend(783360);
            for (; hud.ready(t); b += 136000)
                hud.spend(136000);
            sent.push_back(b);
        }
        bool within = true;
        for (size_t i = 0; i < sent.size(); i++) {
            uint64_t sum = 0;
            for (size_t j = i; j < sent.size(); j++) {
                sum += sent[j];
                within = within && sum <= cap + rate * (j - i + 1) / 100 + 783360 + 136000;
            }
        }
        uint64_t first = 0;
        for (size_t i = 0; i < 100; i++)
            first += sent[i];
        std::snprintf(name, sizeof name,
                      "share pacer, both still then both greedy: at most one burst held, %llu KB in the first second "
                      "(burst and rate %llu KB)",
                      (unsigned long long)(first / 1024), (unsigned long long)((cap + rate) / 1024));
        ok(name, held && within);
    }

    /* A source writing at its rate, the share off, leaves its share pacer
     * nothing; an idle source, the share on, gives it the whole rate, up to
     * a burst. */
    UploadPacer busy(rate, 250), starved;
    starved.share_of(&busy);
    int share_writes = 0;
    for (int64_t t = 0; t < 20000; t += 33) {
        if (busy.ready(t))
            busy.spend(783360);
        share_writes += starved.ready(t);
    }
    ok("share pacer, off: a source writing at its rate leaves it nothing", share_writes == 0);
    UploadPacer quiet(rate, 250), fed;
    fed.share_of(&quiet);
    quiet.set_share(50);
    quiet.ready(0);
    ok("share pacer: nothing at first, the source holds its starting burst", !fed.ready(0));
    ok("share pacer: a full source's refill, up to a burst", fed.ready(10000) && fed.allowance() == (int64_t)(rate / 4));
    uint64_t got = 0;
    for (int64_t t = 10000; t < 30000; t += 100)
        while (fed.ready(t)) {
            fed.spend(136000);
            got += 136000;
        }
    ok("share pacer: an idle source's rate goes to it", got >= rate * 19 && got <= rate * 20 + rate / 4 + 136000);
    fed.ready(30000);
    ok("share pacer: an idle source, not contended (nor is a source)", !fed.contended() && !quiet.contended());
    quiet.spend((uint64_t)std::max<int64_t>(quiet.allowance(), 0) + 261120);   /* past what it holds */
    fed.ready(30000);
    ok("share pacer: a source in debt, contended", fed.contended());
    fed.ready(31000);
    ok("share pacer: the debt repaid, not contended", !fed.contended());
    UploadPacer unlimited, free_share;
    free_share.share_of(&unlimited);
    ok("share pacer: an unlimited source's is unlimited", free_share.ready(0) && free_share.allowance() == INT64_MAX);
    UploadPacer lowered(rate, 250), clipped;
    clipped.share_of(&lowered);
    lowered.set_share(50);
    lowered.ready(0);
    clipped.ready(5000);
    lowered.set_rate(2000 * 1024);
    ok("share pacer: a lower rate clips it to its burst too", clipped.allowance() == (int64_t)(2000 * 1024 / 4));
}

static void test_rate_distortion()
{
    using crs::MapRD;
    crs::RateDistortion cost;
    ok("RD starts without pressure", !cost.tight());
    cost.rate = 72;
    const auto moving = MapRD::policy(cost);
    ok("balanced step survives where a same-range outlier can flatten",
       !MapRD::flatten(100, 106, 112, moving) && MapRD::flatten(100, 101, 112, moving));
    cost.balance = 1;
    ok("positive byte debt increases the price of detail",
       MapRD::flatten(100, 106, 112, MapRD::policy(cost)));
    cost.balance = 0;
    ok("busy maps protect lower-contrast detail", MapRD::policy(cost).span < MapRD::policy({}).span);
    cost = {};
    for (int k = 0; k < 32; ++k)
        cost.observe(320000, 1000, 24, 5500*1024);
    ok("excess bytes raise price and debt is bounded", cost.tight() && cost.balance == 300);
    for (int k = 0; k < 32; ++k)
        cost.observe(20000, 1000, 24, 5500*1024);
    ok("spare capacity restores detail", !cost.tight() && cost.balance == -300);
    for (int k = 0; k < 16; ++k)
        cost.observe(20000, 70000, 24, 5500*1024);
    ok("late work independently raises the price", cost.tight() && cost.time > 105);
    const auto prior = cost.tight();
    cost.observe(0, 0, 0, 0);
    ok("missing cadence does not train the model", cost.tight() == prior);

    const unsigned n = MapRD::width * 4;
    std::vector<uint8_t> src(n), old(n), fast(n), ref(n);
    for (unsigned y = 0; y < 4; ++y)
        for (unsigned x = 0; x < 16; ++x)
            src[y*MapRD::width+x] = 100 + (x % 4 < 2 ? 0 : 12);
    const auto changed = MapRD::group(src.data(), old.data(), fast.data(), moving);
    ok("all four balanced low-contrast edges survive the SIMD planner",
       changed == 15 && fast == src);
    unsigned seed = 1234;
    bool exact = true;
    for (unsigned trial = 0; trial < 1000; ++trial) {
        for (unsigned y = 0; y < 4; ++y)
            for (unsigned x = 0; x < 16; ++x) {
                unsigned at = y*MapRD::width+x;
                seed = seed*1664525u + 1013904223u;
                src[at] = x < 4 ? 255-(seed%12) : (seed>>24);
                // Force complete on-grid groups, including flat highlights.
                if (trial % 3 == 0)
                    src[at] &= 252;
                old[at] = x < 8 && trial % 2 ? src[at] : seed >> 13;
            }
        auto p = trial%3 ? MapRD::policy(trial%2 ? cost : crs::RateDistortion{}) : moving;
        unsigned a = MapRD::scalar(src.data(), old.data(), ref.data(), p);
        unsigned b = MapRD::group(src.data(), old.data(), fast.data(), p);
        exact &= a == b && fast == ref;
    }
    ok("RD four-lane filter, rounding and temporal decisions match scalar", exact);
    ok("late work increases temporal allowance", MapRD::policy(cost).hold > MapRD::policy({}).hold);
    for (unsigned trial = 0; trial < 256; ++trial) {
        uint8_t a[16] = {1}, b[16] = {1};
        for (unsigned y = 0; y < 2; ++y)
            for (unsigned x = 0; x < 32; ++x) {
                const unsigned at = y*MapRD::width+x;
                seed = seed*1664525u + 1013904223u;
                src[at] = seed>>24;
                old[at] = x < 8 ? src[at] : seed >> 12;
            }
        MapRD::chroma(src.data(), old.data(), fast.data(), a, true);
        MapRD::chroma(src.data(), old.data(), ref.data(), b, false);
        exact &= fast == ref && !std::memcmp(a,b,16);
    }
    ok("RD chroma decisions and combined mask match scalar", exact);
}

static void test_map_schedule()
{
    crs::MapSchedule scan, fit;
    scan.observe(3000, 0, 0, 180);
    ok("late wake without waiting keeps the next job eligible", scan.share());
    scan.observe(6000, 2200, 40, 180);
    ok("one moderate wait does not disable sharing", scan.share());
    bool bounded = true;
    for (unsigned n : {2u, 4u, 8u, 8u}) {
        scan.observe(11000, 9000, 6, 180);
        for (unsigned i = 0; i < n; ++i)
            bounded &= !scan.share() && fit.share();
        bounded &= scan.share();
    }
    ok("expensive joins space probes independently and cap at eight", bounded);
    for (unsigned i = 1; i <= 112; ++i)
        fit.observe(3000, i, 90, 180);
    ok("join percentiles use the most recent hundred jobs", fit.p95 == 107 && fit.p99 == 111);
    for (int i = 0; i < 4; ++i)
        scan.observe(4000, 100, 90, 180);
    scan.observe(6000, 2200, 40, 180);
    ok("useful work recovers from backoff", scan.share());
}

int main()
{
    test_map_schedule();
    test_rate_distortion();
    test_geometry();
    test_plan();
    test_random();
    test_max_abs_diff();
    test_noise_filter();
    test_random_noise();
    test_r8_atlas_writes();
    test_compute_budget();
    test_dense_serial_policy();
    test_write_rects();
    test_incremental_dictionary();
    test_parallel_dictionary_lookup();
    test_single_pass_dictionary_index();
    test_paired_dictionary(false);
    test_paired_dictionary(true);
#if CR_MAP_TEMPORAL
    test_temporal_dictionary();
#endif
    test_pacer();
    test_share_pacer();
    if (failures) {
        std::printf("%d FAILED\n", failures);
        return 1;
    }
    std::printf("all ok\n");
    return 0;
}
