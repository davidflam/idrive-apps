// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef CRS_MAP_DENOISE_H
#define CRS_MAP_DENOISE_H

#include <algorithm>
#include <cstdint>
#if defined(__SSE2__)
#include <emmintrin.h>
#endif

namespace crs {
namespace map_denoise {

// Smooth decoder residuals only within a narrow band of each extreme.
// A level can move by at most four. Higher contrast boundaries are kept.
inline void scalar(const uint8_t *in, uint8_t *out, unsigned w, unsigned h)
{
    for (unsigned y = 0; y < h; y += 4)
        for (unsigned x = 0; x < w; x += 4) {
            const unsigned at = y*w+x;
            int lo = 255, hi = 0;
            for (unsigned j = 0; j < 4; ++j)
                for (unsigned i = 0; i < 4; ++i) {
                    int a = in[at+j*w+i];
                    lo = std::min(lo, a);
                    hi = std::max(hi, a);
                }
            int low = lo, high = hi;
            if (hi-lo > 16) {
                for (unsigned j = 0; j < 4; ++j)
                    for (unsigned i = 0; i < 4; ++i) {
                        const int a = in[at+j*w+i];
                        if (a-lo <= 8) low = std::max(low, a);
                        if (hi-a <= 8) high = std::min(high, a);
                    }
            }
            for (unsigned j = 0; j < 4; ++j)
                for (unsigned i = 0; i < 4; ++i) {
                    const int a = in[at+j*w+i];
                    out[at+j*w+i] = hi-lo <= 8 ? (lo+hi+1)/2 :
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
    v = op(v, _mm_or_si128(_mm_srli_epi32(v, 16), _mm_slli_epi32(v, 16)));
    return op(v, _mm_or_si128(_mm_srli_epi16(v, 8), _mm_slli_epi16(v, 8)));
}
#endif

// The native 1920x1080 atlas consists of three 4-aligned planes.
inline void filter(const uint8_t *in, uint8_t *out, unsigned w, unsigned h)
{
#if defined(__SSE2__)
    const auto zero = _mm_setzero_si128();
    const auto eight = _mm_set1_epi8(8);
    for (unsigned y = 0; y < h; y += 4)
        for (unsigned x = 0; x < w; x += 16) {
            const unsigned at = y*w+x;
            __m128i a[4], low[4], high[4];
            for (unsigned j = 0; j < 4; ++j)
                a[j] = _mm_loadu_si128(reinterpret_cast<const __m128i *>(in+at+j*w));
            const auto lo = reduce<false>(a[0], a[1], a[2], a[3]);
            const auto hi = reduce<true>(a[0], a[1], a[2], a[3]);
            const auto span = _mm_sub_epi8(hi, lo);
            const auto flat = _mm_cmpeq_epi8(_mm_subs_epu8(span, eight), zero);
            const auto mid = _mm_avg_epu8(lo, hi);
            if (_mm_movemask_epi8(flat) == 65535) {
                for (unsigned j = 0; j < 4; ++j)
                    _mm_storeu_si128(reinterpret_cast<__m128i *>(out+at+j*w), mid);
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
                _mm_storeu_si128(reinterpret_cast<__m128i *>(out+at+j*w), b);
            }
        }
#else
    scalar(in, out, w, h);
#endif
}

} // namespace map_denoise
} // namespace crs
#endif
