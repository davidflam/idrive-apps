/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Robert Nisipeanu */
#include "block_pack.h"

#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <system_error>
#include <thread>

#if defined(__SSE4_1__)
#include <smmintrin.h>
#elif defined(__SSE2__)
#include <emmintrin.h>
#endif

namespace crk {

/* Pixel p = floor(v_uv * u_size), as the atlas shader places it (row 0 at
 * the top). Four rows of blocks share one row of two indices per texel.
 * Divide at the centre of an index so an approximate reciprocal cannot
 * round an exact row boundary down to the previous row. */
const char *const kMapLookup = R"(
uniform float u_indexed;
vec2 map_block(vec2 blk) {
    if (u_indexed < 0.5) return blk;
    float cols = u_size.x * 0.25;
    float n = blk.y * cols + blk.x;
    if (u_indexed > 1.5) {
        // Native panel only. Two selectors per texel, then one texel
        // per horizontal pair. A square names two consecutive pairs.
        bool square = u_indexed > 2.5;
        float pair = square ? floor(blk.y * 0.5) * 240.0 + floor(blk.x * 0.5) : floor(n * 0.5);
        float texel = floor(pair * 0.5);
        float y = floor((texel + 0.5) / 960.0);
        vec4 pairs = texture2D(u_image, (vec2(texel - y * 960.0, y) + 0.5) / vec2(960.0, 180.0));
        vec2 pair_id = pair - floor(pair * 0.5) * 2.0 < 0.5 ? pairs.rg : pairs.ba;
        float pi = byte_of(pair_id.x) + 256.0 * byte_of(pair_id.y);
        if (square) pi = 2.0 * pi + mod(blk.y, 2.0);
        float py = floor((pi + 0.5) / 960.0);
        vec4 tuple = texture2D(u_image, (vec2(pi - py * 960.0, (square ? 12.0 : 23.0) + py) + 0.5) / vec2(960.0, 180.0));
        vec2 id = mod(blk.x, 2.0) < 0.5 ? tuple.rg : tuple.ba;
        float ix = byte_of(id.x) + 256.0 * byte_of(id.y);
        float row = floor((ix + 0.5) / 480.0);
        return vec2(ix - row * 480.0, 45.0 + row);
    }
    float pair = floor(n * 0.5);
    float y = floor((pair + 0.5) / (cols * 2.0));
    vec2 uv = (vec2(pair - y * cols * 2.0, y) + 0.5) / (u_size * vec2(0.5, 0.25));
    vec4 ids = texture2D(u_image, uv);
    vec2 id = n - pair * 2.0 < 0.5 ? ids.rg : ids.ba;
    float ix = byte_of(id.x) + 256.0 * byte_of(id.y);
    float row = floor((ix + 0.5) / cols);
    return vec2(ix - row * cols, ceil(u_size.y / 16.0) + row);
}
)";

static const char *const kBlockHeader = R"(#version 100
precision highp float;
uniform sampler2D u_image;
uniform vec2 u_size;
uniform float u_opacity;
varying vec2 v_uv;
float byte_of(float s) { return floor(s * 255.0 + 0.5); }
vec3 rgb565(float lo, float hi) {
    float r = floor(hi * 0.125);
    float g_hi = hi - r * 8.0;
    float g_lo = floor(lo * 0.03125);
    float b = lo - g_lo * 32.0;
    float g = g_hi * 8.0 + g_lo;
    return vec3(r * (1.0 / 31.0), g * (1.0 / 63.0), b * (1.0 / 31.0));
}
)";
static const char *const kBlockCoords = R"(void main() {
    vec2 p = clamp(floor(v_uv * u_size), vec2(0.0), u_size - 1.0);
    vec2 blk = floor(p * 0.25);
    vec2 q = p - blk * 4.0;
    vec2 inv_tex = vec2(2.0, 4.0) / u_size;
)";
static const char *const kBlockColor = R"(    float ty = (blk.y + 0.5) * inv_tex.y;
    vec4 e = texture2D(u_image, vec2((blk.x * 2.0 + 0.5) * inv_tex.x, ty));
    vec4 s = texture2D(u_image, vec2((blk.x * 2.0 + 1.5) * inv_tex.x, ty));
    vec3 c0 = rgb565(byte_of(e.r), byte_of(e.g));
    vec3 c1 = rgb565(byte_of(e.b), byte_of(e.a));
    float row = byte_of(q.y < 1.0 ? s.r : q.y < 2.0 ? s.g : q.y < 3.0 ? s.b : s.a);
    float mul = q.x < 1.0 ? 1.0 : q.x < 2.0 ? 0.25 : q.x < 3.0 ? 0.0625 : 0.015625;
    float shifted = floor(row * mul);
    float sel = shifted - floor(shifted * 0.25) * 4.0;
    float w = sel < 0.5 ? 0.0 : sel < 1.5 ? 1.0 : sel < 2.5 ? (1.0 / 3.0) : (2.0 / 3.0);
    gl_FragColor = vec4(mix(c0, c1, w), u_opacity);
})";

/* kBlockFragmentShader's decode at pixel p and its four neighbours (clamped
 * to the picture), then contrast-adaptive sharpening (AMD FidelityFX CAS's
 * cross form) per channel: the weight -amp / (8 - 3 * 0.6) of each
 * neighbour, amp = sqrt(min(mn, 1 - mx) / mx) over the five, so flat areas
 * and hard edges that already span the range are left nearly alone. Read
 * the centre block once and fetch another only across a 4x4 boundary. */
static const char *const kSharpBody = R"(
struct Block {
    vec3 a;
    vec3 b;
    vec4 selectors;
};
Block readBlock(vec2 blk) {
    vec2 inv_tex = vec2(2.0, 4.0) / u_size;
#ifdef MAP_INDEX
    blk = map_block(blk);
#endif
    float ty = (blk.y + 0.5) * inv_tex.y;
    vec4 e = texture2D(u_image, vec2((blk.x * 2.0 + 0.5) * inv_tex.x, ty));
    vec4 selectors = texture2D(u_image, vec2((blk.x * 2.0 + 1.5) * inv_tex.x, ty));
    vec3 c0 = rgb565(byte_of(e.r), byte_of(e.g));
    vec3 c1 = rgb565(byte_of(e.b), byte_of(e.a));
    return Block(c0, c1, selectors);
}
vec3 pixel(Block block, vec2 q) {
    float row = byte_of(q.y < 1.0 ? block.selectors.r : q.y < 2.0 ? block.selectors.g :
                              q.y < 3.0 ? block.selectors.b : block.selectors.a);
    float mul = q.x < 1.0 ? 1.0 : q.x < 2.0 ? 0.25 : q.x < 3.0 ? 0.0625 : 0.015625;
    float shifted = floor(row * mul);
    float sel = shifted - floor(shifted * 0.25) * 4.0;
    float w = sel < 0.5 ? 0.0 : sel < 1.5 ? 1.0 : sel < 2.5 ? (1.0 / 3.0) : (2.0 / 3.0);
    return mix(block.a, block.b, w);
}
vec3 neighbour(Block centre, vec2 centreBlock, vec2 p) {
    p = clamp(p, vec2(0.0), u_size - 1.0);
    vec2 blk = floor(p * 0.25);
    if (all(equal(blk, centreBlock))) return pixel(centre, p - blk * 4.0);
    return pixel(readBlock(blk), p - blk * 4.0);
}
void main() {
    vec2 p = clamp(floor(v_uv * u_size), vec2(0.0), u_size - 1.0);
    vec2 blk = floor(p * 0.25);
    Block centre = readBlock(blk);
    vec3 c = pixel(centre, p - blk * 4.0);
    vec3 a = neighbour(centre, blk, p - vec2(0.0, 1.0));
    vec3 b = neighbour(centre, blk, p - vec2(1.0, 0.0));
    vec3 d = neighbour(centre, blk, p + vec2(1.0, 0.0));
    vec3 f = neighbour(centre, blk, p + vec2(0.0, 1.0));
    vec3 mn = min(min(min(a, b), min(d, f)), c);
    vec3 mx = max(max(max(a, b), max(d, f)), c);
    vec3 amp = sqrt(clamp(min(mn, 1.0 - mx) / max(mx, 0.00001), 0.0, 1.0));
    vec3 w = amp * (-1.0 / 6.2);
    gl_FragColor = vec4(clamp((w * (a + b + d + f) + c) / (1.0 + 4.0 * w), 0.0, 1.0), u_opacity);
})";
static const std::string direct = std::string(kBlockHeader) + kBlockCoords + kBlockColor;
const char *const kBlockFragmentShader = direct.c_str();

static const std::string sharp = std::string(kBlockHeader) + kSharpBody;
const char *const kBlockSharpFragmentShader = sharp.c_str();

std::string map_block_shader(bool sharpen)
{
    if (sharpen)
        return std::string(kBlockHeader) + kMapLookup + "#define MAP_INDEX\n" + kSharpBody;
    return std::string(kBlockHeader) + kMapLookup + kBlockCoords + "    blk = map_block(blk);\n" + kBlockColor;
}

const char *const kMapVertex300 = R"(#version 300 es
in vec2 a_position;
uniform mat4 u_mvp;
out vec2 v_uv;
void main() {
    v_uv = vec2(a_position.x, 1.0 - a_position.y);
    gl_Position = u_mvp * vec4(a_position, 0.0, 1.0);
})";

// RAMSES supplies normalized RGBA8. Keep the same layout on ES 2 and ES 3.
std::string map_block_shader300(bool sharpen)
{
    const char *decode = R"(#version 300 es
precision highp float;
precision highp int;
uniform highp sampler2D u_image;
uniform vec2 u_size;
uniform float u_opacity;
uniform float u_indexed;
in vec2 v_uv;
out vec4 colour;
struct Block {
    vec3 a;
    vec3 b;
    uint selectors;
};
uvec4 bytesAt(ivec2 p) {
    return uvec4(texelFetch(u_image, p, 0) * 255.0 + 0.5);
}
vec3 rgb565(uint v) {
    return vec3(v >> 11u, (v >> 5u) & 63u, v & 31u) * vec3(1.0/31.0, 1.0/63.0, 1.0/31.0);
}
Block readBlock(ivec2 b, bool flatShortcut) {
    if (u_indexed > 1.5) {
        // Native 1920x720 paired layout. See kMapLookup's ES 2 twin.
        int n = b.y * 480 + b.x;
        bool square = u_indexed > 2.5;
        int pair = square ? (b.y >> 1) * 240 + (b.x >> 1) : n >> 1;
        uvec4 pairs = bytesAt(ivec2((pair >> 1) % 960, (pair >> 1) / 960));
        uvec2 pair_id = (pair & 1) == 0 ? pairs.rg : pairs.ba;
        int pi = int(pair_id.x | (pair_id.y << 8u));
        if (square) pi = 2 * pi + (b.y & 1);
        uvec4 tuple = bytesAt(ivec2(pi % 960, (square ? 12 : 23) + pi / 960));
        uvec2 id = (n & 1) == 0 ? tuple.rg : tuple.ba;
        int i = int(id.x | (id.y << 8u));
        b = ivec2(i % 480, 45 + i / 480);
    } else if (u_indexed > 0.5) {
        int cols = int(u_size.x) >> 2;
        int n = (b.y & 3) * cols + b.x;
        uvec4 pair = bytesAt(ivec2(n >> 1, b.y >> 2));
        uvec2 id = (n & 1) == 0 ? pair.rg : pair.ba;
        int i = int(id.x | (id.y << 8u));
        // The 1920-wide panel has a fixed divisor for every fragment.
        int row = cols == 480 ? i / 480 : i / cols;
        b = ivec2(i - row * cols, ((int(u_size.y) + 15) >> 4) + row);
    }
    b.x *= 2;
    uvec4 e = bytesAt(b);
    if (flatShortcut && all(equal(e.xy, e.zw))) {
        vec3 flatColor = rgb565(e.x | (e.y << 8u));
        return Block(flatColor, flatColor, 0u);
    }
    uvec4 s = bytesAt(b + ivec2(1, 0));
    return Block(rgb565(e.x | (e.y << 8u)), rgb565(e.z | (e.w << 8u)),
                 s.x | (s.y << 8u) | (s.z << 16u) | (s.w << 24u));
}
vec3 pixel(Block b, ivec2 p) {
    uint shift = uint((p.y & 3) * 8 + (p.x & 3) * 2);
    uint sel = (b.selectors >> shift) & 3u;
    float w = sel < 2u ? float(sel) : float(sel - 1u) * (1.0 / 3.0);
    return mix(b.a, b.b, w);
}
)";
    const char *start = R"(
void main() {
    ivec2 p = ivec2(clamp(floor(v_uv * u_size), vec2(0.0), u_size - 1.0));
    Block centre = readBlock(p >> 2, allowFlat);
    vec3 c = pixel(centre, p);
)";
    if (!sharpen)
        return std::string(decode) + "const bool allowFlat = true;\n" + start + "    colour = vec4(c, u_opacity);\n}";
    // Fetch neighbours only when crossing a block boundary.
    return std::string(decode) + R"(
// Keep the original interpolation rounding for sharpening.
const bool allowFlat = false;
vec3 neighbour(Block centre, ivec2 p, ivec2 delta) {
    ivec2 q = clamp(p + delta, ivec2(0), ivec2(u_size) - 1);
    if (all(equal(q >> 2, p >> 2))) return pixel(centre, q);
    return pixel(readBlock(q >> 2, allowFlat), q);
}
)" + start + R"(    vec3 a = neighbour(centre, p, ivec2(0, -1));
    vec3 b = neighbour(centre, p, ivec2(-1, 0));
    vec3 d = neighbour(centre, p, ivec2(1, 0));
    vec3 f = neighbour(centre, p, ivec2(0, 1));
    vec3 mn = min(min(min(a, b), min(d, f)), c);
    vec3 mx = max(max(max(a, b), max(d, f)), c);
    vec3 amp = sqrt(clamp(min(mn, 1.0 - mx) / max(mx, 0.00001), 0.0, 1.0));
    vec3 w = amp * (-1.0 / 6.2);
    colour = vec4(clamp((w * (a + b + d + f) + c) / (1.0 + 4.0 * w), 0.0, 1.0), u_opacity);
})";
}

namespace {

uint8_t clamp_level(double v)
{
    return (uint8_t)std::lround(v < 0 ? 0 : v > 255 ? 255 : v);
}

uint8_t clamp_int(int v)
{
    return (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
}

/* Columns [2 * cj0, 2 * cj1) of row y as RGB planes r, g, b (2 * (cj1 - cj0)
 * bytes each), the atlas shader's way: chroma bilinear at (x / 2, y / 2 - 1/4)
 * in its plane, edges clamped, which comes to fixed weights (an even x takes a
 * sample, an odd one the mean of two; a row takes 3/4 of its chroma row and
 * 1/4 of the one above or below), then full-range BT.601 in 16-bit fixed point
 * on 8 x the chroma (each coefficient x 65536 / 8, rounded half up). cu and cv
 * are scratch of (cj1 - cj0) + 1. simd: the SSE2 path where there is one; both
 * give the same bytes. */
void rgb_row_span(const uint8_t *atlas, uint32_t w, uint32_t h, uint32_t y, uint32_t cj0, uint32_t cj1, int16_t *cu,
                  int16_t *cv, uint8_t *r, uint8_t *g, uint8_t *b, bool simd)
{
    const uint32_t cw = w / 2, ch = h / 2, n = cj1 - cj0;
    const uint8_t *uplane = atlas + (size_t)w * h, *vplane = uplane + cw;   /* U | V side by side, w apart */
    const uint32_t k = y / 2;
    const uint32_t other = y % 2 ? std::min(k + 1, ch - 1) : (k ? k - 1 : 0);
    const uint8_t *u3 = uplane + (size_t)k * w + cj0, *u1 = uplane + (size_t)other * w + cj0;
    const uint8_t *v3 = vplane + (size_t)k * w + cj0, *v1 = vplane + (size_t)other * w + cj0;
    const uint8_t *yrow = atlas + (size_t)y * w + (size_t)cj0 * 2;
    uint32_t j = 0;
#if defined(__SSE2__)
    if (simd) {
        const __m128i zero = _mm_setzero_si128();
        for (; j + 8 <= n; j += 8) {
            const __m128i a = _mm_unpacklo_epi8(_mm_loadl_epi64(reinterpret_cast<const __m128i *>(u3 + j)), zero);
            const __m128i c = _mm_unpacklo_epi8(_mm_loadl_epi64(reinterpret_cast<const __m128i *>(u1 + j)), zero);
            const __m128i d = _mm_unpacklo_epi8(_mm_loadl_epi64(reinterpret_cast<const __m128i *>(v3 + j)), zero);
            const __m128i e = _mm_unpacklo_epi8(_mm_loadl_epi64(reinterpret_cast<const __m128i *>(v1 + j)), zero);
            _mm_storeu_si128(reinterpret_cast<__m128i *>(cu + j), _mm_add_epi16(_mm_add_epi16(a, _mm_add_epi16(a, a)), c));
            _mm_storeu_si128(reinterpret_cast<__m128i *>(cv + j), _mm_add_epi16(_mm_add_epi16(d, _mm_add_epi16(d, d)), e));
        }
    }
#endif
    /* 4 x the chroma column by column: 3 x this row + the other row */
    for (; j < n; j++) {
        cu[j] = (int16_t)(3 * u3[j] + u1[j]);
        cv[j] = (int16_t)(3 * v3[j] + v1[j]);
    }
    if (cj1 < cw) {
        cu[n] = (int16_t)(3 * u3[n] + u1[n]);
        cv[n] = (int16_t)(3 * v3[n] + v1[n]);
    } else {
        cu[n] = cu[n - 1];
        cv[n] = cv[n - 1];
    }
    j = 0;
#if defined(__SSE2__)
    if (simd) {
        /* 8 chroma columns, 16 pixels, at a time: each channel's term is a
         * pmaddwd of (chroma, 2) or (u, v) pairs with (coefficient, 16384)
         * or the two coefficients, + 32768 >> 16 exactly as below; the
         * saturating packs clamp. */
        const __m128i bias = _mm_set1_epi16(-1024), two = _mm_set1_epi16(2), round = _mm_set1_epi32(32768);
        const __m128i kr = _mm_set1_epi32(11485 | 16384 << 16), kb = _mm_set1_epi32(14516 | 16384 << 16);
        const __m128i kg = _mm_set1_epi32((-2819 & 0xffff) | -5850 * 65536);
        const __m128i lo_byte = _mm_set1_epi16(0xff);
        auto term = [](__m128i lo, __m128i hi, __m128i k, __m128i add) {
            return _mm_packs_epi32(_mm_srai_epi32(_mm_add_epi32(_mm_madd_epi16(lo, k), add), 16),
                                   _mm_srai_epi32(_mm_add_epi32(_mm_madd_epi16(hi, k), add), 16));
        };
        const __m128i zero32 = _mm_setzero_si128();
        for (; j + 8 <= n; j += 8) {
            const __m128i c0 = _mm_loadu_si128(reinterpret_cast<const __m128i *>(cu + j));
            const __m128i c1 = _mm_loadu_si128(reinterpret_cast<const __m128i *>(cu + j + 1));
            const __m128i d0 = _mm_loadu_si128(reinterpret_cast<const __m128i *>(cv + j));
            const __m128i d1 = _mm_loadu_si128(reinterpret_cast<const __m128i *>(cv + j + 1));
            /* 8 x the chroma, less 8 x 128, at the even and the odd pixels */
            const __m128i ue = _mm_add_epi16(_mm_add_epi16(c0, c0), bias), uo = _mm_add_epi16(_mm_add_epi16(c0, c1), bias);
            const __m128i ve = _mm_add_epi16(_mm_add_epi16(d0, d0), bias), vo = _mm_add_epi16(_mm_add_epi16(d0, d1), bias);
            const __m128i yy = _mm_loadu_si128(reinterpret_cast<const __m128i *>(yrow + 2 * j));
            const __m128i ye = _mm_and_si128(yy, lo_byte), yo = _mm_srli_epi16(yy, 8);
            __m128i out[3];
            for (int c = 0; c < 3; c++) {
                __m128i te, to;
                if (c == 1) {
                    te = term(_mm_unpacklo_epi16(ue, ve), _mm_unpackhi_epi16(ue, ve), kg, round);
                    to = term(_mm_unpacklo_epi16(uo, vo), _mm_unpackhi_epi16(uo, vo), kg, round);
                } else {
                    const __m128i se = c == 0 ? ve : ue, so = c == 0 ? vo : uo, k = c == 0 ? kr : kb;
                    te = term(_mm_unpacklo_epi16(se, two), _mm_unpackhi_epi16(se, two), k, zero32);
                    to = term(_mm_unpacklo_epi16(so, two), _mm_unpackhi_epi16(so, two), k, zero32);
                }
                const __m128i e = _mm_add_epi16(ye, te), o = _mm_add_epi16(yo, to);
                out[c] = _mm_packus_epi16(_mm_unpacklo_epi16(e, o), _mm_unpackhi_epi16(e, o));
            }
            _mm_storeu_si128(reinterpret_cast<__m128i *>(r + 2 * j), out[0]);
            _mm_storeu_si128(reinterpret_cast<__m128i *>(g + 2 * j), out[1]);
            _mm_storeu_si128(reinterpret_cast<__m128i *>(b + 2 * j), out[2]);
        }
    }
#else
    (void)simd;
#endif
    /* 8 x the chroma, less 8 x 128: an even pixel twice its column, an odd
     * one its column and the next */
    for (; j < n; j++)
        for (uint32_t odd = 0; odd < 2; odd++) {
            const int u = cu[j] + cu[j + odd] - 1024, v = cv[j] + cv[j + odd] - 1024, yy = yrow[2 * j + odd];
            r[2 * j + odd] = clamp_int(yy + ((11485 * v + 32768) >> 16));
            g[2 * j + odd] = clamp_int(yy + ((-2819 * u - 5850 * v + 32768) >> 16));
            b[2 * j + odd] = clamp_int(yy + ((14516 * u + 32768) >> 16));
        }
}

void to_rgb(const uint8_t *atlas, uint32_t w, uint32_t h, uint8_t *out, bool simd)
{
    std::vector<int16_t> cu(w / 2 + 1), cv(w / 2 + 1);
    std::vector<uint8_t> planes((size_t)w * 3);
    uint8_t *r = planes.data(), *g = r + w, *b = g + w;
    for (uint32_t y = 0; y < h; y++) {
        rgb_row_span(atlas, w, h, y, 0, w / 2, cu.data(), cv.data(), r, g, b, simd);
        uint8_t *o = out + (size_t)y * w * 3;
        for (uint32_t x = 0; x < w; x++) {
            o[3 * x] = r[x];
            o[3 * x + 1] = g[x];
            o[3 * x + 2] = b[x];
        }
    }
}

/* Quantising and expanding, tabled: round(v * max / 255) half up for a
 * level v, and round(q * 255 / max) for a 5- or 6-bit q. */
struct Tables {
    uint8_t to5[256], to6[256], from5[32], from6[64];
    Tables()
    {
        for (int v = 0; v < 256; v++) {
            to5[v] = (uint8_t)((v * 62 + 255) / 510);
            to6[v] = (uint8_t)((v * 126 + 255) / 510);
        }
        for (int q = 0; q < 32; q++)
            from5[q] = (uint8_t)((q * 255 + 15) / 31);
        for (int q = 0; q < 64; q++)
            from6[q] = (uint8_t)((q * 255 + 31) / 63);
    }
};
const Tables kT;

uint16_t to565(const int c[3])
{
    return (uint16_t)(kT.to5[c[0]] << 11 | kT.to6[c[1]] << 5 | kT.to5[c[2]]);
}

/* The 565 colour on the 0-255 scale, rounded. */
void expand565(uint16_t q, int c[3])
{
    c[0] = kT.from5[q >> 11];
    c[1] = kT.from6[(q >> 5) & 63];
    c[2] = kT.from5[q & 31];
}

/* A block's 16 pixels, row by row, as R, G and B. */
struct Block {
    uint8_t c[3][16];
};

/* Each pixel's place along c1 -> c0 as the number of thresholds it passes,
 * 1/6, 1/2 and 5/6 of the way (all 3 when c0 = c1). The count is also the
 * pixel's weight of c0 in thirds for the refit, and its selector is
 * kSelector[count]: c1, (c0 + 2 c1) / 3, (2 c0 + c1) / 3 or c0. */
const uint8_t kSelector[4] = {1, 3, 2, 0};

void counts(const Block &p, uint16_t q0, uint16_t q1, int16_t cnt[16], bool simd)
{
    int e0[3], e1[3];
    expand565(q0, e0);
    expand565(q1, e1);
    const int d0 = e0[0] - e1[0], d1 = e0[1] - e1[1], d2 = e0[2] - e1[2];
    const int dd = d0 * d0 + d1 * d1 + d2 * d2;
    if (dd <= 0) {
        std::fill(cnt, cnt + 16, (int16_t)3);
        return;
    }
    const int k = e1[0] * d0 + e1[1] * d1 + e1[2] * d2;   /* a pixel's dot is px . d - k */
#if defined(__SSE2__)
    if (simd) {
        /* pmaddwd of (r, g) with (d0, d1) and of (b, 0) with (d2, 0) */
        const __m128i zero = _mm_setzero_si128();
        const __m128i drg = _mm_set1_epi32((int)((uint32_t)(d0 & 0xffff) | (uint32_t)d1 << 16));
        const __m128i db = _mm_set1_epi32(d2 & 0xffff);
        /* All operands are integers, so a strict comparison against a
         * fraction is exactly a comparison against its floored threshold.
         * Keeping dot unscaled saves three vector additions per four pixels. */
        const int sixth = dd / 6;
        const __m128i vk = _mm_set1_epi32(k);
        const __m128i t1 = _mm_set1_epi32(sixth), t2 = _mm_set1_epi32(dd / 2),
                      t3 = _mm_set1_epi32(dd - sixth - (dd != sixth * 6));
        for (int half = 0; half < 2; half++) {
            auto load = [&](int c) {
                return _mm_unpacklo_epi8(_mm_loadl_epi64(reinterpret_cast<const __m128i *>(p.c[c] + 8 * half)), zero);
            };
            const __m128i r = load(0), g = load(1), b = load(2);
            __m128i n[2];
            for (int q = 0; q < 2; q++) {
                const __m128i rg = q ? _mm_unpackhi_epi16(r, g) : _mm_unpacklo_epi16(r, g);
                const __m128i b0 = q ? _mm_unpackhi_epi16(b, zero) : _mm_unpacklo_epi16(b, zero);
                const __m128i dot = _mm_sub_epi32(_mm_add_epi32(_mm_madd_epi16(rg, drg), _mm_madd_epi16(b0, db)), vk);
                /* each threshold passed is a -1 mask */
                n[q] = _mm_sub_epi32(_mm_sub_epi32(_mm_sub_epi32(zero, _mm_cmpgt_epi32(dot, t1)),
                                                   _mm_cmpgt_epi32(dot, t2)),
                                     _mm_cmpgt_epi32(dot, t3));
            }
            _mm_storeu_si128(reinterpret_cast<__m128i *>(cnt + 8 * half), _mm_packs_epi32(n[0], n[1]));
        }
        return;
    }
#else
    (void)simd;
#endif
    for (int i = 0; i < 16; i++) {
        const int dot = p.c[0][i] * d0 + p.c[1][i] * d1 + p.c[2][i] * d2 - k;
        cnt[i] = (int16_t)((6 * dot > dd) + (2 * dot > dd) + (6 * dot > 5 * dd));
    }
}

void fit_block(const Block &p, uint8_t *out, bool simd)
{
    int lo = 0, hi = 0, sum[3] = {0, 0, 0};
#if defined(__SSE2__)
    __m128i r_lo{}, r_hi{}, g_lo{}, g_hi{}, b_lo{}, b_hi{};
    const __m128i zero = _mm_setzero_si128();
    auto sum16_u8 = [zero](__m128i v) {
        const __m128i s = _mm_sad_epu8(v, zero);
        return _mm_cvtsi128_si32(_mm_add_epi32(s, _mm_srli_si128(s, 8)));
    };
    auto sum4_i32 = [](__m128i v) {
        v = _mm_add_epi32(v, _mm_srli_si128(v, 8));
        v = _mm_add_epi32(v, _mm_srli_si128(v, 4));
        return _mm_cvtsi128_si32(v);
    };
    if (simd) {
        const __m128i vr = _mm_loadu_si128(reinterpret_cast<const __m128i *>(p.c[0]));
        const __m128i vg = _mm_loadu_si128(reinterpret_cast<const __m128i *>(p.c[1]));
        const __m128i vb = _mm_loadu_si128(reinterpret_cast<const __m128i *>(p.c[2]));
#if defined(__SSE4_1__)
        // Flat streets, fills and black dashboard interiors have identical
        // endpoints. Check all 48 bytes before doing either least-squares fit.
        auto spread = [zero](__m128i v) {
            return _mm_xor_si128(v, _mm_shuffle_epi8(v, zero));
        };
        const auto diff = _mm_or_si128(spread(vr), _mm_or_si128(spread(vg), spread(vb)));
        if (_mm_testz_si128(diff, diff)) {
            const int rgb[] = {p.c[0][0], p.c[1][0], p.c[2][0]};
            const uint64_t pair = uint64_t(to565(rgb)) * 65537;
            std::memcpy(out, &pair, sizeof pair);
            return;
        }
#endif
        sum[0] = sum16_u8(vr);
        sum[1] = sum16_u8(vg);
        sum[2] = sum16_u8(vb);
        r_lo = _mm_unpacklo_epi8(vr, zero);
        r_hi = _mm_unpackhi_epi8(vr, zero);
        g_lo = _mm_unpacklo_epi8(vg, zero);
        g_hi = _mm_unpackhi_epi8(vg, zero);
        b_lo = _mm_unpacklo_epi8(vb, zero);
        b_hi = _mm_unpackhi_epi8(vb, zero);
        const __m128i w77 = _mm_set1_epi16(77), w150 = _mm_set1_epi16(150), w29 = _mm_set1_epi16(29);
        const __m128i l_lo = _mm_add_epi16(_mm_add_epi16(_mm_mullo_epi16(r_lo, w77), _mm_mullo_epi16(g_lo, w150)),
                                           _mm_mullo_epi16(b_lo, w29));
        const __m128i l_hi = _mm_add_epi16(_mm_add_epi16(_mm_mullo_epi16(r_hi, w77), _mm_mullo_epi16(g_hi, w150)),
                                           _mm_mullo_epi16(b_hi, w29));
#if defined(__SSE4_1__)
        // PHMINPOSUW breaks ties at the first lane, as does the scalar fit.
        auto first_min = [](__m128i a, __m128i b) {
            const unsigned x = _mm_cvtsi128_si32(_mm_minpos_epu16(a));
            const unsigned y = _mm_cvtsi128_si32(_mm_minpos_epu16(b));
            return (x & 65535) <= (y & 65535) ? x >> 16 : 8 + (y >> 16);
        };
        lo = first_min(l_lo, l_hi);
        const __m128i ones = _mm_set1_epi16(-1);
        hi = first_min(_mm_xor_si128(l_lo, ones), _mm_xor_si128(l_hi, ones));
#else
        const __m128i sign_bit = _mm_set1_epi16((short)-32768);
        const __m128i bl_lo = _mm_xor_si128(l_lo, sign_bit);
        const __m128i bl_hi = _mm_xor_si128(l_hi, sign_bit);
        __m128i mn = _mm_min_epi16(bl_lo, bl_hi);
        mn = _mm_min_epi16(mn, _mm_srli_si128(mn, 8));
        mn = _mm_min_epi16(mn, _mm_srli_si128(mn, 4));
        mn = _mm_min_epi16(mn, _mm_srli_si128(mn, 2));
        mn = _mm_shufflelo_epi16(mn, 0);
        mn = _mm_unpacklo_epi64(mn, mn);
        const uint32_t mn_lo = (uint32_t)_mm_movemask_epi8(_mm_cmpeq_epi16(bl_lo, mn));
        lo = mn_lo ? (__builtin_ctz(mn_lo) >> 1)
                   : 8 + (__builtin_ctz((uint32_t)_mm_movemask_epi8(_mm_cmpeq_epi16(bl_hi, mn))) >> 1);
        __m128i mx = _mm_max_epi16(bl_lo, bl_hi);
        mx = _mm_max_epi16(mx, _mm_srli_si128(mx, 8));
        mx = _mm_max_epi16(mx, _mm_srli_si128(mx, 4));
        mx = _mm_max_epi16(mx, _mm_srli_si128(mx, 2));
        mx = _mm_shufflelo_epi16(mx, 0);
        mx = _mm_unpacklo_epi64(mx, mx);
        const uint32_t mx_lo = (uint32_t)_mm_movemask_epi8(_mm_cmpeq_epi16(bl_lo, mx));
        hi = mx_lo ? (__builtin_ctz(mx_lo) >> 1)
                   : 8 + (__builtin_ctz((uint32_t)_mm_movemask_epi8(_mm_cmpeq_epi16(bl_hi, mx))) >> 1);
#endif
    } else
#endif
    {
        int llo = 1 << 30, lhi = -1;
        for (int i = 0; i < 16; i++) {
            const int l = 77 * p.c[0][i] + 150 * p.c[1][i] + 29 * p.c[2][i];
            if (l < llo) { llo = l; lo = i; }
            if (l > lhi) { lhi = l; hi = i; }
            for (int c = 0; c < 3; c++)
                sum[c] += p.c[c][i];
        }
    }
    const int chi[3] = {p.c[0][hi], p.c[1][hi], p.c[2][hi]}, clo[3] = {p.c[0][lo], p.c[1][lo], p.c[2][lo]};
    uint16_t q0 = to565(chi), q1 = to565(clo);
    if (q0 == q1) {
        out[0] = (uint8_t)q0;
        out[1] = (uint8_t)(q0 >> 8);
        out[2] = (uint8_t)q1;
        out[3] = (uint8_t)(q1 >> 8);
        out[4] = out[5] = out[6] = out[7] = 0;
        return;
    }
    int16_t cnt[16];
    counts(p, q0, q1, cnt, simd);
    /* Least squares for c0, c1 given the counts, in thirds: a pixel is
     * a/3 c0 + b/3 c1 with a its count and b = 3 - a, so A = sum a^2,
     * B = sum b^2, C = sum a b, P = sum a px, Q = sum b px. */
    int s1 = 0, s2 = 0, P[3] = {0, 0, 0};
#if defined(__SSE2__)
    if (simd) {
        const __m128i c_lo = _mm_loadu_si128(reinterpret_cast<const __m128i *>(cnt));
        const __m128i c_hi = _mm_loadu_si128(reinterpret_cast<const __m128i *>(cnt + 8));
        s1 = sum16_u8(_mm_packs_epi16(c_lo, c_hi));
        s2 = sum4_i32(_mm_add_epi32(_mm_madd_epi16(c_lo, c_lo), _mm_madd_epi16(c_hi, c_hi)));
        P[0] = sum4_i32(_mm_add_epi32(_mm_madd_epi16(c_lo, r_lo), _mm_madd_epi16(c_hi, r_hi)));
        P[1] = sum4_i32(_mm_add_epi32(_mm_madd_epi16(c_lo, g_lo), _mm_madd_epi16(c_hi, g_hi)));
        P[2] = sum4_i32(_mm_add_epi32(_mm_madd_epi16(c_lo, b_lo), _mm_madd_epi16(c_hi, b_hi)));
    } else
#endif
    {
        for (int i = 0; i < 16; i++) {
            const int a = cnt[i];
            s1 += a;
            s2 += a * a;
            for (int c = 0; c < 3; c++)
                P[c] += a * p.c[c][i];
        }
    }
    const int A = s2, B = 16 * 9 - 6 * s1 + s2, C = 3 * s1 - s2;
    const int det = A * B - C * C;
    if (det != 0) {
        /* Each endpoint level is num / det; quantised to max levels it is
         * round(num * max / (255 det)), clamped. */
        const double inv = 1.0 / (double)(2 * 255 * det);
        auto q = [det, inv](int num, int max) {
            if (num <= 0)
                return 0;
            const int v = (int)((double)(2 * max * num + 255 * det) * inv + 1e-9);
            return v > max ? max : v;
        };
        int n0[3], n1[3];
        for (int c = 0; c < 3; c++) {
            const int Q = 3 * sum[c] - P[c];
            n0[c] = 3 * (B * P[c] - C * Q);
            n1[c] = 3 * (A * Q - C * P[c]);
        }
        const auto old0 = q0, old1 = q1;
        q0 = (uint16_t)(q(n0[0], 31) << 11 | q(n0[1], 63) << 5 | q(n0[2], 31));
        q1 = (uint16_t)(q(n1[0], 31) << 11 | q(n1[1], 63) << 5 | q(n1[2], 31));
        // The selector thresholds depend only on the two quantized endpoints.
        // Keep the scalar reference independent of this shortcut.
        if (!simd || q0 != old0 || q1 != old1)
            counts(p, q0, q1, cnt, simd);
    }
    out[0] = (uint8_t)q0;
    out[1] = (uint8_t)(q0 >> 8);
    out[2] = (uint8_t)q1;
    out[3] = (uint8_t)(q1 >> 8);
#if defined(__SSE4_1__)
    if (simd) {
        // Four two-bit selectors per byte in little-endian pixel order.
        const __m128i weights = _mm_packus_epi16(_mm_loadu_si128(reinterpret_cast<const __m128i *>(cnt)),
                                                  _mm_loadu_si128(reinterpret_cast<const __m128i *>(cnt + 8)));
        const __m128i selectors = _mm_shuffle_epi8(_mm_set1_epi32(0x00020301), weights);
        const __m128i pairs = _mm_maddubs_epi16(selectors, _mm_set1_epi32(0x40100401));
        const __m128i rows = _mm_hadd_epi16(pairs, pairs);
        const int packed = _mm_cvtsi128_si32(_mm_packus_epi16(rows, rows));
        std::memcpy(out + 4, &packed, 4);
        return;
    }
#endif
    for (int r = 0; r < 4; r++)
        out[4 + r] = (uint8_t)(kSelector[cnt[r * 4]] | kSelector[cnt[r * 4 + 1]] << 2 | kSelector[cnt[r * 4 + 2]] << 4 |
                               kSelector[cnt[r * 4 + 3]] << 6);
}

struct PackScratch {
    PackStats stats;
    std::vector<uint8_t> planes;
    std::vector<int16_t> cu, cv;

    void ensure(uint32_t span_w)
    {
        const size_t need_planes = (size_t)span_w * 4 * 3;
        if (planes.size() < need_planes)
            planes.resize(need_planes);
        const size_t need_chroma = (size_t)span_w / 2 + 1;
        if (cu.size() < need_chroma) {
            cu.resize(need_chroma);
            cv.resize(need_chroma);
        }
    }
};

/* Blocks bx0 .. bx1 - 1 of block rows by0 .. by1 - 1, block (bx, by) at
 * out + ((by - by0) * stride + bx - bx0) * 8. Converts only the horizontal
 * column span [bx0 * 4, bx1 * 4) using reusable scratch. */
template<bool Masked = false>
void pack_rgb(const uint8_t *atlas, uint32_t w, uint32_t h, uint32_t bx0, uint32_t bx1, uint32_t by0, uint32_t by1,
               uint8_t *out, size_t stride, bool simd, PackScratch *scratch, const uint8_t *mask = nullptr)
{
    if (bx0 >= bx1 || by0 >= by1)
        return;
    const uint32_t span_w = (bx1 - bx0) * 4;
    if (!Masked)
        scratch->stats.rgb += (bx1-bx0)*(by1-by0);
    scratch->ensure(span_w);
    const size_t plane = (size_t)span_w * 4;
    uint8_t *planes = scratch->planes.data();
    int16_t *cu = scratch->cu.data(), *cv = scratch->cv.data();
    for (uint32_t by = by0; by < by1; by++) {
        for (uint32_t j = 0; j < 4; j++) {
            uint8_t *r = planes + (size_t)j * span_w;
            rgb_row_span(atlas, w, h, by * 4 + j, bx0 * 2, bx1 * 2, cu, cv, r, r + plane, r + 2 * plane, simd);
        }
        uint32_t bx = bx0;
#if defined(__SSE2__)
        // Four rows of sixteen channel values become four 4x4 blocks.
        // Unaligned loads stay inside the span, including sparse runs.
        if (simd) {
            for (; bx + 4 <= bx1; bx += 4) {
                if (Masked && mask[bx] != 1 && mask[bx+1] != 1 && mask[bx+2] != 1 && mask[bx+3] != 1)
                    continue;
                Block batch[4];
                for (unsigned c = 0; c < 3; ++c) {
                    const auto *row = planes + c * plane + (bx - bx0) * 4;
                    auto load = [&](unsigned j) {
                        return _mm_loadu_si128(reinterpret_cast<const __m128i *>(row + j * span_w));
                    };
                    const __m128i a = load(0), b = load(1), d = load(2), e = load(3);
                    const __m128i ab = _mm_unpacklo_epi32(a, b), de = _mm_unpacklo_epi32(d, e);
                    const __m128i hi = _mm_unpackhi_epi32(a, b), hj = _mm_unpackhi_epi32(d, e);
                    auto put = [&](unsigned k, __m128i v) {
                        _mm_storeu_si128(reinterpret_cast<__m128i *>(batch[k].c[c]), v);
                    };
                    put(0, _mm_unpacklo_epi64(ab, de));
                    put(1, _mm_unpackhi_epi64(ab, de));
                    put(2, _mm_unpacklo_epi64(hi, hj));
                    put(3, _mm_unpackhi_epi64(hi, hj));
                }
                uint8_t *dst = out + ((size_t)(by - by0) * stride + bx - bx0) * 8;
                for (unsigned k = 0; k < 4; ++k)
                    if (!Masked || mask[bx+k] == 1)
                        fit_block(batch[k], dst + k * 8, true);
            }
        }
#endif
        for (; bx < bx1; bx++) {
            if (Masked && mask[bx] != 1)
                continue;
            Block p;
            const size_t xoff = (size_t)(bx - bx0) * 4;
            for (int c = 0; c < 3; c++)
                for (int j = 0; j < 4; j++)
                    std::memcpy(p.c[c] + 4 * j, planes + c * plane + (size_t)j * span_w + xoff, 4);
            fit_block(p, out + ((size_t)(by - by0) * stride + (bx - bx0)) * 8, simd);
        }
    }
}

void chroma_bias(int cb, int cr, int bias[3])
{
    const int u = (cb - 128) * 8, v = (cr - 128) * 8;
    bias[0] = (11485 * v + 32768) >> 16;
    bias[1] = (-2819 * u - 5850 * v + 32768) >> 16;
    bias[2] = (14516 * u + 32768) >> 16;
}

#if defined(__SSE4_1__)
// Four adjacent blocks share nine chroma columns, including the right
// neighbour for odd pixels. Check both planes and the vertical filter halo.
bool constant_chroma(const uint8_t *a, unsigned w, unsigned h, unsigned x, unsigned y)
{
    const unsigned last = std::min(h / 2 - 1, y + 2);
    const unsigned extra = x + 8 < w / 2;
    for (unsigned c : {0u, w / 2}) {
        const uint8_t *row = a + (size_t)(h + (y ? y - 1 : 0)) * w + c + x;
        const uint64_t value = *row * 0x0101010101010101ULL;
        for (unsigned j = y ? y - 1 : 0; ; ++j) {
            uint64_t v;
            std::memcpy(&v, row, 8);
            if (v != value || row[7 + extra] != uint8_t(value))
                return false;
            if (j == last)
                break;
            row += w;
        }
    }
    return true;
}

void fit_luma(const uint8_t *a, unsigned w, unsigned h, unsigned x, unsigned y,
              uint8_t *out, PackStats &stats)
{
    const auto *uv = a + (size_t)(h + y / 2) * w + x / 2;
    int bias[3];
    chroma_bias(uv[0], uv[w / 2], bias);
    auto rgb = [&](int l) {
        const int c[] = {clamp_int(l + bias[0]), clamp_int(l + bias[1]), clamp_int(l + bias[2])};
        return to565(c);
    };
    const auto *p = a + (size_t)y * w + x;
    auto row = [&](unsigned i) { return _mm_loadu_si128(reinterpret_cast<const __m128i *>(p + i * w)); };
    const auto r0 = row(0), r1 = row(1), r2 = row(2), r3 = row(3);
    const auto ab = _mm_unpacklo_epi32(r0, r1), cd = _mm_unpacklo_epi32(r2, r3);
    const auto ef = _mm_unpackhi_epi32(r0, r1), gh = _mm_unpackhi_epi32(r2, r3);
    const __m128i blocks[] = {_mm_unpacklo_epi64(ab, cd), _mm_unpackhi_epi64(ab, cd),
                              _mm_unpacklo_epi64(ef, gh), _mm_unpackhi_epi64(ef, gh)};
    for (auto l : blocks) {
        const int first = _mm_cvtsi128_si32(l) & 255;
        const auto eq = _mm_cmpeq_epi8(l, _mm_set1_epi8(first));
        const unsigned different = 65535 ^ _mm_movemask_epi8(eq);
        if (!different) {
            const uint64_t pair = uint64_t(rgb(first)) * 65537;
            std::memcpy(out, &pair, 8);
            ++stats.flat;
        } else {
            const auto pick = _mm_set1_epi8(__builtin_ctz(different));
            const int second = _mm_cvtsi128_si32(_mm_shuffle_epi8(l, pick)) & 255;
            const auto other = _mm_cmpeq_epi8(l, _mm_set1_epi8(second));
            if (std::abs(first - second) >= 48 && unsigned(_mm_movemask_epi8(other)) == different) {
                const int hi = std::max(first, second), lo = std::min(first, second);
                const uint16_t c0 = rgb(hi), c1 = rgb(lo);
                int high[3], low[3];
                expand565(c0, high);
                expand565(c1, low);
                int dd = 0;
                for (int i = 0; i < 3; ++i)
                    dd += (high[i] - low[i]) * (high[i] - low[i]);
                // RGB565 rounding moves an endpoint by at most 6 RGB units.
                // Beyond 6 times that distance both selectors are endpoints
                // and the least-squares refit returns those same two colours.
                if (dd > 36 * 36) {
                    const auto bits = _mm_and_si128(first == lo ? eq : other, _mm_set1_epi8(1));
                    const auto pairs = _mm_maddubs_epi16(bits, _mm_set1_epi32(0x40100401));
                    const auto rows = _mm_hadd_epi16(pairs, pairs);
                    const uint32_t codes = _mm_cvtsi128_si32(_mm_packus_epi16(rows, rows));
                    const uint64_t packed = c0 | (uint64_t(c1) << 16) | (uint64_t(codes) << 32);
                    std::memcpy(out, &packed, 8);
                    ++stats.two;
                    out += 8;
                    continue;
                }
            }
            // One translation per channel, including saturating highlights.
            // Keep the exact refit for gradients and low-contrast lettering.
            Block b;
            for (int i = 0; i < 3; ++i) {
                const auto delta = _mm_set1_epi8(std::abs(bias[i]));
                const auto channel = bias[i] < 0 ? _mm_subs_epu8(l, delta) : _mm_adds_epu8(l, delta);
                _mm_storeu_si128(reinterpret_cast<__m128i *>(b.c[i]), channel);
            }
            fit_block(b, out, true);
            ++stats.luma;
        }
        out += 8;
    }
}
#endif

void pack_part(const uint8_t *a, uint32_t w, uint32_t h, uint32_t x0, uint32_t x1, uint32_t y0, uint32_t y1,
               uint8_t *out, size_t stride, bool simd, PackScratch *scratch)
{
#if defined(__SSE4_1__)
    if (simd)
        scratch->stats.tail += ((x1 - x0) % 4) * (y1 - y0);
    if (simd && x1 - x0 >= 4) {
        for (unsigned y = y0; y < y1; ++y) {
            unsigned start = x0;
            for (unsigned x = x0; x + 4 <= x1; x += 4) {
                if (!constant_chroma(a, w, h, 2 * x, 2 * y))
                    continue;
                if (x > start)
                    pack_rgb(a, w, h, start, x, y, y + 1, out + (start - x0) * 8, stride, true, scratch);
                fit_luma(a, w, h, 4 * x, 4 * y, out + (x - x0) * 8, scratch->stats);
                start = x + 4;
            }
            if (start < x1)
                pack_rgb(a, w, h, start, x1, y, y + 1, out + (start - x0) * 8, stride, true, scratch);
            if (y + 1 < y1)
                out += stride * 8;
        }
        return;
    }
#endif
    pack_rgb(a, w, h, x0, x1, y0, y1, out, stride, simd, scratch);
}

/* Block rows by0 .. by1 - 1. */
void pack_rows(const uint8_t *atlas, uint32_t w, uint32_t h, uint32_t by0, uint32_t by1, uint8_t *out, bool simd,
               PackScratch *scratch, const uint8_t *mask = nullptr, bool batch = false)
{
    const uint32_t bw = w / 4;
    if (mask) {
        for (uint32_t y = by0; y < by1; ++y) {
            const size_t offset = (size_t)y * bw;
            const uint8_t *row = mask + offset;
            // Convert one contiguous span for a dense, fragmented row. Only
            // fit marked blocks, leaving copied blocks and GPU ranges intact.
            if (batch && bw >= 32) {
                const unsigned count = std::count(row, row+bw, uint8_t(1));
                if (!count)
                    continue;
                if (count * 3 >= bw && count < bw) {
                    ++scratch->stats.batched;
                    scratch->stats.rgb += count;
                    pack_rgb<true>(atlas, w, h, 0, bw, y, y+1, out + offset*8, bw, simd, scratch, row);
                    continue;
                }
            }
            for (uint32_t x = 0; x < bw;) {
                while (x < bw && row[x] != 1)
                    ++x;
                const uint32_t start = x;
                while (x < bw && row[x] == 1)
                    ++x;
                if (start < x)
                    pack_part(atlas, w, h, start, x, y, y + 1, out + (offset + start) * 8, bw, simd, scratch);
            }
        }
        return;
    }
    pack_part(atlas, w, h, 0, bw, by0, by1, out + (size_t)by0 * bw * 8, bw, simd, scratch);
}

/* Persistent worker pool for multi-threaded pack_blocks(): lazily grows up to
 * the requested helper count and joins cleanly at process exit. */
class PackPool {
public:
    ~PackPool()
    {
        {
            std::lock_guard<std::mutex> lock(mu_);
            stop_ = true;
        }
        cv_work_.notify_all();
        for (std::thread &t : workers_)
            if (t.joinable())
                t.join();
    }

    void run(const uint8_t *atlas, uint32_t w, uint32_t h, uint8_t *out, uint32_t n,
             const uint8_t *mask, PackStats *stats, bool batch)
    {
        std::lock_guard<std::mutex> call_lock(call_mu_);
        caller_scratch_.stats = {};
        const uint32_t want = n - 1;
        if (workers_.size() < want) {
            try {
                while (workers_.size() < want) {
                    const uint32_t idx = (uint32_t)workers_.size();
                    workers_.emplace_back([this, idx] { worker(idx); });
                }
            } catch (const std::system_error &) {
                /* No thread to spare: pack with the workers already running. */
            }
        }
        const uint32_t active_workers = std::min<uint32_t>(want, (uint32_t)workers_.size());
        const uint32_t parts = active_workers + 1;
        const uint32_t rows = h / 4;
        if (active_workers == 0) {
            pack_rows(atlas, w, h, 0, rows, out, true, &caller_scratch_, mask, batch);
            if (stats)
                stats->add(caller_scratch_.stats);
            return;
        }
        std::vector<uint32_t> bounds(parts + 1);
        for (uint32_t t = 0; t <= parts; ++t)
            bounds[t] = rows * t / parts;
        if (mask) {
            const uint32_t bw = w / 4;
            std::vector<uint32_t> prefix(rows + 1);
            for (uint32_t y = 0; y < rows; ++y)
                prefix[y + 1] = prefix[y] + (uint32_t)std::count(mask + (size_t)y * bw,
                                                                 mask + (size_t)(y + 1) * bw, uint8_t(1));
            const uint32_t marked = prefix.back();
            if (marked >= parts) {
                for (uint32_t t = 1; t < parts; ++t) {
                    const uint32_t target = (marked * t + parts - 1) / parts;
                    uint32_t y = (uint32_t)(std::lower_bound(prefix.begin(), prefix.end(), target) - prefix.begin());
                    y = std::max(y, bounds[t - 1] + 1);
                    bounds[t] = std::min(y, rows - (parts - t));
                }
            }
        }
        {
            std::lock_guard<std::mutex> lock(mu_);
            totals_ = {};
            collect_ = stats != nullptr;
            atlas_ = atlas;
            mask_ = mask;
            batch_ = batch;
            w_ = w;
            h_ = h;
            out_ = out;
            bounds_ = std::move(bounds);
            active_workers_ = active_workers;
            remaining_ = active_workers;
            gen_++;
        }
        cv_work_.notify_all();
        pack_rows(atlas, w, h, bounds_[0], bounds_[1], out, true, &caller_scratch_, mask, batch);
        std::unique_lock<std::mutex> lock(mu_);
        cv_done_.wait(lock, [this] { return remaining_ == 0; });
        if (stats) {
            stats->add(totals_);
            stats->add(caller_scratch_.stats);
        }
    }

private:
    void worker(uint32_t idx)
    {
        PackScratch scratch;
        uint64_t seen = 0;
        for (;;) {
            const uint8_t *atlas = nullptr, *mask = nullptr;
            uint8_t *out = nullptr;
            uint32_t w = 0, h = 0, by0 = 0, by1 = 0;
            bool run_slice = false, batch = false;
            {
                std::unique_lock<std::mutex> lock(mu_);
                cv_work_.wait(lock, [this, seen] { return stop_ || gen_ != seen; });
                if (stop_)
                    return;
                seen = gen_;
                if (idx < active_workers_) {
                    run_slice = true;
                    atlas = atlas_;
                    mask = mask_;
                    batch = batch_;
                    w = w_;
                    h = h_;
                    out = out_;
                    const uint32_t t = idx + 1;
                    by0 = bounds_[t];
                    by1 = bounds_[t + 1];
                }
            }
            if (run_slice) {
                scratch.stats = {};
                pack_rows(atlas, w, h, by0, by1, out, true, &scratch, mask, batch);
                std::lock_guard<std::mutex> lock(mu_);
                if (collect_)
                    totals_.add(scratch.stats);
                if (--remaining_ == 0)
                    cv_done_.notify_one();
            }
        }
    }

    std::mutex call_mu_;
    std::mutex mu_;
    std::condition_variable cv_work_;
    std::condition_variable cv_done_;
    std::vector<std::thread> workers_;
    std::vector<uint32_t> bounds_;
    PackScratch caller_scratch_;
    PackStats totals_;
    bool collect_ = false, batch_ = false;
    const uint8_t *atlas_ = nullptr, *mask_ = nullptr;
    uint8_t *out_ = nullptr;
    uint32_t w_ = 0, h_ = 0, active_workers_ = 0, remaining_ = 0;
    uint64_t gen_ = 0;
    bool stop_ = false;
};

PackPool &pack_pool()
{
    static PackPool p;
    return p;
}

PackScratch &local_scratch()
{
    static thread_local PackScratch s;
    return s;
}

}  // namespace

void atlas_to_rgb(const uint8_t *atlas, uint32_t w, uint32_t h, uint8_t *out)
{
    to_rgb(atlas, w, h, out, true);
}

void atlas_rgb_span(const uint8_t *atlas, uint32_t w, uint32_t h, uint32_t y, uint32_t x0, uint32_t x1, uint8_t *r,
                    uint8_t *g, uint8_t *b)
{
    if (x0 >= x1)
        return;
    PackScratch &s = local_scratch();
    s.ensure(x1 - x0);
    rgb_row_span(atlas, w, h, y, x0 / 2, x1 / 2, s.cu.data(), s.cv.data(), r, g, b, true);
}

void atlas_to_rgb_scalar(const uint8_t *atlas, uint32_t w, uint32_t h, uint8_t *out)
{
    to_rgb(atlas, w, h, out, false);
}

void pack_blocks_scalar(const uint8_t *atlas, uint32_t w, uint32_t h, uint8_t *out)
{
    pack_rows(atlas, w, h, 0, h / 4, out, false, &local_scratch());
}

void pack_blocks(const uint8_t *atlas, uint32_t w, uint32_t h, uint8_t *out, unsigned threads, PackStats *stats)
{
    pack_marked(atlas, w, h, nullptr, out, threads, stats);
}

void pack_marked(const uint8_t *atlas, uint32_t w, uint32_t h, const uint8_t *mask,
                 uint8_t *out, unsigned threads, PackStats *stats, bool batch)
{
    const unsigned n = std::min(threads, h / 4);
    if (n <= 1) {
        auto &scratch = local_scratch();
        scratch.stats = {};
        pack_rows(atlas, w, h, 0, h / 4, out, true, &scratch, mask, batch);
        if (stats)
            stats->add(scratch.stats);
    } else {
        pack_pool().run(atlas, w, h, out, n, mask, stats, batch);
    }
}

void pack_block_rect(const uint8_t *atlas, uint32_t w, uint32_t h, uint32_t bx0, uint32_t by0, uint32_t bx1,
                     uint32_t by1, uint8_t *out, PackStats *stats)
{
    auto &scratch = local_scratch();
    scratch.stats = {};
    pack_part(atlas, w, h, bx0, bx1, by0, by1, out, bx1 - bx0, true, &scratch);
    if (stats)
        stats->add(scratch.stats);
}

bool block_differs(const uint8_t *a, const uint8_t *b, uint32_t w, uint32_t h, uint32_t bx, uint32_t by)
{
    for (uint32_t y = 4 * by; y < 4 * by + 4; y++) {
        uint32_t va, vb;
        const size_t off = (size_t)y * w + 4 * bx;
        std::memcpy(&va, a + off, 4);
        std::memcpy(&vb, b + off, 4);
        if (va != vb)
            return true;
    }
    /* rgb_row's chroma: columns 2 bx to 2 bx + 2, rows 2 by - 1 to 2 by + 2,
     * each held inside its plane */
    const uint32_t cw = w / 2, ch = h / 2;
    const uint32_t c0 = 2 * bx, c1 = std::min(2 * bx + 2, cw - 1), r0 = by ? 2 * by - 1 : 0, r1 = std::min(2 * by + 2, ch - 1);
    const size_t n = c1 - c0 + 1;
    for (uint32_t r = r0; r <= r1; r++) {
        const size_t u = (size_t)(h + r) * w + c0, v = u + cw;
        uint16_t ua, ub, va, vb;
        std::memcpy(&ua, a + u, 2);
        std::memcpy(&ub, b + u, 2);
        std::memcpy(&va, a + v, 2);
        std::memcpy(&vb, b + v, 2);
        if (ua != ub || va != vb || (n == 3 && (a[u + 2] != b[u + 2] || a[v + 2] != b[v + 2])))
            return true;
    }
    return false;
}

void block_rgb(const uint8_t *packed, uint32_t w, uint32_t x, uint32_t y, uint8_t rgb[3])
{
    const uint8_t *b = packed + ((size_t)(y / 4) * (w / 4) + x / 4) * 8;
    const uint16_t q0 = (uint16_t)(b[0] | b[1] << 8), q1 = (uint16_t)(b[2] | b[3] << 8);
    double c0[3] = {(q0 >> 11) / 31.0, ((q0 >> 5) & 63) / 63.0, (q0 & 31) / 31.0};
    double c1[3] = {(q1 >> 11) / 31.0, ((q1 >> 5) & 63) / 63.0, (q1 & 31) / 31.0};
    const int s = (b[4 + y % 4] >> (2 * (x % 4))) & 3;
    for (int c = 0; c < 3; c++) {
        const double v = s == 0 ? c0[c] : s == 1 ? c1[c] : s == 2 ? (2 * c0[c] + c1[c]) / 3 : (c0[c] + 2 * c1[c]) / 3;
        rgb[c] = clamp_level(v * 255.0);
    }
}

namespace {
void block_rgbf(const uint8_t *packed, uint32_t w, uint32_t x, uint32_t y, double out[3])
{
    const uint8_t *b = packed + ((size_t)(y / 4) * (w / 4) + x / 4) * 8;
    const uint16_t q0 = (uint16_t)(b[0] | b[1] << 8), q1 = (uint16_t)(b[2] | b[3] << 8);
    const double c0[3] = {(q0 >> 11) / 31.0, ((q0 >> 5) & 63) / 63.0, (q0 & 31) / 31.0};
    const double c1[3] = {(q1 >> 11) / 31.0, ((q1 >> 5) & 63) / 63.0, (q1 & 31) / 31.0};
    const int s = (b[4 + y % 4] >> (2 * (x % 4))) & 3;
    for (int c = 0; c < 3; c++)
        out[c] = s == 0 ? c0[c] : s == 1 ? c1[c] : s == 2 ? (2 * c0[c] + c1[c]) / 3 : (c0[c] + 2 * c1[c]) / 3;
}
}  // namespace

void block_rgb_sharp(const uint8_t *packed, uint32_t w, uint32_t h, uint32_t x, uint32_t y, uint8_t rgb[3])
{
    double c[3], a[3], b[3], d[3], f[3];
    block_rgbf(packed, w, x, y, c);
    block_rgbf(packed, w, x, y ? y - 1 : 0, a);
    block_rgbf(packed, w, x ? x - 1 : 0, y, b);
    block_rgbf(packed, w, x + 1 < w ? x + 1 : w - 1, y, d);
    block_rgbf(packed, w, x, y + 1 < h ? y + 1 : h - 1, f);
    for (int k = 0; k < 3; k++) {
        const double mn = std::min({a[k], b[k], c[k], d[k], f[k]}), mx = std::max({a[k], b[k], c[k], d[k], f[k]});
        const double amp = std::sqrt(std::min(1.0, std::max(0.0, std::min(mn, 1.0 - mx) / std::max(mx, 0.00001))));
        const double wt = amp * (-1.0 / 6.2);
        const double v = (wt * (a[k] + b[k] + d[k] + f[k]) + c[k]) / (1.0 + 4.0 * wt);
        rgb[k] = clamp_level(std::min(1.0, std::max(0.0, v)) * 255.0);
    }
}

void RegionStats::sample(const uint8_t *packed, unsigned w, unsigned h, unsigned bx, unsigned by)
{
    // Grow the aligned square around the anchor. Each new ring only needs
    // blocks outside the previous square. Equal blocks have the same range.
    const unsigned bw = w / 4, bh = h / 4;
    const auto *anchor = packed + (size_t(by) * bw + bx) * 8;
    uint8_t lo[3] = {255, 255, 255}, hi[3] = {};
    int spread = 0;
    bool repeat = true;
    unsigned side = 1;
    for (auto &size : sizes) {
        const unsigned x0 = bx / side * side, y0 = by / side * side;
        if (x0 + side > bw || y0 + side > bh)
            break;
        for (unsigned y = y0; y < y0 + side; ++y) {
            for (unsigned x = x0; x < x0 + side; ++x) {
                if (side > 1 && (x ^ bx) < side / 2 && (y ^ by) < side / 2)
                    continue;
                const auto *block = packed + (size_t(y) * bw + x) * 8;
                if (block != anchor) {
                    if (!std::memcmp(block, anchor, 8))
                        continue;
                    repeat = false;
                }
                // A selector always decodes to the same RGB triple in this block.
                unsigned seen = 0;
                for (unsigned i = 0; i < 16 && spread <= 8; ++i) {
                    const unsigned sel = (block[4 + i / 4] >> (2 * (i % 4))) & 3;
                    if (seen & (1u << sel))
                        continue;
                    seen |= 1u << sel;
                    uint8_t rgb[3];
                    block_rgb(block, 4, i % 4, i / 4, rgb);
                    for (int c = 0; c < 3; ++c) {
                        lo[c] = std::min(lo[c], rgb[c]);
                        hi[c] = std::max(hi[c], rgb[c]);
                        spread = std::max(spread, hi[c] - lo[c]);
                    }
                }
            }
        }
        ++size.samples;
        size.flat += spread == 0;
        size.within2 += spread <= 2;
        size.within4 += spread <= 4;
        size.within8 += spread <= 8;
        size.repeat += side > 1 && repeat;
        side *= 2;
    }
}

void ChromaStats::sample(const uint8_t *atlas, unsigned w, unsigned h, unsigned bx, unsigned by,
                         const uint8_t *packed, const uint8_t *previous)
{
    // Compare decoded channels before sharpening, including selector changes.
    auto peak_error = [&](const uint8_t *other, uint64_t &sum) {
        int peak = 0;
        for (unsigned i = 0; i < 16; ++i) {
            uint8_t a[3], b[3];
            block_rgb(packed, 4, i % 4, i / 4, a);
            block_rgb(other, 4, i % 4, i / 4, b);
            for (int c = 0; c < 3; ++c) {
                const int d = std::abs(a[c] - b[c]);
                sum += d;
                peak = std::max(peak, d);
            }
        }
        return peak;
    };
    ++sampled;
    if (!std::memcmp(packed, previous, 8)) {
        ++same;
    } else {
        uint64_t ignored = 0;
        const int peak = peak_error(previous, ignored);
        near2 += peak <= 2;
        near4 += peak <= 4;
    }

    // Include every tap of the chroma filter, clamped at picture edges.
    int mid[2], spread = 0;
    for (unsigned plane = 0; plane < 2; ++plane) {
        int lo = 255, hi = 0;
        for (unsigned y = by ? 2 * by - 1 : 0; y <= std::min(2 * by + 2, h / 2 - 1); ++y) {
            const auto *row = atlas + size_t(h + y) * w + plane * (w / 2);
            for (unsigned x = 2 * bx; x <= std::min(2 * bx + 2, w / 2 - 1); ++x) {
                lo = std::min(lo, int(row[x]));
                hi = std::max(hi, int(row[x]));
            }
        }
        mid[plane] = (lo + hi + 1) / 2;
        spread = std::max(spread, hi - lo);
    }
    if (spread > 8)
        return;
    auto &bin = bins[spread <= 2 ? spread : spread <= 4 ? 3 : 4];
    ++bin.count;
    int bias[3];
    chroma_bias(mid[0], mid[1], bias);
    Block block;
    for (unsigned i = 0; i < 16; ++i) {
        const int l = atlas[size_t(4 * by + i / 4) * w + 4 * bx + i % 4];
        for (int c = 0; c < 3; ++c)
            block.c[c][i] = clamp_int(l + bias[c]);
    }
    uint8_t candidate[8];
    fit_block(block, candidate, true);
    if (!std::memcmp(packed, candidate, 8))
        ++bin.identical;
    else
        bin.over8 += peak_error(candidate, bin.abs_error) > 8;
}

}  // namespace crk
