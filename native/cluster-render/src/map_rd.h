// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef CRS_MAP_RD_H
#define CRS_MAP_RD_H

#include "map_cost.h"
#include "map_denoise.h"

#include <cstdlib>
#if defined(__SSE4_1__)
#include <smmintrin.h>
#endif
#include <algorithm>
#include <cstring>
#include <vector>

// Offline experiments for the stepped map. All production builds use the
// original uniform policy. Only enable the side policy for the matching theme.
#ifndef CR_MAP_FOCUS
#define CR_MAP_FOCUS 0
#endif
#ifndef CR_MAP_LUMA_ONLY
#define CR_MAP_LUMA_ONLY 0
#endif
#ifndef CR_MAP_EDGE
#define CR_MAP_EDGE 64
#endif

namespace crs {

// Native YUV420 atlas only. Decisions are made on 4x4 samples of one plane.
// Reusing the committed samples can avoid a new fit and dictionary update.
// Averaging saves dictionary entries. Detail retains individual samples.
struct MapRD {
    static constexpr unsigned width = 1920, height = 720, cols = width / 4;

    struct Policy {
        unsigned span, quantum, hold, detail_price;
    };

    // Factor the block cost into spatial, temporal and colour decisions.
    // Prices are in luma levels. Reserve detail as motion rises, but avoid
    // extra changes when backlogged or missing the processing deadline.
    static Policy policy(const RateDistortion &cost)
    {
        const bool busy = cost.rate >= 72 || cost.tight();
        const unsigned late = cost.time >= 110;
        const unsigned bandwidth = cost.rate >= 94 || cost.balance > 0;
        return {busy ? 12u : 16u, 4, 3 + late, (busy ? 17u : 24u) + bandwidth + late};
    }

    // Two blocks with equal range can be a single outlier or a balanced
    // step edge. The nearer endpoint's distance to the mean distinguishes
    // these cheaply. Never flatten past the absolute range bound.
    static bool flatten(unsigned lo, unsigned mean, unsigned hi, Policy p)
    {
        const unsigned range = hi - lo;
        const unsigned structure = std::min(mean - lo, hi - mean);
        return range <= p.span && range + structure <= p.detail_price;
    }

    // Keep the old samples when the candidate reduces maximum absolute
    // error by at most the resource price. Both errors use the raw input.
    // Returns a bit for every updated block. Keep the scalar kernel as a
    // cross-check for all four luma blocks.
    static unsigned scalar(const uint8_t *src, const uint8_t *shown, uint8_t *dst, Policy p)
    {
        unsigned bits = 0;
        for (unsigned k = 0; k < 4; ++k) {
            unsigned lo = 255, hi = 0, sum = 0;
            for (unsigned j = 0; j < 16; ++j) {
                const unsigned v = src[k*4 + j/4*width + j%4];
                sum += v;
                lo = std::min(lo, v);
                hi = std::max(hi, v);
            }
            const unsigned mean = (sum+8)/16;
            const bool flat = flatten(lo, mean, hi, p);
            unsigned error = 0, candidate = 0;
            for (unsigned j = 0; j < 16; ++j) {
                const unsigned at = k*4 + j/4*width + j%4;
                const unsigned v = flat ? mean : src[at];
                dst[at] = std::min(255u, (v+p.quantum/2) & ~(p.quantum-1));
                error = std::max(error, unsigned(std::abs(int(src[at]) - shown[at])));
                candidate = std::max(candidate, unsigned(std::abs(int(src[at]) - dst[at])));
            }
            if (error > candidate + p.hold)
                bits |= 1u << k;
            else
                for (int j = 0; j < 4; ++j)
                    std::memcpy(dst+j*width+k*4, shown+j*width+k*4, 4);
        }
        return bits;
    }

    static unsigned group(const uint8_t *src, const uint8_t *shown, uint8_t *dst, Policy p)
    {
#if defined(__SSE2__)
        const auto zero = _mm_setzero_si128();
        __m128i v[4], prev[4], pairs = zero, diff = zero, candidate = zero;
        for (unsigned j = 0; j < 4; ++j) {
            v[j] = _mm_loadu_si128(reinterpret_cast<const __m128i *>(src+j*width));
            prev[j] = _mm_loadu_si128(reinterpret_cast<const __m128i *>(shown+j*width));
            const auto delta = _mm_or_si128(_mm_subs_epu8(v[j], prev[j]), _mm_subs_epu8(prev[j], v[j]));
            diff = _mm_max_epu8(diff, delta);
        }
        if (_mm_movemask_epi8(_mm_cmpeq_epi8(_mm_subs_epu8(diff, _mm_set1_epi8(p.hold)), zero)) == 65535) {
            for (unsigned j = 0; j < 4; ++j)
                _mm_storeu_si128(reinterpret_cast<__m128i *>(dst+j*width), prev[j]);
            return 0;
        }
        for (unsigned j = 0; j < 4; ++j) {
#if defined(__SSE4_1__)
            pairs = _mm_add_epi16(pairs, _mm_maddubs_epi16(v[j], _mm_set1_epi8(1)));
#else
            const auto even = _mm_and_si128(v[j], _mm_set1_epi16(255));
            pairs = _mm_add_epi16(pairs, _mm_add_epi16(even, _mm_srli_epi16(v[j], 8)));
#endif
        }
        const auto lo = map_denoise::reduce<false>(v[0], v[1], v[2], v[3]);
        const auto hi = map_denoise::reduce<true>(v[0], v[1], v[2], v[3]);
        const auto span = _mm_sub_epi8(hi, lo);
        const auto excess = _mm_subs_epu8(span, _mm_set1_epi8(p.span));
        const auto sum = _mm_madd_epi16(pairs, _mm_set1_epi16(1));
        auto mean = _mm_srli_epi32(_mm_add_epi32(sum, _mm_set1_epi32(8)), 4);
#if defined(__SSE4_1__)
        mean = _mm_shuffle_epi8(mean, _mm_setr_epi8(0,0,0,0, 4,4,4,4, 8,8,8,8, 12,12,12,12));
#else
        mean = _mm_mullo_epi16(mean, _mm_set1_epi16(257));
        mean = _mm_or_si128(mean, _mm_slli_epi32(mean, 16));
#endif
        const auto structure = _mm_min_epu8(_mm_sub_epi8(hi, mean), _mm_sub_epi8(mean, lo));
        const auto loss_if_flat = _mm_adds_epu8(span, structure);
        const auto detail = _mm_subs_epu8(loss_if_flat, _mm_set1_epi8(p.detail_price));
        const auto flat = _mm_cmpeq_epi8(_mm_or_si128(excess, detail), zero);
#if defined(__SSE4_1__)
        // Native level-rounded pictures already lie on the grid. For a
        // flattened block the worst loss is always at one of its extrema.
        const auto all = _mm_or_si128(_mm_or_si128(v[0], v[1]), _mm_or_si128(v[2], v[3]));
        if (_mm_testz_si128(all, _mm_set1_epi8(p.quantum-1))) {
            const auto q = _mm_and_si128(_mm_add_epi8(mean, _mm_set1_epi8(p.quantum/2)),
                                          _mm_set1_epi8(-p.quantum));
            const auto loss = _mm_max_epu8(_mm_subs_epu8(hi, q), _mm_subs_epu8(q, lo));
            const auto allowance = _mm_adds_epu8(_mm_and_si128(flat, loss), _mm_set1_epi8(p.hold));
            const auto stay = _mm_cmpeq_epi32(_mm_subs_epu8(diff, allowance), zero);
            for (unsigned j = 0; j < 4; ++j) {
                const auto next = _mm_blendv_epi8(_mm_blendv_epi8(v[j], q, flat), prev[j], stay);
                _mm_storeu_si128(reinterpret_cast<__m128i *>(dst+j*width), next);
            }
            return _mm_movemask_ps(_mm_castsi128_ps(stay)) ^ 15;
        }
#endif
        for (unsigned j = 0; j < 4; ++j) {
            const auto raw = v[j];
            const auto a = _mm_or_si128(_mm_and_si128(flat, mean), _mm_andnot_si128(flat, v[j]));
            const auto over = _mm_subs_epu8(a, _mm_set1_epi8(255 - p.quantum/2));
            const auto q = _mm_and_si128(_mm_add_epi8(a, _mm_set1_epi8(p.quantum/2)), _mm_set1_epi8(-p.quantum));
            v[j] = _mm_or_si128(q, _mm_cmpgt_epi8(over, zero));
            const auto loss = _mm_or_si128(_mm_subs_epu8(raw, v[j]), _mm_subs_epu8(v[j], raw));
            candidate = _mm_max_epu8(candidate, loss);
        }
        candidate = _mm_max_epu8(candidate, _mm_or_si128(_mm_srli_epi32(candidate, 16), _mm_slli_epi32(candidate, 16)));
        candidate = _mm_max_epu8(candidate, _mm_or_si128(_mm_srli_epi16(candidate, 8), _mm_slli_epi16(candidate, 8)));
        const auto allowance = _mm_adds_epu8(candidate, _mm_set1_epi8(p.hold));
        const auto stay = _mm_cmpeq_epi32(_mm_subs_epu8(diff, allowance), zero);
        for (unsigned j = 0; j < 4; ++j) {
            const auto next = _mm_or_si128(_mm_and_si128(stay, prev[j]), _mm_andnot_si128(stay, v[j]));
            _mm_storeu_si128(reinterpret_cast<__m128i *>(dst+j*width), next);
        }
        return _mm_movemask_ps(_mm_castsi128_ps(stay)) ^ 15;
#else
        return scalar(src, shown, dst, p);
#endif
    }

    // The motion encoder uses one chroma value per 4x4 luma block.
    // Compare each pair of rows, including the first transition from a
    // full-resolution atlas where the four samples may still differ.
    static void chroma(const uint8_t *src, const uint8_t *shown, uint8_t *dst,
                       uint8_t *mask, bool simd)
    {
#if defined(__SSE4_1__)
        if (simd) {
            const auto zero = _mm_setzero_si128(), ones = _mm_set1_epi8(1);
            __m128i mark[2];
            for (unsigned k = 0; k < 2; ++k) {
                const unsigned at = k * 16;
                auto row = [at](const uint8_t *p) {
                    return _mm_loadu_si128(reinterpret_cast<const __m128i *>(p + at));
                };
                const auto sum = _mm_add_epi16(_mm_maddubs_epi16(row(src), ones),
                                               _mm_maddubs_epi16(row(src + width), ones));
                const auto mean = _mm_srli_epi16(_mm_add_epi16(sum, _mm_set1_epi16(2)), 2);
                const auto avg = _mm_or_si128(mean, _mm_slli_epi16(mean, 8));
                const auto v = _mm_and_si128(_mm_adds_epu8(avg, _mm_set1_epi8(2)), _mm_set1_epi8(-4));
                const auto old = row(shown);
                const auto diff = _mm_sub_epi8(_mm_max_epu8(avg, old), _mm_min_epu8(avg, old));
                const auto stay = _mm_cmpeq_epi16(_mm_subs_epu8(diff, _mm_set1_epi8(2)), zero);
                const auto next = _mm_blendv_epi8(v, old, stay);
                _mm_storeu_si128(reinterpret_cast<__m128i *>(dst + at), next);
                _mm_storeu_si128(reinterpret_cast<__m128i *>(dst + at + width), next);
                const auto changes = _mm_or_si128(_mm_xor_si128(old, next), _mm_xor_si128(row(shown + width), next));
                mark[k] = _mm_cmpeq_epi16(changes, zero);
            }
            auto *out = reinterpret_cast<__m128i *>(mask);
            const auto changed = _mm_andnot_si128(_mm_packs_epi16(mark[0], mark[1]), ones);
            _mm_storeu_si128(out, _mm_or_si128(_mm_loadu_si128(out), changed));
            return;
        }
#else
        (void)simd;
#endif
        for (unsigned i = 0; i < 32; i += 2) {
            const int avg = (src[i]+src[i+1]+src[i+width]+src[i+width+1]+2)/4;
            const bool stay = std::abs(avg-shown[i]) <= 2 && std::abs(avg-shown[i+1]) <= 2;
            for (unsigned j = i; j < i+2; ++j) {
                const auto next = stay ? shown[j] : std::min(252, (avg+2) & ~3);
                dst[j] = dst[j+width] = next;
                mask[i/2] |= shown[j] != next || shown[j+width] != next;
            }
        }
    }

    // At this point chroma and luma have produced only zero or one.
    static unsigned count(const std::vector<uint8_t> &mask)
    {
#if defined(__SSE2__)
        __m128i sum = _mm_setzero_si128();
        static_assert(cols % 16 == 0, "whole RD mask vectors");
        for (unsigned i = 0; i < cols * height / 4; i += 16) {
            const auto v = _mm_loadu_si128(reinterpret_cast<const __m128i *>(mask.data() + i));
            sum = _mm_add_epi64(sum, _mm_sad_epu8(v, _mm_setzero_si128()));
        }
        return _mm_cvtsi128_si32(_mm_add_epi64(sum, _mm_srli_si128(sum, 8)));
#else
        return std::count(mask.begin(), mask.end(), uint8_t(1));
#endif
    }

#if CR_MAP_FOCUS
    static_assert(CR_MAP_EDGE > 0 && CR_MAP_EDGE < 255, "invalid edge contrast");
    static_assert(CR_MAP_FOCUS % 64 == 0 && CR_MAP_FOCUS <= 512 && CR_MAP_FOCUS > 0,
                  "side bands must align to chroma groups and stop before the clear corridor");

    // Do not average away an edge or a narrow glyph in a darkened band.
    // Vertical and horizontal extrema are evaluated before quantization.
    static bool has_edge(const uint8_t *src)
    {
#if defined(__SSE2__)
        const auto *first = reinterpret_cast<const __m128i *>(src);
        auto lo = _mm_loadu_si128(first), hi = lo;
        for (unsigned y = 1; y < 4; ++y) {
            const auto row = _mm_loadu_si128(first+y*(width/16));
            lo = _mm_min_epu8(lo, row);
            hi = _mm_max_epu8(hi, row);
        }
        const auto a = _mm_min_epu8(lo, _mm_srli_si128(lo, 1));
        const auto b = _mm_max_epu8(hi, _mm_srli_si128(hi, 1));
        const auto excess = _mm_subs_epu8(_mm_sub_epi8(b, a), _mm_set1_epi8(CR_MAP_EDGE));
        return (_mm_movemask_epi8(_mm_cmpeq_epi8(excess, _mm_setzero_si128())) & 32767) != 32767;
#else
        for (unsigned x = 0; x < 15; ++x) {
            unsigned lo = 255, hi = 0;
            for (unsigned y = 0; y < 4; ++y)
                for (unsigned k = 0; k < 2; ++k) {
                    const unsigned v = src[y*width+x+k];
                    lo = std::min(lo, v);
                    hi = std::max(hi, v);
                }
            if (hi-lo > CR_MAP_EDGE)
                return true;
        }
        return false;
#endif
    }

    // Two horizontal cells share one read. Rows never cross worker bands.
    // Use a constant YUV colour per cell only under the instrument fades.
    template<unsigned Rows>
    static unsigned faded(const uint8_t *src, const uint8_t *old, uint8_t *dst)
    {
        static_assert(Rows == 2 || Rows == 4, "unexpected atlas plane");
        // The luma-only trial uses a finer grid and original chroma.
        constexpr unsigned shift = CR_MAP_LUMA_ONLY ? 3 : 4;
        constexpr unsigned half = 4*Rows*(1u << shift);
        unsigned bits = 0;
#if defined(__SSE4_1__)
        const auto zero = _mm_setzero_si128();
        auto sum = zero;
        for (unsigned j = 0; j < Rows; ++j)
            sum = _mm_add_epi64(sum, _mm_sad_epu8(_mm_loadu_si128(
                reinterpret_cast<const __m128i *>(src+j*width)), zero));
        const auto rounded = _mm_add_epi64(sum, _mm_set1_epi64x(half));
        const auto value = _mm_slli_epi64(_mm_min_epu16(
            _mm_srli_epi64(rounded, (Rows == 4 ? 5 : 4)+shift), _mm_set1_epi16(255 >> shift)), shift);
        const auto q = _mm_shuffle_epi8(value, _mm_set_epi64x(0x0808080808080808LL, 0));
        auto diff = zero;
        for (unsigned j = 0; j < Rows; ++j) {
            diff = _mm_or_si128(diff, _mm_xor_si128(q,
                _mm_loadu_si128(reinterpret_cast<const __m128i *>(old+j*width))));
            _mm_storeu_si128(reinterpret_cast<__m128i *>(dst+j*width), q);
        }
        if (Rows == 4)
            bits = _mm_movemask_ps(_mm_castsi128_ps(_mm_cmpeq_epi32(diff, zero))) ^ 15;
        else {
            const auto eq = _mm_cmpeq_epi16(diff, zero);
            bits = _mm_movemask_epi8(_mm_packs_epi16(eq, eq)) ^ 65535;
        }
#else
        for (unsigned c = 0; c < 16; c += 8) {
            unsigned sum = 0;
            for (unsigned j = 0; j < Rows; ++j)
                for (unsigned x = c; x < c+8; ++x)
                    sum += src[j*width+x];
            const auto q = std::min(255u >> shift, ((sum+half)/(8*Rows)) >> shift) << shift;
            for (unsigned j = 0; j < Rows; ++j)
                for (unsigned x = c; x < c+8; ++x) {
                    dst[j*width+x] = q;
                    if (q != old[j*width+x])
                        bits |= 1u << (x/Rows);
                }
        }
#endif
        return bits & (Rows == 4 ? 15u : 255u);
    }
#endif

    static void prepare(const uint8_t *src, const uint8_t *shown, uint8_t *dst,
                        uint8_t *mask, const RateDistortion &cost, unsigned first, unsigned end)
    {
        const auto p = policy(cost);
        for (unsigned y = first*4; y < end*4; y += 4) {
            for (unsigned x = 0; x < width; x += 16) {
                const unsigned at = y*width + x;
                unsigned bits;
#if CR_MAP_FOCUS
                const unsigned edge = std::min(x, width - 16 - x);
                if (edge < CR_MAP_FOCUS && !has_edge(src+at)) {
                    bits = faded<4>(src+at, shown+at, dst+at);
                } else
#endif
                    bits = group(src+at, shown+at, dst+at, p);
                // Expand four activity bits to bytes in block order.
                auto *out = mask + (y/4)*cols + x/4;
#if defined(__SSE2__)
                const uint32_t flags = (bits * 0x00204081u) & 0x01010101u;
                std::memcpy(out, &flags, sizeof(flags));
#else
                for (unsigned k = 0; k < 4; ++k)
                    out[k] = (bits >> k) & 1;
#endif
            }
        }
        for (unsigned y = height+first*2; y < height+end*2; y += 2) {
            auto *row = mask + (y-height)/2*cols;
            for (unsigned x = 0; x < width; x += 32) {
                const unsigned at = y*width + x;
                auto *out = row + (x % (width/2))/2;
#if CR_MAP_FOCUS && !CR_MAP_LUMA_ONLY
                const unsigned cx = x % (width/2);
                if (std::min(cx, width/2-32-cx) < CR_MAP_FOCUS/2) {
                    for (unsigned c = 0; c < 32; c += 16) {
                        const auto bits = faded<2>(src+at+c, shown+at+c, dst+at+c);
                        for (unsigned k = 0; k < 8; ++k)
                            out[c/2+k] |= (bits >> k) & 1;
                    }
                    continue;
                }
#endif
                chroma(src+at, shown+at, dst+at, out, true);
            }
        }
    }
};
} // namespace crs
#endif
