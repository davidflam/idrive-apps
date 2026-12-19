/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Robert Nisipeanu */
#include "dirty_tiles.h"
#include "helper_timing.h"
#include "thread_name.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <cstdlib>
#include <mutex>
#include <thread>

#if defined(__SSE4_1__)
#include <smmintrin.h>
#elif defined(__SSE2__)
#include <emmintrin.h>
#endif

namespace crk {

namespace {

// One bit per changed byte, held only until the planner admits the tile.
// This avoids revisiting the same Y and chroma bytes for each 4x4 block.
template<class Row, unsigned Height>
struct TileChanges {
    Row bits[Height];

    uint8_t scan(const uint8_t *a, const uint8_t *b, uint32_t stride, PixelRect r,
                 unsigned luma_height, bool classify)
    {
#if defined(__SSE2__)
        if (r.w == 16 && r.h == 16 && r.y + 16 <= luma_height) {
            // Each 32-bit lane represents the four columns of one block.
            // Reduce four rows vertically, then pack all sixteen block flags
            // directly into the scratch space used for per-byte UV changes.
            const __m128i zero = _mm_setzero_si128();
            __m128i top = zero, equal[4];
            for (unsigned by = 0; by < 4; ++by) {
                __m128i group = zero;
                for (unsigned iy = 0; iy < 4; ++iy) {
                    const size_t at = size_t(r.y + 4*by + iy)*stride + r.x;
                    const auto u = _mm_loadu_si128(reinterpret_cast<const __m128i *>(a + at));
                    const auto v = _mm_loadu_si128(reinterpret_cast<const __m128i *>(b + at));
                    const auto d = _mm_or_si128(_mm_subs_epu8(u, v), _mm_subs_epu8(v, u));
                    group = _mm_max_epu8(group, d);
                }
                equal[by] = _mm_cmpeq_epi32(group, zero);
                top = _mm_max_epu8(top, group);
            }
            const auto unchanged = _mm_packs_epi16(_mm_packs_epi32(equal[0], equal[1]),
                                                    _mm_packs_epi32(equal[2], equal[3]));
            if (_mm_movemask_epi8(unchanged) == 0xffff)
                return 0;
            _mm_storeu_si128(reinterpret_cast<__m128i *>(bits),
                             _mm_andnot_si128(unchanged, _mm_set1_epi8(1)));
            // Under the bounded policy every delta above 32 is mandatory.
            // Keep exact peaks for weak changes and for histogram requests.
            if (classify && _mm_movemask_epi8(_mm_cmpeq_epi8(
                    _mm_subs_epu8(top, _mm_set1_epi8(32)), zero)) != 0xffff)
                return 33;
            top = _mm_max_epu8(top, _mm_srli_si128(top, 8));
            top = _mm_max_epu8(top, _mm_srli_si128(top, 4));
            top = _mm_max_epu8(top, _mm_srli_si128(top, 2));
            top = _mm_max_epu8(top, _mm_srli_si128(top, 1));
            return uint8_t(_mm_cvtsi128_si32(top));
        }
#else
        (void)luma_height;
        (void)classify;
#endif
        // A constant width lets the compiler drop both inner loops on native tiles.
        if (r.w == 16)
            return scan_rows(a, b, stride, r, 16);
        return scan_rows(a, b, stride, r, r.w);
    }

    uint8_t scan_rows(const uint8_t *a, const uint8_t *b, uint32_t stride, PixelRect r, unsigned width)
    {
        unsigned peak = 0;
#if defined(__SSE2__)
        __m128i top = _mm_setzero_si128();
#endif
        for (unsigned y = 0; y < r.h; ++y) {
            const size_t at = (size_t)(r.y + y) * stride + r.x;
            uint64_t row = 0;
            unsigned x = 0;
#if defined(__SSE2__)
            for (; x + 16 <= width; x += 16) {
                const auto u = _mm_loadu_si128(reinterpret_cast<const __m128i *>(a + at + x));
                const auto v = _mm_loadu_si128(reinterpret_cast<const __m128i *>(b + at + x));
                const auto d = _mm_or_si128(_mm_subs_epu8(u, v), _mm_subs_epu8(v, u));
                top = _mm_max_epu8(top, d);
                row |= uint64_t(65535 ^ _mm_movemask_epi8(_mm_cmpeq_epi8(u, v))) << x;
            }
#endif
            for (; x < width; ++x) {
                const unsigned u = a[at+x], v = b[at+x];
                peak = std::max(peak, u > v ? u-v : v-u);
                row |= uint64_t(u != v) << x;
            }
            bits[y] = row;
        }
#if defined(__SSE2__)
        top = _mm_max_epu8(top, _mm_srli_si128(top, 8));
        top = _mm_max_epu8(top, _mm_srli_si128(top, 4));
        top = _mm_max_epu8(top, _mm_srli_si128(top, 2));
        top = _mm_max_epu8(top, _mm_srli_si128(top, 1));
        peak = std::max(peak, unsigned(_mm_cvtsi128_si32(top) & 255));
#endif
        return (uint8_t)peak;
    }

    void mark(uint8_t *mask, unsigned w, unsigned h, PixelRect r) const
    {
        const unsigned bw = w / 4;
#if defined(__SSE2__)
        if (r.w == 16 && r.h == 16 && r.y + 16 <= h) {
            // An optional luma tile can be admitted after its chroma.
            // Union the flags with any chroma marks already present.
            for (unsigned by = 0; by < 4; ++by) {
                uint32_t prior, flags;
                auto *out = mask + (r.y/4 + by)*bw + r.x/4;
                std::memcpy(&prior, out, 4);
                std::memcpy(&flags, reinterpret_cast<const uint8_t *>(bits) + 4*by, 4);
                prior |= flags;
                std::memcpy(out, &prior, 4);
            }
            return;
        }
#endif
        unsigned y = 0;
        for (; y < r.h && r.y + y < h; y += 4) {
            uint64_t row = bits[y] | bits[y+1] | bits[y+2] | bits[y+3];
            auto *out = mask + (r.y+y)/4 * bw + r.x/4;
            // One nibble per block. Extract the low bit of each nonzero nibble.
            row |= row >> 1;
            row |= row >> 2;
            row &= 0x1111111111111111ULL;
            while (row) {
                out[__builtin_ctzll(row) / 4] = 1;
                row &= row - 1;
            }
        }
        if (y == r.h)
            return;
        // Output row b reads chroma rows 2b-1 through 2b+2.
        // Intersect that footprint with this tile, then fold U and V
        // independently. No neighbouring sample crosses the plane seam.
        const unsigned first = r.y + y - h, end = r.y + r.h - h;
        const unsigned last = std::min(h/4, end/2 + 1);
        for (unsigned by = first ? first/2-1 : 0; by < last; ++by) {
            uint64_t row = 0;
            for (unsigned v = std::max(first, by ? 2*by-1 : 0); v < std::min(end, 2*by+3); ++v)
                row |= bits[h+v-r.y];
            for (unsigned i = 0; row && i < r.w;) {
                const unsigned u = (r.x+i) % (w/2), n = std::min(w/2-u, r.w-i);
                const uint64_t plane = n == 64 ? row : row & ((uint64_t(1) << n)-1);
                auto *out = mask + by*bw + u/2;
                if (u && (plane & 1))
                    out[-1] = 1;
                // Block b uses columns 2b, 2b+1 and 2b+2.
                uint64_t marks = (plane | (plane >> 1) | (plane >> 2)) & 0x5555555555555555ULL;
                if (marks == (0x5555555555555555ULL >> (64-n)))
                    std::memset(out, 1, n/2);
                else
                    while (marks) {
                        out[__builtin_ctzll(marks)/2] = 1;
                        marks &= marks-1;
                    }
                i += n;
                if (i == r.w)
                    break;
                row >>= n;
            }
        }
    }
};

// A hint can race a queued frame or an uncover. Never trust geometry
// alone: skip thresholding and marking only on exact equality.
bool same_tile(const uint8_t *a, const uint8_t *b, unsigned stride, PixelRect r)
{
#if defined(__SSE2__)
    if (!(r.w % 16)) {
        auto diff = _mm_setzero_si128();
        for (unsigned y = r.y; y < r.y+r.h; ++y)
            for (unsigned x = 0; x < r.w; x += 16) {
                const size_t at = (size_t)y*stride + r.x + x;
                const auto u = _mm_loadu_si128(reinterpret_cast<const __m128i *>(a+at));
                const auto v = _mm_loadu_si128(reinterpret_cast<const __m128i *>(b+at));
                diff = _mm_or_si128(diff, _mm_xor_si128(u, v));
            }
        return _mm_movemask_epi8(_mm_cmpeq_epi8(diff, _mm_setzero_si128())) == 65535;
    }
#endif
    for (unsigned y = r.y; y < r.y+r.h; ++y) {
        const size_t at = (size_t)y*stride + r.x;
        if (std::memcmp(a+at, b+at, r.w))
            return false;
    }
    return true;
}

/* The tile's largest channel difference, stopping early once any byte exceeds
 * limit (when limit < 255, returns limit + 1 on early exit). */
uint8_t tile_delta(const uint8_t *a, const uint8_t *b, size_t stride, size_t x_bytes, uint32_t y0,
                   size_t w_bytes, uint32_t rows, uint32_t limit)
{
    uint8_t m = 0;
#if defined(__SSE2__)
    __m128i vm = _mm_setzero_si128();
    const __m128i vlimit = _mm_set1_epi8((char)limit);
#if !defined(__SSE4_1__)
    const __m128i zero = _mm_setzero_si128();
#endif
    for (uint32_t y = y0; y < y0 + rows; y++) {
        const size_t off = (size_t)y * stride + x_bytes;
        const uint8_t *ra = a + off, *rb = b + off;
        size_t i = 0;
        for (; i + 16 <= w_bytes; i += 16) {
            const __m128i x = _mm_loadu_si128(reinterpret_cast<const __m128i *>(ra + i));
            const __m128i z = _mm_loadu_si128(reinterpret_cast<const __m128i *>(rb + i));
            vm = _mm_max_epu8(vm, _mm_or_si128(_mm_subs_epu8(x, z), _mm_subs_epu8(z, x)));
        }
        for (; i < w_bytes; i++) {
            const uint8_t d = ra[i] > rb[i] ? (uint8_t)(ra[i] - rb[i]) : (uint8_t)(rb[i] - ra[i]);
            if (d > m)
                m = d;
        }
        if (limit < 255) {
            const __m128i over = _mm_subs_epu8(vm, vlimit);
#if defined(__SSE4_1__)
            if (!_mm_testz_si128(over, over) || m > limit)
                return (uint8_t)(limit + 1);
#else
            if (_mm_movemask_epi8(_mm_cmpeq_epi8(over, zero)) != 0xffff || m > limit)
                return (uint8_t)(limit + 1);
#endif
        }
    }
    vm = _mm_max_epu8(vm, _mm_srli_si128(vm, 8));
    vm = _mm_max_epu8(vm, _mm_srli_si128(vm, 4));
    vm = _mm_max_epu8(vm, _mm_srli_si128(vm, 2));
    vm = _mm_max_epu8(vm, _mm_srli_si128(vm, 1));
    const uint8_t sm = (uint8_t)_mm_cvtsi128_si32(vm);
    return sm > m ? sm : m;
#else
    for (uint32_t y = y0; y < y0 + rows && m <= limit && m < 255; y++) {
        const size_t off = (size_t)y * stride + x_bytes;
        const uint8_t *ra = a + off, *rb = b + off;
        for (size_t i = 0; i < w_bytes; i++) {
            const uint8_t d = ra[i] > rb[i] ? (uint8_t)(ra[i] - rb[i]) : (uint8_t)(rb[i] - ra[i]);
            if (d > m) {
                m = d;
                if (m > limit)
                    return (uint8_t)(limit + 1);
            }
        }
    }
    return m;
#endif
}

// A compact map can expose a dark road after the dashboard disappears.
// Only revisit weak changes eligible for deferral. A black source block
// is a reason to send earlier, never permission to discard a change.
bool leaves_black(const uint8_t *shown, const uint8_t *cur, uint32_t w, uint32_t h,
                  uint32_t x0, uint32_t y0, uint32_t tw, uint32_t th)
{
#if defined(__SSE2__)
    // Reject a complete native tile if every touched 4x4 luma block
    // starts with a nonzero pixel. U and V each cover twice the width.
    const bool chroma = y0 >= h;
    if (tw == 16 && !(x0 % 4) && !(y0 % 4) && !(w % 32) && (chroma || y0 + th <= h) &&
        (!chroma || x0 % (w / 2) + tw <= w / 2)) {
        const unsigned x = chroma ? 2 * (x0 % (w / 2)) : x0;
        const unsigned y = chroma ? 2 * (y0 - h) : y0;
        const unsigned rows = chroma ? 2 * th : th;
        __m128i mn = _mm_set1_epi8(-1);
        for (unsigned j = 0; j < rows; j += 4) {
            const auto *p = shown + size_t(y + j) * w + x;
            mn = _mm_min_epu8(mn, _mm_loadu_si128(reinterpret_cast<const __m128i *>(p)));
            if (chroma)
                mn = _mm_min_epu8(mn, _mm_loadu_si128(reinterpret_cast<const __m128i *>(p + 16)));
        }
        if (!(_mm_movemask_epi8(_mm_cmpeq_epi8(mn, _mm_setzero_si128())) & 0x1111))
            return false;
    }
#endif
    for (uint32_t y = y0; y < y0 + th; ++y) {
        const bool uv = y >= h;
        const uint32_t top = (uv ? 2 * (y - h) : y) & ~3u;
        const uint32_t step = uv ? 2 : 4;
        for (uint32_t x = x0; x < x0 + tw; x += step) {
            const size_t p = (size_t)top * w + ((uv ? 2 * (x % (w / 2)) : x) & ~3u);
            if (shown[p])
                continue;
            const size_t off = (size_t)y * w + x;
            if (!std::memcmp(shown + off, cur + off, std::min(step, x0 + tw - x)))
                continue;
            uint32_t bits = 0;
            for (unsigned i = 0; i < 4; ++i) {
                uint32_t row;
                std::memcpy(&row, shown + p + (size_t)i * w, 4);
                bits |= row;
            }
            if (!bits)
                return true;
        }
    }
    return false;
}

int delta_bin(uint8_t d)
{
    return 31 - __builtin_clz((unsigned)d);
}

void add_run(UploadPlan *p, const PixelRect &r, const std::vector<size_t> &open, std::vector<size_t> *next)
{
    for (size_t idx : open) {
        PixelRect &q = p->rects[idx];
        if (q.x == r.x && q.w == r.w) {
            q.h += r.h;
            next->push_back(idx);
            return;
        }
    }
    next->push_back(p->rects.size());
    p->rects.push_back(r);
}

}  // namespace

class ParallelTileScan {
public:
    ParallelTileScan() : worker_([this] { run(); }) {}

    ~ParallelTileScan()
    {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            stop_ = true;
        }
        work_.notify_one();
        worker_.join();
    }

    struct Timing {
        uint32_t caller_rows = 0, helper_rows = 0;
        uint64_t join_us = 0, helper_cpu_us = 0, helper_wait_us = 0;
    };

    Timing scan(const uint8_t *a, const uint8_t *b, uint32_t width,
              uint32_t height, uint32_t cols,
              uint32_t rows, const std::vector<uint8_t> *covered,
              const std::vector<uint8_t> *limits, bool keep_changes, bool classify, bool diagnostics)
    {
        const size_t total = (size_t)cols * rows;
        scans_.resize(total);
        {
            std::lock_guard<std::mutex> lock(mutex_);
            a_ = a;
            b_ = b;
            width_ = width;
            height_ = height;
            cols_ = cols;
            covered_ = covered;
            limits_ = limits;
            keep_changes_ = keep_changes;
            classify_ = classify;
            rows_ = rows;
            next_row_.store(0, std::memory_order_relaxed);
            diagnostics_ = diagnostics;
            timing_ = {};
            state_ = State::Offered;
        }
        work_.notify_one();
        Timing result;
        result.caller_rows = drain();
        const auto join = std::chrono::steady_clock::now();
        std::unique_lock<std::mutex> lock(mutex_);
        if (state_ == State::Offered)
            state_ = State::Idle;
        else if (state_ == State::Running)
            done_.wait(lock, [this] { return state_ == State::Idle; });
        result.join_us = elapsed(join);
        result.helper_rows = timing_.helper_rows;
        result.helper_cpu_us = timing_.helper_cpu_us;
        result.helper_wait_us = timing_.helper_wait_us;
        return result;
    }

    void mark(size_t i, uint8_t *mask, unsigned w, unsigned h, PixelRect r) const
    {
        scans_[i].changes.mark(mask, w, h, r);
    }
    uint8_t delta(size_t i) const { return scans_[i].delta; }

private:
    enum class State { Idle, Offered, Running };

    struct Scan {
        TileChanges<uint16_t, 16> changes;
        uint8_t delta = 0;
    };

    static uint32_t elapsed(std::chrono::steady_clock::time_point start)
    {
        return (uint32_t)std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - start).count();
    }

    uint32_t drain()
    {
        const uint8_t *cover = covered_->empty() ? nullptr : covered_->data();
        uint32_t claimed = 0;
        for (;;) {
            const uint32_t row = next_row_.fetch_add(1, std::memory_order_relaxed);
            if (row >= rows_)
                return claimed;
            ++claimed;
            size_t i = (size_t)row * cols_;
            const size_t last = i + cols_;
            const uint32_t y = row * 16;
            const uint32_t th = std::min(16u, height_ - y);
            for (uint32_t x = 0; x < width_ && i < last; x += 16, ++i) {
                const PixelRect tile{x, y, std::min(16u, width_ - x), th};
                auto &result = scans_[i];
                if (cover && cover[i] && same_tile(a_, b_, width_, tile))
                    result.delta = 0;
                else if (keep_changes_)
                    result.delta = result.changes.scan(a_, b_, width_, tile, height_ / 3 * 2, classify_);
                else
                    result.delta = tile_delta(a_, b_, width_, x, y, tile.w, th, (*limits_)[i]);
            }
        }
    }

    void run()
    {
        name_thread("map-scan");
        std::unique_lock<std::mutex> lock(mutex_);
        for (;;) {
            work_.wait(lock, [this] { return state_ == State::Offered || stop_; });
            if (stop_)
                return;
            state_ = State::Running;
            lock.unlock();
            HelperTiming measured;
            if (diagnostics_)
                measured.sample();
            const uint32_t rows = drain();
            Timing timing;
            timing.helper_rows = rows;
            if (diagnostics_)
                measured.elapsed(timing.helper_cpu_us, timing.helper_wait_us);
            lock.lock();
            timing_ = timing;
            state_ = State::Idle;
            done_.notify_one();
        }
    }

    std::vector<Scan> scans_;
    const uint8_t *a_ = nullptr, *b_ = nullptr;
    const std::vector<uint8_t> *covered_ = nullptr, *limits_ = nullptr;
    uint32_t width_ = 0, height_ = 0, cols_ = 0;
    uint32_t rows_ = 0;
    std::atomic<uint32_t> next_row_{0};
    Timing timing_;
    State state_ = State::Idle;
    bool stop_ = false, keep_changes_ = false, classify_ = false, diagnostics_ = false;
    std::mutex mutex_;
    std::condition_variable work_, done_;
    std::thread worker_;
};

static uint32_t elapsed_us(std::chrono::steady_clock::time_point start)
{
    return (uint32_t)std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now() - start).count();
}

uint8_t max_abs_diff(const uint8_t *a, const uint8_t *b, size_t n)
{
    size_t i = 0;
    uint8_t m = 0;
#if defined(__SSE2__)
    __m128i vm = _mm_setzero_si128();
    for (; i + 16 <= n; i += 16) {
        const __m128i x = _mm_loadu_si128(reinterpret_cast<const __m128i *>(a + i));
        const __m128i y = _mm_loadu_si128(reinterpret_cast<const __m128i *>(b + i));
        vm = _mm_max_epu8(vm, _mm_or_si128(_mm_subs_epu8(x, y), _mm_subs_epu8(y, x)));
    }
    vm = _mm_max_epu8(vm, _mm_srli_si128(vm, 8));
    vm = _mm_max_epu8(vm, _mm_srli_si128(vm, 4));
    vm = _mm_max_epu8(vm, _mm_srli_si128(vm, 2));
    vm = _mm_max_epu8(vm, _mm_srli_si128(vm, 1));
    m = (uint8_t)_mm_cvtsi128_si32(vm);
#endif
    for (; i < n; i++) {
        const uint8_t d = a[i] > b[i] ? a[i] - b[i] : b[i] - a[i];
        m = d > m ? d : m;
    }
    return m;
}

UploadPlanner::UploadPlanner(uint32_t w, uint32_t h, uint32_t bpp, uint32_t tile_w, uint32_t tile_h,
                             uint32_t threshold, int64_t settle_ms, unsigned scan_threads)
    : w_(w), h_(h), bpp_(bpp), tile_w_(tile_w), tile_h_(tile_h), cols_((w + tile_w - 1) / tile_w),
      rows_((h + tile_h - 1) / tile_h), threshold_(threshold), settle_ms_(settle_ms),
      quiet_since_((size_t)cols_ * rows_, -1), scan_threads_(scan_threads)
{
}

UploadPlanner::~UploadPlanner() = default;

void UploadPlanner::set_cover(const std::vector<PixelRect> &rects, uint32_t h)
{
    covered_.clear();
    if (rects.empty() || bpp_ != 1 || h + h/2 != h_)
        return;
    covered_.assign(tiles(), 0);
    auto add = [&](PixelRect r) {
        for (unsigned y = (r.y + tile_h_-1)/tile_h_; y < rows_ && std::min((y+1)*tile_h_, h_) <= r.y+r.h; ++y)
            for (unsigned x = (r.x + tile_w_-1)/tile_w_; x < cols_ && std::min((x+1)*tile_w_, w_) <= r.x+r.w; ++x)
                covered_[y*cols_+x] = 1;
    };
    for (auto r : rects) {
        add(r);
        add({r.x/2, h+r.y/2, r.w/2, r.h/2});
        add({w_/2+r.x/2, h+r.y/2, r.w/2, r.h/2});
    }
}

void UploadPlanner::reset()
{
    std::fill(quiet_since_.begin(), quiet_since_.end(), -1);
    quiet_ = 0;
    settle_due_ms_ = -1;
}

UploadPlan UploadPlanner::plan(const uint8_t *shown, const uint8_t *cur, int64_t now_ms, const uint8_t *hidden,
                               uint8_t *held, bool want_delta, uint32_t side_height, size_t soft_bytes, uint32_t packed_height,
                               std::vector<uint8_t> *blocks, size_t tile_bytes_q8, bool contention, bool diagnostics,
                               bool allow_parallel, unsigned compute_tiles)
{
    using Clock = std::chrono::steady_clock;
    UploadPlan p;
    const auto sample_start = Clock::now();
    if (!shown)
        hidden = nullptr;
    if (bpp_ != 1 || w_ % 4 || packed_height % 4 || (uint64_t)packed_height * 3 != (uint64_t)h_ * 2)
        packed_height = 0;
    bool fused = blocks && packed_height && shown && !hidden && tile_w_ <= 64 && tile_h_ <= 64 &&
                       !(tile_w_ % 4 || tile_h_ % 4);
    // A dense pan typically exceeds the threshold in the first row.
    // Sample only to choose between two exact algorithms. The old early
    // exit wins when building the complete per-byte mask would be waste.
    if (fused) {
        unsigned strong = 0, total = 0;
        for (unsigned y = 0; y < packed_height; y += 37)
            for (unsigned x = 0; x < w_; x += 71) {
                const size_t at = (size_t)y*w_ + x;
                strong += unsigned(std::abs(int(shown[at]) - int(cur[at]))) > threshold_;
                ++total;
            }
        if (strong * 5 > total * 3)
            fused = false;
    }
    p.sample_us = elapsed_us(sample_start);
    if (blocks)
        blocks->assign(fused ? (size_t)w_*packed_height/16 : 0, 0);
    TileChanges<uint64_t, 64> changes;
    p.tiles = cols_ * rows_;
    const size_t stride = (size_t)w_ * bpp_;
    const uint32_t hidden_limit = std::min<uint32_t>(threshold_, 255);
    int64_t revisit = -1;
    const bool pressure = w_ >= 2 && side_height && threshold_ && threshold_ < 16 && settle_ms_ > 0;
    const bool budget = pressure && soft_bytes && shown && bpp_ == 1;
    const int64_t delay = std::min<int64_t>(150, settle_ms_);
    const auto tile_limit = [&](uint32_t x0, uint32_t y, uint32_t tw, uint32_t th) {
        uint32_t limit = threshold_;
        if (pressure) {
            const uint32_t plane = y >= side_height ? w_ / 2 : w_;
            // The atlas has one full-width luma plane followed by two
            // half-width chroma planes. x0 is always below w_, so folding
            // the second chroma plane needs one subtract rather than a
            // division in every tile-policy decision.
            const uint32_t x = x0 < plane ? x0 : (x0 - plane == plane ? 0 : x0 - plane);
            if (!(y < side_height && y + th > side_height) && x + tw <= plane &&
                (x + tw <= plane / 4 || x >= plane - plane / 4))
                limit = std::min(16u, threshold_ * 2);
        }
        return limit;
    };
    const bool lazy_limit = contention && fused && !want_delta && threshold_ <= 32;
    auto &cost = scan_cost_[2 * unsigned(contention) + unsigned(fused)];
    // Forced serial scans must not bias adaptive timings on recovery.
    const bool eligible = allow_parallel && shown && !hidden && !want_delta && packed_height &&
                         tile_w_ == 16 && tile_h_ == 16 && bpp_ == 1 && p.tiles >= 256;
    bool parallel_scan = eligible && (scan_threads_ == 2 || (!scan_threads_ && cost.parallel()));
    if (parallel_scan) {
        const auto scan_start = Clock::now();
        if (!fused) {
            priority_.assign(p.tiles, (uint8_t)std::min(255u, threshold_));
            if (pressure) {
                for (uint32_t ty = 0; ty < rows_; ++ty)
                    for (uint32_t tx = 0; tx < cols_; ++tx) {
                        const uint32_t y = ty * tile_h_, x = tx * tile_w_;
                        const auto limit = tile_limit(x, y, std::min(tile_w_, w_-x), std::min(tile_h_, h_-y));
                        if (limit > threshold_)
                            priority_[(size_t)ty * cols_ + tx] = budget ? 32 : limit;
                    }
            }
        }
        if (!parallel_)
            try {
                parallel_.reset(new ParallelTileScan);
            } catch (...) {
                parallel_scan = false;
                scan_threads_ = 1;
            }
        if (parallel_scan) {
            const ParallelTileScan::Timing timing = parallel_->scan(
                shown, cur, w_, h_, cols_, rows_, &covered_, &priority_, fused, lazy_limit, diagnostics);
            p.scan_us = elapsed_us(scan_start);
            p.parallel_scan = true;
            p.scan_caller_rows = timing.caller_rows;
            p.scan_helper_rows = timing.helper_rows;
            p.scan_join_us = timing.join_us;
            p.scan_helper_cpu_us = timing.helper_cpu_us;
            p.scan_helper_wait_us = timing.helper_wait_us;
        }
    }
    priority_.assign(p.tiles, 0);
    // Under pressure only weak changes need the side and budget policy.
    const auto policy_start = Clock::now();
    for (uint32_t ty = 0; ty < rows_; ty++) {
        const uint32_t y0 = ty * tile_h_, th = std::min(tile_h_, h_ - y0);
        for (uint32_t tx = 0; tx < cols_; tx++) {
            const size_t i = (size_t)ty * cols_ + tx;
            const uint32_t x0 = tx * tile_w_;
            bool write = false;
            if (hidden && hidden[i]) {
                /* Not seen: kept as the buffer holds it. A difference within
                 * the threshold leaves it quiet, but not settling. */
                const uint32_t tw = std::min(tile_w_, w_ - x0);
                const uint8_t d = tile_delta(shown, cur, stride, (size_t)x0 * bpp_, y0, (size_t)tw * bpp_, th,
                                             hidden_limit);
                if (held)
                    held[i] = d > threshold_;
                if (d > 0 && d <= threshold_)
                    p.quiet_tiles++;
                quiet_since_[i] = -1;
                p.hidden_tiles++;
            } else {
                int64_t &since = quiet_since_[i];
                const uint32_t tw = std::min(tile_w_, w_ - x0);
                uint32_t limit = lazy_limit ? 32 : tile_limit(x0, y0, tw, th);
                bool side = budget && limit > threshold_;
                const uint32_t visible_limit = want_delta ? 255u : side ? 32u : std::min(255u, limit);
                const PixelRect tile{x0, y0, tw, th};
                const bool covered = !parallel_scan && packed_height && shown && !covered_.empty() && covered_[i] &&
                                     same_tile(shown, cur, w_, tile);
                const uint8_t d = !shown || covered ? 0 : parallel_scan ? parallel_->delta(i) :
                    fused ? changes.scan(shown, cur, w_, tile, packed_height, lazy_limit) :
                    tile_delta(shown, cur, stride, (size_t)x0 * bpp_, y0, (size_t)tw * bpp_, th, visible_limit);
                if (want_delta && d > 0)
                    p.delta_tiles[delta_bin(d)]++;
                if (lazy_limit && !d) {
                    since = -1;
                    continue;
                }
                if (lazy_limit && d <= 32) {
                    limit = tile_limit(x0, y0, tw, th);
                    side = budget && limit > threshold_;
                }
                // Strong changes are mandatory, even in the periphery.
                if (contention && packed_height && !want_delta && d > limit && (!side || d > 32)) {
                    write = true;
                    ++p.fast_policy_tiles;
                } else if (packed_height && d && d <= (side ? 32 : limit) &&
                    leaves_black(shown, cur, w_, packed_height, x0, y0, tw, th)) {
                    write = true;
                } else if (side && d > limit && d <= 32 && (since < 0 || now_ms - since < delay)) {
                    // Decide after counting the centre, strong changes and
                    // deadlines in all three planes, independent of row order.
                    if (!compute_tiles) {
                        priority_[i] = d >= 25 ? 2 : 3;
                    } else {
                        // Rank optional work by visible value. Stronger error
                        // wins, followed by detail that has waited for half
                        // its deadline and by the inner half of a peripheral
                        // band. The four small buckets avoid sorting thousands
                        // of tiles on a frame that is already CPU constrained.
                        const uint32_t plane = y0 >= side_height ? w_ / 2 : w_;
                        const uint32_t x = x0 < plane ? x0 : x0 - plane;
                        const bool outer = x < plane / 8 || x + tw > plane - plane / 8;
                        const bool young = since < 0 || now_ms - since < delay / 2;
                        priority_[i] = uint8_t(2 + unsigned(d < 25) + unsigned(young) + unsigned(outer));
                    }
                    ++p.optional_tiles;
                } else if (!shown || d > limit) {
                    write = true;
                } else if (d > 0) {
                    if (since < 0)
                        since = now_ms;
                    const bool extra = d > threshold_;
                    if (settle_ms_ > 0 && now_ms - since >= (extra ? delay : settle_ms_)) {
                        write = true;
                        p.settled_tiles++;
                    } else {
                        p.quiet_tiles++;
                        if (extra) {
                            ++p.deferred;
                            if (revisit < 0 || since + delay < revisit)
                                revisit = since + delay;
                        }
                    }
                } else {
                    since = -1;
                }
                if (write) {
                    if (fused) {
                        if (parallel_scan)
                            parallel_->mark(i, blocks->data(), w_, packed_height, tile);
                        else
                            changes.mark(blocks->data(), w_, packed_height, tile);
                    }
                    since = -1;
                    p.dirty_tiles++;
                }
            }
            if (write)
                priority_[i] = 1;
        }
    }
    p.policy_us = elapsed_us(policy_start);
    const auto merge_start = Clock::now();
    open_runs_.clear();
    if (budget && p.optional_tiles) {
        // Convert the target final bytes into tiles using recent encoded
        // output. Before feedback exists, retain the conservative 24:8
        // geometric estimate used by earlier releases.
        const size_t q8 = tile_bytes_q8 ? tile_bytes_q8 : (size_t)tile_w_ * tile_h_ * 256 / 3;
        const size_t capacity = q8 ? soft_bytes * 256 / q8 : 0;
        size_t spare = capacity > p.dirty_tiles ? capacity - p.dirty_tiles : 0;
        if (compute_tiles) {
            const size_t compute_spare = compute_tiles > p.dirty_tiles ? compute_tiles - p.dirty_tiles : 0;
            spare = std::min(spare, compute_spare);
        }
        const size_t begin = p.tiles ? side_cursor_ % p.tiles : 0;
        // Once mandatory tiles fill the budget, one linear pass is
        // sufficient to defer both priority classes, with no modulo.
        const uint8_t last_level = compute_tiles ? 5 : 3;
        for (uint8_t level = 2; level <= last_level; ++level) {
            const bool defer_all = !spare && level == 2;
            size_t i = defer_all ? 0 : begin;
            for (size_t n = 0; n < p.tiles; ++n, ++i) {
                if (i == p.tiles)
                    i = 0;
                if (defer_all ? priority_[i] < 2 : priority_[i] != level)
                    continue;
                int64_t &since = quiet_since_[i];
                if (spare) {
                    const uint32_t ty = (uint32_t)(i / cols_), tx = (uint32_t)(i % cols_);
                    const uint32_t y = ty * tile_h_, x = tx * tile_w_;
                    if (fused) {
                        const PixelRect tile{x, y, std::min(tile_w_, w_-x), std::min(tile_h_, h_-y)};
                        if (parallel_scan)
                            parallel_->mark(i, blocks->data(), w_, packed_height, tile);
                        else {
                            changes.scan(shown, cur, w_, tile, packed_height, lazy_limit);
                            changes.mark(blocks->data(), w_, packed_height, tile);
                        }
                    }
                    priority_[i] = 1;
                    ++p.dirty_tiles;
                    ++p.optional_admitted;
                    --spare;
                    since = -1;
                } else {
                    priority_[i] = 0;
                    ++p.quiet_tiles;
                    ++p.deferred;
                    if (since < 0)
                        since = now_ms;
                    if (revisit < 0 || since + delay < revisit)
                        revisit = since + delay;
                }
            }
            if (defer_all)
                break;
        }
    }
    // Keep the rotation phase even on frames without optional candidates.
    if (budget && p.tiles)
        side_cursor_ = (side_cursor_ + std::max<size_t>(1, p.optional_admitted) * 97) % p.tiles;
    for (uint32_t ty = 0; ty < rows_; ++ty) {
        next_runs_.clear();
        const uint32_t y = ty * tile_h_;
        uint32_t start = w_;
        for (uint32_t tx = 0; tx <= cols_; ++tx) {
            const bool write = tx < cols_ && priority_[(size_t)ty * cols_ + tx];
            const uint32_t x = std::min(w_, tx * tile_w_);
            if (write && start == w_)
                start = x;
            if (!write && start != w_) {
                add_run(&p, PixelRect{start, y, x - start, std::min(tile_h_, h_ - y)},
                        open_runs_, &next_runs_);
                start = w_;
            }
        }
        open_runs_.swap(next_runs_);
    }
    // Preserve clean regions on a busy packed map. Expanding to the
    // whole atlas would compare every covered block a second time.
    if ((!packed_height || p.dirty_tiles == p.tiles) && p.dirty_tiles > 0 && !p.deferred && !p.hidden_tiles && (uint64_t)p.dirty_tiles * 100 >= (uint64_t)p.tiles * kWholePercent) {
        p.rects.assign(1, PixelRect{0, 0, w_, h_});
        p.whole = true;
        p.quiet_tiles = 0;
        reset();
    }
    for (const PixelRect &r : p.rects)
        p.bytes += (size_t)r.w * r.h * bpp_;
    quiet_ = p.quiet_tiles;
    settle_due_ms_ = revisit;
    if (settle_ms_ > 0)
        for (int64_t since : quiet_since_)
            if (since >= 0 && (settle_due_ms_ < 0 || since + settle_ms_ < settle_due_ms_))
                settle_due_ms_ = since + settle_ms_;
    p.merge_us = elapsed_us(merge_start);
    p.total_us = elapsed_us(sample_start);
    if (eligible && !scan_threads_)
        cost.record(parallel_scan, p.total_us);
    return p;
}

UploadPlan plan_upload(const uint8_t *prev, const uint8_t *cur, uint32_t w, uint32_t h, uint32_t bpp,
                       uint32_t tile_w, uint32_t tile_h)
{
    return UploadPlanner(w, h, bpp, tile_w, tile_h).plan(prev, cur, 0);
}

const uint8_t *pack_rect(const uint8_t *frame, uint32_t w, uint32_t bpp, const PixelRect &r,
                         std::vector<uint8_t> *scratch)
{
    const size_t stride = (size_t)w * bpp;
    if (r.x == 0 && r.w == w)
        return frame + (size_t)r.y * stride;
    const size_t row = (size_t)r.w * bpp;
    scratch->resize(row * r.h);
    for (uint32_t y = 0; y < r.h; y++)
        std::memcpy(scratch->data() + (size_t)y * row, frame + (size_t)(r.y + y) * stride + (size_t)r.x * bpp, row);
    return scratch->data();
}

void copy_rects(uint8_t *dst, const uint8_t *src, uint32_t w, uint32_t bpp, const std::vector<PixelRect> &rects)
{
    const size_t stride = (size_t)w * bpp;
    for (const PixelRect &r : rects) {
        const size_t off = (size_t)r.y * stride + (size_t)r.x * bpp, row = (size_t)r.w * bpp;
        if (r.x == 0 && r.w == w) {
            std::memcpy(dst + off, src + off, row * r.h);
            continue;
        }
        for (uint32_t y = 0; y < r.h; y++)
            std::memcpy(dst + off + (size_t)y * stride, src + off + (size_t)y * stride, row);
    }
}

}  // namespace crk
