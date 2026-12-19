// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef CRS_MAP_DENOISE_H
#define CRS_MAP_DENOISE_H

#include <algorithm>
#include <cstdint>
#include <cstring>
#include "yuv_atlas.h"
#if defined(__SSE2__)
#include <emmintrin.h>
#if defined(__SSSE3__)
#include <tmmintrin.h>
#endif
#endif

namespace crs {
namespace map_denoise {

// Smooth decoder residuals only within a narrow band of each extreme.
// A level can move by at most four. Higher contrast boundaries are kept.
inline void scalar(const uint8_t *in, uint8_t *out, unsigned w, unsigned h, unsigned stride = 0)
{
    if (!stride) stride = w;
    for (unsigned y = 0; y < h; y += 4)
        for (unsigned x = 0; x < w; x += 4) {
            const unsigned at = y*stride+x;
            int lo = 255, hi = 0;
            for (unsigned j = 0; j < 4; ++j)
                for (unsigned i = 0; i < 4; ++i) {
                    int a = in[at+j*stride+i];
                    lo = std::min(lo, a);
                    hi = std::max(hi, a);
                }
            int low = lo, high = hi;
            if (hi-lo > 16) {
                for (unsigned j = 0; j < 4; ++j)
                    for (unsigned i = 0; i < 4; ++i) {
                        const int a = in[at+j*stride+i];
                        if (a-lo <= 8) low = std::max(low, a);
                        if (hi-a <= 8) high = std::min(high, a);
                    }
            }
            for (unsigned j = 0; j < 4; ++j)
                for (unsigned i = 0; i < 4; ++i) {
                    const int a = in[at+j*stride+i];
                    out[at+j*stride+i] = hi-lo <= 8 ? (lo+hi+1)/2 :
                                    a <= low ? (lo+low+1)/2 : a >= high ? (hi+high+1)/2 : a;
                }
        }
}

#if defined(__SSE2__)
// Four independent groups of four lanes. Each result is broadcast across
// its own group. No sample crosses a 4x4 boundary or the U/V seam.
template<bool maximum>
inline __m128i reduce(__m128i a, __m128i b, __m128i c, __m128i d)
{
    auto op = [](__m128i x, __m128i y) {
        return maximum ? _mm_max_epu8(x, y) : _mm_min_epu8(x, y);
    };
    auto v = op(op(a, b), op(c, d));
#if defined(__SSSE3__)
    v = op(v, _mm_shuffle_epi8(v, _mm_setr_epi8(2,3,0,1, 6,7,4,5, 10,11,8,9, 14,15,12,13)));
    return op(v, _mm_shuffle_epi8(v, _mm_setr_epi8(1,0,3,2, 5,4,7,6, 9,8,11,10, 13,12,15,14)));
#else
    v = op(v, _mm_or_si128(_mm_srli_epi32(v, 16), _mm_slli_epi32(v, 16)));
    return op(v, _mm_or_si128(_mm_srli_epi16(v, 8), _mm_slli_epi16(v, 8)));
#endif
}
#endif

// The native 1920x1080 atlas consists of three 4-aligned planes.
inline void filter(const uint8_t *in, uint8_t *out, unsigned w, unsigned h, unsigned stride = 0)
{
    if (!stride) stride = w;
#if defined(__SSE2__)
    const auto zero = _mm_setzero_si128();
    const auto eight = _mm_set1_epi8(8);
    for (unsigned y = 0; y < h; y += 4)
        for (unsigned x = 0; x < w; x += 16) {
            const unsigned at = y*stride+x;
            __m128i a[4], low[4], high[4];
            for (unsigned j = 0; j < 4; ++j)
                a[j] = _mm_loadu_si128(reinterpret_cast<const __m128i *>(in+at+j*stride));
            const auto lo = reduce<false>(a[0], a[1], a[2], a[3]);
            const auto hi = reduce<true>(a[0], a[1], a[2], a[3]);
            const auto span = _mm_sub_epi8(hi, lo);
            const auto flat = _mm_cmpeq_epi8(_mm_subs_epu8(span, eight), zero);
            const auto mid = _mm_avg_epu8(lo, hi);
            if (_mm_movemask_epi8(flat) == 65535) {
                for (unsigned j = 0; j < 4; ++j)
                    _mm_storeu_si128(reinterpret_cast<__m128i *>(out+at+j*stride), mid);
                continue;
            }
            // For two well-separated bands, find each band's inner edge.
            const auto close = _mm_cmpeq_epi8(_mm_subs_epu8(span, _mm_set1_epi8(16)), zero);
            for (unsigned j = 0; j < 4; ++j) {
                const auto bottom = _mm_cmpeq_epi8(_mm_subs_epu8(_mm_sub_epi8(a[j], lo), eight), zero);
                const auto top = _mm_cmpeq_epi8(_mm_subs_epu8(_mm_sub_epi8(hi, a[j]), eight), zero);
                low[j] = _mm_and_si128(bottom, a[j]);
                high[j] = _mm_or_si128(_mm_andnot_si128(top, _mm_set1_epi8(-1)), a[j]);
            }
            const auto l = reduce<true>(low[0], low[1], low[2], low[3]);
            const auto r = reduce<false>(high[0], high[1], high[2], high[3]);
            auto select = [](__m128i mask, __m128i yes, __m128i no) {
                return _mm_or_si128(_mm_and_si128(mask, yes), _mm_andnot_si128(mask, no));
            };
            for (unsigned j = 0; j < 4; ++j) {
                const auto bottom = _mm_cmpeq_epi8(_mm_subs_epu8(a[j], l), zero);
                const auto top = _mm_cmpeq_epi8(_mm_subs_epu8(r, a[j]), zero);
                auto b = select(bottom, _mm_avg_epu8(lo, l), a[j]);
                b = select(top, _mm_avg_epu8(r, hi), b);
                b = select(flat, mid, select(close, a[j], b));
                _mm_storeu_si128(reinterpret_cast<__m128i *>(out+at+j*stride), b);
            }
        }
#else
    scalar(in, out, w, h, stride);
#endif
}

// In a fast grouped map, a low-contrast 4x4 patch uses one mean value.
// Round the remaining levels except for already constant patches.
inline void average_scalar(const uint8_t *in, uint8_t *out, unsigned w, unsigned h, int limit, int step, unsigned stride = 0)
{
    if (!stride) stride = w;
    for (unsigned y = 0; y < h; y += 4)
        for (unsigned x = 0; x < w; x += 4) {
            const unsigned at = y*stride+x;
            int lo = 255, hi = 0, sum = 0;
            for (unsigned j = 0; j < 4; ++j)
                for (unsigned i = 0; i < 4; ++i) {
                    const int a = in[at+j*stride+i];
                    lo = std::min(lo, a);
                    hi = std::max(hi, a);
                    sum += a;
                }
            for (unsigned j = 0; j < 4; ++j)
                for (unsigned i = 0; i < 4; ++i) {
                    const int v = hi-lo <= limit ? (sum+8)/16 : in[at+j*stride+i];
                    out[at+j*stride+i] = hi == lo ? lo : std::min(255, (v+step/2) & -step);
                }
        }
}

inline void average(const uint8_t *in, uint8_t *out, unsigned w, unsigned h, int limit, int step, unsigned stride = 0)
{
    if (!stride) stride = w;
#if defined(__SSE2__)
    const auto zero = _mm_setzero_si128();
    const auto low = _mm_set1_epi16(255);
    for (unsigned y = 0; y < h; y += 4)
        for (unsigned x = 0; x < w; x += 16) {
            const unsigned at = y*stride+x;
            __m128i a[4], pairs = zero;
            for (unsigned j = 0; j < 4; ++j) {
                a[j] = _mm_loadu_si128(reinterpret_cast<const __m128i *>(in+at+j*stride));
                pairs = _mm_add_epi16(pairs, _mm_add_epi16(_mm_and_si128(a[j], low), _mm_srli_epi16(a[j], 8)));
            }
            const auto lo = reduce<false>(a[0], a[1], a[2], a[3]);
            const auto hi = reduce<true>(a[0], a[1], a[2], a[3]);
            const auto span = _mm_sub_epi8(hi, lo);
            const auto use = _mm_cmpeq_epi8(_mm_subs_epu8(span, _mm_set1_epi8(limit)), zero);
            // Four independent sums of sixteen bytes. Broadcast each rounded
            // mean within its own 32-bit lane, including at the U/V seam.
            const auto sum = _mm_madd_epi16(pairs, _mm_set1_epi16(1));
            auto mean = _mm_srli_epi32(_mm_add_epi32(sum, _mm_set1_epi32(8)), 4);
            mean = _mm_or_si128(mean, _mm_slli_epi32(mean, 8));
            mean = _mm_or_si128(mean, _mm_slli_epi32(mean, 16));
            const auto flat = _mm_cmpeq_epi8(span, zero);
            const auto top = _mm_set1_epi8(char(256-step/2));
            for (unsigned j = 0; j < 4; ++j) {
                const auto v = _mm_or_si128(_mm_and_si128(use, mean), _mm_andnot_si128(use, a[j]));
                const auto over = _mm_cmpeq_epi8(_mm_max_epu8(v, top), v);
                const auto rounded = _mm_or_si128(over, _mm_and_si128(_mm_add_epi8(v, _mm_set1_epi8(step/2)),
                                                                      _mm_set1_epi8(-step)));
                const auto result = _mm_or_si128(_mm_and_si128(flat, lo), _mm_andnot_si128(flat, rounded));
                _mm_storeu_si128(reinterpret_cast<__m128i *>(out+at+j*stride), result);
            }
        }
#else
    average_scalar(in, out, w, h, limit, step, stride);
#endif
}

// For the fixed panel only. Compare the incoming rounded atlas with the
// previous original before replacing it. Each bit covers 64 x 4 samples,
// aligned with the filter kernels and the U/V seam. No extra frame copy.
class Changes {
    static constexpr unsigned width = 1920, rows = 1080, cols = width/64;
    uint32_t masks_[rows/4];
    bool reference_ = false, compared_ = false, compact_ = false;

public:
    static constexpr unsigned strips = cols * (rows/4);
    void reset() { reference_ = compared_ = false; }

    // A second offer before apply() no longer has a matching reference.
    // A prefetched atlas is already rounded and will be swapped by its owner.
    void replace(uint8_t *front, const uint8_t *src, unsigned bits, bool swap)
    {
        compared_ = reference_;
        reference_ = false;
        if (!compared_) {
            if (!swap)
                crk::round_levels(front, src, width*rows, bits);
            return;
        }
        alignas(16) uint8_t rounded[4*width];
        for (unsigned y = 0; y < rows; y += 4, src += 4*width, front += 4*width) {
            const auto *next = src;
            if (bits) {
                crk::round_levels(rounded, src, 4*width, bits);
                next = rounded;
            }
            uint32_t mask = 0;
            if (std::memcmp(front, next, 4*width)) {
                for (unsigned x = 0; x < width; x += 64)
                    for (unsigned j = 0; j < 4; ++j)
                        if (std::memcmp(front+j*width+x, next+j*width+x, 64)) {
                            mask |= 1u << (x/64);
                            break;
                        }
                if (!swap)
                    std::memcpy(front, next, 4*width);
            }
            masks_[y/4] = mask;
        }
    }

    unsigned apply(const uint8_t *src, uint8_t *dst, bool compact)
    {
        const bool reuse = compared_ && compact == compact_;
        compact_ = compact;
        compared_ = false;
        reference_ = true;
        unsigned skipped = 0;
        for (unsigned y = 0; y < rows; y += 4) {
            const uint32_t mask = reuse ? masks_[y/4] : (1u << cols)-1;
            unsigned x = 0;
            while (x < cols) {
                if (!(mask >> x)) {
                    skipped += cols-x;
                    break;
                }
                if (!(mask & (1u << x))) {
                    ++skipped;
                    ++x;
                    continue;
                }
                const unsigned start = x;
                while (x < cols && (mask & (1u << x)))
                    ++x;
                const unsigned offset = y*width+start*64, span = (x-start)*64;
                if (compact)
                    average(src+offset, dst+offset, span, 4, y < 720 ? 40 : 28, y < 720 ? 8 : 4, width);
                else
                    filter(src+offset, dst+offset, span, 4, width);
            }
        }
        return skipped;
    }
};

} // namespace map_denoise
} // namespace crs
#endif
