/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Robert Nisipeanu */
#include "block_pack.h"

#ifndef CR_MAP_DETAIL
#define CR_MAP_DETAIL 0
#endif

#if CR_MAP_DETAIL < 0 || CR_MAP_DETAIL > 3
#error "CR_MAP_DETAIL must be 0, 1, 2 or 3"
#endif
#include "thread_name.h"
#include "helper_timing.h"

#include <time.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <memory>
#include <system_error>
#include <thread>

#if defined(__SSE4_1__)
#include <smmintrin.h>
#if defined(__SSE4_2__)
#include <nmmintrin.h>
#endif
#elif defined(__SSE2__)
#include <emmintrin.h>
#endif

namespace crk {

#if CR_MAP_TEMPORAL
#define CR_MAP_TEMPORAL_GLSL "#define CR_MAP_TEMPORAL 1\n"
#else
#define CR_MAP_TEMPORAL_GLSL "#define CR_MAP_TEMPORAL 0\n"
#endif

/* Pixel p = floor(v_uv * u_size), as the atlas shader places it (row 0 at
 * the top). Four rows of blocks share one row of two indices per texel.
 * Divide at the centre of an index so an approximate reciprocal cannot
 * round an exact row boundary down to the previous row. */
const char *const kMapLookup = CR_MAP_TEMPORAL_GLSL R"(
uniform float u_indexed;
#if CR_MAP_TEMPORAL
vec4 map_bytes(float at) {
    float texel = floor(at * 0.25);
    float y = floor((texel + 0.5) / 960.0);
    return texture2D(u_image, (vec2(texel - y * 960.0, y) + 0.5) / vec2(960.0, 180.0));
}
float map_byte(float at) {
    vec4 value = map_bytes(at);
    float texel = floor(at * 0.25);
    float lane = at - texel * 4.0;
    return byte_of(lane < 0.5 ? value.r : lane < 1.5 ? value.g : lane < 2.5 ? value.b : value.a);
}
float map_u16(float at) {
    vec4 value = map_bytes(at);
    return mod(at, 4.0) < 1.0 ? byte_of(value.r) + 256.0 * byte_of(value.g)
                              : byte_of(value.b) + 256.0 * byte_of(value.a);
}
float temporal_record(vec2 blk) {
    float n = blk.y * 480.0 + blk.x;
    float code = map_byte(11520.0 + n);
    if (code < 192.0)
        return map_u16(10800.0 + 2.0 * code);
    vec4 base = map_bytes(4.0 * floor(n / 32.0));
    float first = byte_of(base.r) + 256.0 * byte_of(base.g);
    if (code < 224.0)
        return first + code - 192.0;
    float tail = byte_of(base.b) + 256.0 * byte_of(base.a);
    return map_u16(97920.0 + 2.0 * (tail + code - 224.0));
}
vec2 temporal_texel(float id, float row) {
    float y = floor((id + 0.5) / 960.0);
    return vec2(id - y * 960.0, row + y);
}
#endif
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
vec4 map_texels(vec2 blk) {
#if CR_MAP_TEMPORAL
    if (u_indexed > 3.5) {
        float record = temporal_record(blk);
        vec4 ids = map_bytes((58.0 * 960.0 + record) * 4.0);
        float endpoint = byte_of(ids.r) + 256.0 * byte_of(ids.g);
        float pattern = byte_of(ids.b) + 256.0 * byte_of(ids.a);
        return vec4(temporal_texel(endpoint, 110.0), temporal_texel(pattern, 128.0));
    }
#endif
    vec2 mapped = map_block(blk);
    vec2 endpoint = vec2(2.0 * mapped.x, mapped.y);
    return vec4(endpoint, endpoint + vec2(1.0, 0.0));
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
// Direct video keeps its original adjacent fetches. Only indexed maps
// can place the endpoints and the selector pattern in separate tables.
static const char *const kDirectRead = R"(    float ty = (blk.y + 0.5) * inv_tex.y;
    vec4 e = texture2D(u_image, vec2((blk.x * 2.0 + 0.5) * inv_tex.x, ty));
    vec4 s = texture2D(u_image, vec2((blk.x * 2.0 + 1.5) * inv_tex.x, ty));
)";
static const char *const kMapRead = R"(    vec4 texels = map_texels(blk);
    vec4 e = texture2D(u_image, (texels.xy + 0.5) * inv_tex);
    vec4 s = texture2D(u_image, (texels.zw + 0.5) * inv_tex);
)";
static const char *const kBlockColor = R"(    vec3 c0 = rgb565(byte_of(e.r), byte_of(e.g));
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
static const char *const kSharpStart = R"(
struct Block {
    vec3 a;
    vec3 b;
    vec4 selectors;
};
Block readBlock(vec2 blk) {
    vec2 inv_tex = vec2(2.0, 4.0) / u_size;
)";
static const char *const kSharpDirectRead = R"(#ifdef MAP_INDEX
    blk = map_block(blk);
#endif
    float ty = (blk.y + 0.5) * inv_tex.y;
    vec4 e = texture2D(u_image, vec2((blk.x * 2.0 + 0.5) * inv_tex.x, ty));
    vec4 selectors = texture2D(u_image, vec2((blk.x * 2.0 + 1.5) * inv_tex.x, ty));
)";
static const char *const kSharpBody = R"(    vec3 c0 = rgb565(byte_of(e.r), byte_of(e.g));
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
static const std::string direct = std::string(kBlockHeader) + kBlockCoords + kDirectRead + kBlockColor;
const char *const kBlockFragmentShader = direct.c_str();

static const std::string sharp = std::string(kBlockHeader) + kSharpStart + kSharpDirectRead + kSharpBody;
const char *const kBlockSharpFragmentShader = sharp.c_str();

std::string map_block_shader(bool sharpen)
{
    if (sharpen)
        return std::string(kBlockHeader) + kMapLookup + kSharpStart + kMapRead +
               "    vec4 selectors = s;\n" + kSharpBody;
    return std::string(kBlockHeader) + kMapLookup + kBlockCoords + kMapRead + kBlockColor;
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
    const std::string decode = std::string("#version 300 es\n") + CR_MAP_TEMPORAL_GLSL + R"(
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
#if CR_MAP_TEMPORAL
    if (u_indexed > 3.5) {
        int n = b.y * 480 + b.x;
        int code_at = 11520 + n;
        uvec4 code_texel = bytesAt(ivec2((code_at >> 2) % 960, (code_at >> 2) / 960));
        int code = int(code_texel[code_at & 3]);
        int pointer_at;
        if (code < 192) {
            pointer_at = 10800 + 2 * code;
        } else {
            int base_texel_index = n >> 5;
            uvec4 base = bytesAt(ivec2(base_texel_index % 960, base_texel_index / 960));
            int first = int(base.x | (base.y << 8u));
            if (code < 224)
                pointer_at = -1 - (first + code - 192);
            else {
                int tail = int(base.z | (base.w << 8u));
                pointer_at = 97920 + 2 * (tail + code - 224);
            }
        }
        int record;
        if (pointer_at < 0) {
            record = -1 - pointer_at;
        } else {
            uvec4 pointer_texel = bytesAt(ivec2((pointer_at >> 2) % 960, (pointer_at >> 2) / 960));
            int lane = pointer_at & 3;
            record = int(pointer_texel[lane] | (pointer_texel[lane + 1] << 8u));
        }
        uvec4 ids = bytesAt(ivec2(record % 960, 58 + record / 960));
        int endpoint = int(ids.x | (ids.y << 8u));
        int pattern = int(ids.z | (ids.w << 8u));
        uvec4 e = bytesAt(ivec2(endpoint % 960, 110 + endpoint / 960));
        uvec4 s = bytesAt(ivec2(pattern % 960, 128 + pattern / 960));
        return Block(rgb565(e.x | (e.y << 8u)), rgb565(e.z | (e.w << 8u)),
                     s.x | (s.y << 8u) | (s.z << 16u) | (s.w << 24u));
    }
#endif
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
        return decode + "const bool allowFlat = true;\n" + start + "    colour = vec4(c, u_opacity);\n}";
    // Fetch neighbours only when crossing a block boundary.
    return decode + R"(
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
    uint8_t strong_chroma[256], weak_chroma[256];
    uint16_t red[768], green[768], blue[768];
    int16_t red_bias[256], blue_bias[256];
    int32_t green_u_bias[256], green_v_bias[256];
    Tables()
    {
        for (int v = 0; v < 256; v++) {
            // Charge coarse colour error in proportion to saturation.
            // Compare with the price of a finer dictionary entry once,
            // outside the hot loop. Both grids resolve ties toward neutral.
            const int saturation = std::abs(v - 128);
            auto select = [v, saturation](int coarse, int max_error) {
                const int colour_loss = std::abs(v - coarse) * saturation;
                const int fine_price = 24 * max_error;
                return colour_loss > fine_price ? v : coarse;
            };
            // On the four-level input grid, steps of 6 and 8 lose at
            // most 2 and 4 levels respectively.
            strong_chroma[v] = select(2 + 6 * ((v + 1 - (v > 128)) / 6), 2);
            // Trial 3 preserves the finer chroma grid on weak contours.
            weak_chroma[v] = CR_MAP_DETAIL == 3 ? select((v + 2 - (v > 128)) & ~3, 2)
                                                : select((v + 4 - (v > 128)) & ~7, 4);
            const int component = (v - 128) * 8;
            red_bias[v] = (11485 * component + 32768) >> 16;
            green_u_bias[v] = -2819 * component;
            green_v_bias[v] = -5850 * component;
            blue_bias[v] = (14516 * component + 32768) >> 16;
            to5[v] = (uint8_t)((v * 62 + 255) / 510);
            to6[v] = (uint8_t)((v * 126 + 255) / 510);
        }
        // Motion endpoints can round up to 256. All three biases are
        // in [-227, 227]. Fold clamping and RGB565 placement into a load.
        for (int i = 0; i < 768; ++i) {
            const int v = clamp_int(i - 256);
            red[i] = to5[v] << 11;
            green[i] = to6[v] << 5;
            blue[i] = to5[v];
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
static_assert(sizeof(Block) == 48, "cache key is the exact RGB block");

uint64_t block_hash(const uint8_t rgb[48])
{
#if defined(__SSE4_2__) && defined(__x86_64__)
    uint64_t h = 0x7a6d38e5U;
    for (unsigned i = 0; i < 6; ++i) {
        uint64_t word;
        std::memcpy(&word, rgb + i * 8, 8);
        h = _mm_crc32_u64(h, word);
    }
    return h;
#else
    uint64_t h = 0x9e3779b97f4a7c15ULL;
    for (unsigned i = 0; i < 6; ++i) {
        uint64_t word;
        std::memcpy(&word, rgb + i * 8, 8);
        h ^= word + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
    }
    h ^= h >> 33;
    h *= 0xff51afd7ed558ccdULL;
    h ^= h >> 33;
    return h;
#endif
}

/* Each pixel's place along c1 -> c0 as the number of thresholds it passes,
 * 1/6, 1/2 and 5/6 of the way (all 3 when c0 = c1). The count is also the
 * pixel's weight of c0 in thirds for the refit, and its selector is
 * kSelector[count]: c1, (c0 + 2 c1) / 3, (2 c0 + c1) / 3 or c0. */
const uint8_t kSelector[4] = {1, 3, 2, 0};

static double inverse_fit_denominator(int det)
{
    // det = 9 * (16 * sum(a^2) - sum(a)^2). Sixteen values in [0,3]
    // have variance at most 9/4, so this index never exceeds 576.
    struct Table {
        double values[577]{};
        Table()
        {
            for (unsigned i = 1; i < 577; ++i)
                values[i] = 1.0 / (4590.0 * i);
        }
    };
    static const Table table;
    return table.values[det / 9];
}

#if defined(__SSE2__)
/* Selector counts from channels already unpacked by fit_block. The initial
 * endpoint fit and the optional refit use the same pixels. Reusing these six
 * registers avoids loading and widening all 48 channel bytes a second time. */
inline void counts_simd(uint16_t q0, uint16_t q1, int16_t cnt[16],
                 __m128i r_lo, __m128i r_hi, __m128i g_lo, __m128i g_hi,
                 __m128i b_lo, __m128i b_hi, int *s1 = nullptr, int *s2 = nullptr,
                 int *P = nullptr)
{
    int e0[3], e1[3];
    expand565(q0, e0);
    expand565(q1, e1);
    const int d0 = e0[0] - e1[0], d1 = e0[1] - e1[1], d2 = e0[2] - e1[2];
    const int dd = d0 * d0 + d1 * d1 + d2 * d2;
    if (dd <= 0) {
        std::fill(cnt, cnt + 16, (int16_t)3);
        if (s1) {
            *s1 = 48;
            *s2 = 144;
            P[0] = P[1] = P[2] = 0;
            const __m128i three = _mm_set1_epi16(3);
            const __m128i channels[] = {r_lo, r_hi, g_lo, g_hi, b_lo, b_hi};
            for (int c = 0; c < 3; ++c) {
                __m128i v = _mm_add_epi32(_mm_madd_epi16(channels[2*c], three),
                                           _mm_madd_epi16(channels[2*c+1], three));
                v = _mm_add_epi32(v, _mm_srli_si128(v, 8));
                v = _mm_add_epi32(v, _mm_srli_si128(v, 4));
                P[c] = _mm_cvtsi128_si32(v);
            }
        }
        return;
    }
    const int k = e1[0] * d0 + e1[1] * d1 + e1[2] * d2;
    const __m128i zero = _mm_setzero_si128();
    const __m128i drg = _mm_set1_epi32((int)((uint32_t)(d0 & 0xffff) | (uint32_t)d1 << 16));
    const __m128i db = _mm_set1_epi32(d2 & 0xffff);
    const int sixth = dd / 6;
    // Compare the raw pixel dot product with thresholds translated by k.
    // This is algebraically identical to subtracting k from every pixel,
    // and removes four vector subtractions from each selector pass.
    const __m128i t1 = _mm_set1_epi32(k + sixth), t2 = _mm_set1_epi32(k + dd / 2),
                  t3 = _mm_set1_epi32(k + dd - sixth - (dd != sixth * 6));
    const __m128i r[] = {r_lo, r_hi}, g[] = {g_lo, g_hi}, b[] = {b_lo, b_hi};
    __m128i counts16[2];
    for (int half = 0; half < 2; ++half) {
        __m128i n[2];
        for (int q = 0; q < 2; ++q) {
            const __m128i rg = q ? _mm_unpackhi_epi16(r[half], g[half])
                                 : _mm_unpacklo_epi16(r[half], g[half]);
            const __m128i b0 = q ? _mm_unpackhi_epi16(b[half], zero)
                                 : _mm_unpacklo_epi16(b[half], zero);
            const __m128i dot = _mm_add_epi32(_mm_madd_epi16(rg, drg), _mm_madd_epi16(b0, db));
            n[q] = _mm_sub_epi32(_mm_sub_epi32(_mm_sub_epi32(zero, _mm_cmpgt_epi32(dot, t1)),
                                               _mm_cmpgt_epi32(dot, t2)),
                                 _mm_cmpgt_epi32(dot, t3));
        }
        counts16[half] = _mm_packs_epi32(n[0], n[1]);
        _mm_storeu_si128(reinterpret_cast<__m128i *>(cnt + 8 * half), counts16[half]);
    }
    if (s1) {
        const __m128i zero = _mm_setzero_si128();
        const __m128i bytes = _mm_packs_epi16(counts16[0], counts16[1]);
        const __m128i sad = _mm_sad_epu8(bytes, zero);
        *s1 = _mm_cvtsi128_si32(_mm_add_epi32(sad, _mm_srli_si128(sad, 8)));
        auto sum4 = [](__m128i v) {
            v = _mm_add_epi32(v, _mm_srli_si128(v, 8));
            v = _mm_add_epi32(v, _mm_srli_si128(v, 4));
            return _mm_cvtsi128_si32(v);
        };
        *s2 = sum4(_mm_add_epi32(_mm_madd_epi16(counts16[0], counts16[0]),
                                  _mm_madd_epi16(counts16[1], counts16[1])));
        P[0] = sum4(_mm_add_epi32(_mm_madd_epi16(counts16[0], r_lo), _mm_madd_epi16(counts16[1], r_hi)));
        P[1] = sum4(_mm_add_epi32(_mm_madd_epi16(counts16[0], g_lo), _mm_madd_epi16(counts16[1], g_hi)));
        P[2] = sum4(_mm_add_epi32(_mm_madd_epi16(counts16[0], b_lo), _mm_madd_epi16(counts16[1], b_hi)));
    }
}
#endif

void counts(const Block &p, uint16_t q0, uint16_t q1, int16_t cnt[16])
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
    for (int i = 0; i < 16; i++) {
        const int dot = p.c[0][i] * d0 + p.c[1][i] * d1 + p.c[2][i] * d2 - k;
        cnt[i] = (int16_t)((6 * dot > dd) + (2 * dot > dd) + (6 * dot > 5 * dd));
    }
}

template<bool CheckFlat = true>
void fit_block(const Block &p, uint8_t *out, bool simd)
{
#if !defined(__SSE2__)
    (void)simd;
#endif
    int lo = 0, hi = 0, sum[3] = {0, 0, 0};
#if defined(__SSE2__)
    __m128i r_lo{}, r_hi{}, g_lo{}, g_hi{}, b_lo{}, b_hi{};
    const __m128i zero = _mm_setzero_si128();
    auto sum16_u8 = [zero](__m128i v) {
        const __m128i s = _mm_sad_epu8(v, zero);
        return _mm_cvtsi128_si32(_mm_add_epi32(s, _mm_srli_si128(s, 8)));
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
        if (CheckFlat && _mm_testz_si128(diff, diff)) {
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
    int s1 = 0, s2 = 0, P[3] = {0, 0, 0};
#if defined(__SSE2__)
    if (simd)
        counts_simd(q0, q1, cnt, r_lo, r_hi, g_lo, g_hi, b_lo, b_hi, &s1, &s2, P);
    else
#endif
        counts(p, q0, q1, cnt);
    /* Least squares for c0, c1 given the counts, in thirds: a pixel is
     * a/3 c0 + b/3 c1 with a its count and b = 3 - a, so A = sum a^2,
     * B = sum b^2, C = sum a b, P = sum a px, Q = sum b px. */
#if defined(__SSE2__)
    if (!simd)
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
        const double inv = inverse_fit_denominator(det);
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
        if (q0 != old0 || q1 != old1) {
#if defined(__SSE2__)
            if (simd)
                counts_simd(q0, q1, cnt, r_lo, r_hi, g_lo, g_hi, b_lo, b_hi);
            else
#endif
                counts(p, q0, q1, cnt);
        }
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
    unsigned cache_lane = 0;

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
               uint8_t *out, size_t stride, bool simd, PackScratch *scratch, const uint8_t *mask = nullptr,
               BlockCache *cache = nullptr)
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
                uint8_t *dst = out + ((size_t)(by - by0) * stride + bx - bx0) * 8;
#if defined(__SSE4_1__)
                /* Classify flat blocks while transposing the converted rows.
                 * A flat block can go straight to its final eight bytes: do
                 * not materialise its blue plane and make fit_block load all
                 * three planes again only to reach the same conclusion. */
                __m128i spread[4] = {_mm_setzero_si128(), _mm_setzero_si128(),
                                     _mm_setzero_si128(), _mm_setzero_si128()};
                bool flat[4] = {};
#endif
                for (unsigned c = 0; c < 3; ++c) {
                    const auto *row = planes + c * plane + (bx - bx0) * 4;
                    auto load = [&](unsigned j) {
                        return _mm_loadu_si128(reinterpret_cast<const __m128i *>(row + j * span_w));
                    };
                    const __m128i a = load(0), b = load(1), d = load(2), e = load(3);
                    const __m128i ab = _mm_unpacklo_epi32(a, b), de = _mm_unpacklo_epi32(d, e);
                    const __m128i hi = _mm_unpackhi_epi32(a, b), hj = _mm_unpackhi_epi32(d, e);
                    auto put = [&](unsigned k, __m128i v) {
#if defined(__SSE4_1__)
                        const __m128i first = _mm_shuffle_epi8(v, _mm_setzero_si128());
                        spread[k] = _mm_or_si128(spread[k], _mm_xor_si128(v, first));
                        if (c == 2 && _mm_testz_si128(spread[k], spread[k])) {
                            flat[k] = true;
                            if (!Masked || mask[bx+k] == 1) {
                                const int rgb[] = {batch[k].c[0][0], batch[k].c[1][0],
                                                   _mm_cvtsi128_si32(v) & 255};
                                const uint64_t pair = uint64_t(to565(rgb)) * 65537;
                                std::memcpy(dst + k * 8, &pair, sizeof pair);
                                ++scratch->stats.rgb_flat;
                            }
                            return;
                        }
#endif
                        _mm_storeu_si128(reinterpret_cast<__m128i *>(batch[k].c[c]), v);
                    };
                    put(0, _mm_unpacklo_epi64(ab, de));
                    put(1, _mm_unpackhi_epi64(ab, de));
                    put(2, _mm_unpacklo_epi64(hi, hj));
                    put(3, _mm_unpackhi_epi64(hi, hj));
                }
                for (unsigned k = 0; k < 4; ++k)
                    if (!Masked || mask[bx+k] == 1) {
#if defined(__SSE4_1__)
                        if (flat[k])
                            continue;
#endif
                        uint64_t cache_key = 0;
                        if (cache && cache->lookup(&batch[k].c[0][0], dst + k * 8, scratch->cache_lane, &cache_key)) {
                            ++scratch->stats.cached;
                            continue;
                        }
                        ++scratch->stats.rgb_fit;
                        fit_block<false>(batch[k], dst + k * 8, true);
                        if (cache)
                            cache->remember(&batch[k].c[0][0], dst + k * 8, scratch->cache_lane, cache_key);
                    }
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
            ++scratch->stats.rgb_fit;
            uint8_t *dst = out + ((size_t)(by - by0) * stride + (bx - bx0)) * 8;
            uint64_t cache_key = 0;
            if (cache && cache->lookup(&p.c[0][0], dst, scratch->cache_lane, &cache_key)) {
                ++scratch->stats.cached;
                --scratch->stats.rgb_fit;
                continue;
            }
            fit_block(p, dst, simd);
            if (cache)
                cache->remember(&p.c[0][0], dst, scratch->cache_lane, cache_key);
        }
    }
}

void chroma_bias(int cb, int cr, int bias[3])
{
    bias[0] = kT.red_bias[cr];
    bias[1] = (kT.green_u_bias[cb] + kT.green_v_bias[cr] + 32768) >> 16;
    bias[2] = kT.blue_bias[cb];
}

void pack_map_motion_impl(const uint8_t *atlas, const uint8_t *mask, uint8_t *out, bool simd,
                          unsigned first, unsigned end)
{
    constexpr unsigned w = 1920, h = 720, bw = w / 4;
    for (unsigned by = first; by < end; ++by) {
        const uint8_t *uv = atlas + (size_t)(h + 2 * by) * w;
        auto fit = [&](unsigned bx) {
            const unsigned block = by * bw + bx;
            const uint8_t *p = atlas + (size_t)(4 * by) * w + 4 * bx;
            auto average = [w](const uint8_t *a) {
                return (unsigned(a[0]) + a[1] + a[w] + a[w + 1] + 2) >> 2;
            };
            int bias[3];
            const int cb = average(uv + 2 * bx), cr = average(uv + w / 2 + 2 * bx);
            auto rgb = [&](unsigned luma) {
                const int at = 256 + int(luma);
                return kT.red[at + bias[0]] | kT.green[at + bias[1]] | kT.blue[at + bias[2]];
            };
            unsigned lo = 255, hi = 0, selectors = 0;
#if defined(__SSE4_1__)
            if (simd) {
                auto row = [p, w](unsigned y) {
                    int value;
                    std::memcpy(&value, p + (size_t)y * w, 4);
                    return _mm_cvtsi32_si128(value);
                };
                const auto pixels = _mm_unpacklo_epi64(_mm_unpacklo_epi32(row(0), row(1)),
                                                       _mm_unpacklo_epi32(row(2), row(3)));
                auto minimum = [](__m128i value) {
                    const auto pairs = _mm_min_epu8(value, _mm_srli_epi16(value, 8));
                    return unsigned(_mm_extract_epi16(_mm_minpos_epu16(
                        _mm_and_si128(pairs, _mm_set1_epi16(255))), 0));
                };
                lo = minimum(pixels);
                hi = 255 - minimum(_mm_xor_si128(pixels, _mm_set1_epi8(-1)));
                if (hi != lo) {
                    const unsigned band = (hi - lo + 3) / 6;
                    auto at_most = [pixels](unsigned threshold) {
                        return _mm_cmpeq_epi8(_mm_subs_epu8(pixels, _mm_set1_epi8(threshold)),
                                              _mm_setzero_si128());
                    };
                    const auto low = at_most(lo + band);
                    const auto middle = at_most((lo + hi) / 2);
                    const auto high = at_most(hi - band - 1);
                    const auto codes = _mm_or_si128(_mm_and_si128(_mm_xor_si128(low, high), _mm_set1_epi8(2)),
                                                    _mm_and_si128(middle, _mm_set1_epi8(1)));
                    const auto pairs = _mm_maddubs_epi16(codes, _mm_set1_epi32(0x40100401));
                    const auto rows = _mm_hadd_epi16(pairs, pairs);
                    selectors = unsigned(_mm_cvtsi128_si32(_mm_packus_epi16(rows, rows)));
                }
            } else
#else
            (void)simd;
#endif
            {
                for (unsigned i = 0; i < 16; ++i) {
                    const unsigned value = p[(i / 4) * w + i % 4];
                    lo = std::min(lo, value);
                    hi = std::max(hi, value);
                }
                if (hi != lo) {
                    const unsigned band = (hi - lo + 3) / 6;
                    for (unsigned i = 0; i < 16; ++i) {
                        const unsigned value = p[(i / 4) * w + i % 4];
                        const unsigned code = value <= lo + band ? 1 : value <= (lo + hi) / 2 ? 3
                                                    : value < hi - band ? 2 : 0;
                        selectors |= code << (2 * i);
                    }
                }
            }
            // Retain the original colour on flat areas. On detail, share
            // endpoints across nearby colours on a grid centred at neutral.
            const unsigned span = hi - lo;
            if (!span) {
                chroma_bias(cb, cr, bias);
                const uint64_t flat = uint64_t(rgb(lo)) * 65537;
                std::memcpy(out + (size_t)block * 8, &flat, 8);
                return;
            }
            const auto *palette = span > 24 ? kT.strong_chroma : kT.weak_chroma;
            chroma_bias(palette[cb], palette[cr], bias);
            // The experimental four-tone fit preserves weak-edge selectors
            // and endpoints, at the cost of more dictionary entries.
            if (span <= 36 && (CR_MAP_DETAIL == 0 || CR_MAP_DETAIL == 2)) {
                // For weak edges keep the side of the midpoint at every
                // pixel. Codes 0/2 select the bright side and 1/3 the dark.
                // Quantizing the contrast lets similar edges share an ID.
                // Finer midpoint steps reduce brightness jumps on contours.
                const unsigned step = span > 24 ? 4 : 8;
                const unsigned mid = ((hi + lo + 1) / 2 + step / 2) & ~(step - 1);
                const unsigned delta = span <= 16 ? 5 : span <= 24 ? 8 : 12;
                lo = mid >= delta ? mid - delta : 0;
                hi = std::min(255u, mid + delta);
                // Mode 2 shares the existing palette but retains both
                // interpolated levels for antialiased strokes.
                if (CR_MAP_DETAIL != 2)
                    selectors &= 0x55555555u;
            } else if (span > 36) {
                lo = (lo + 4) & ~7u;
                hi = (hi + 3) & ~7u;
            }
            const uint64_t packed = rgb(hi) | (uint64_t(rgb(lo)) << 16) | (uint64_t(selectors) << 32);
            std::memcpy(out + (size_t)block * 8, &packed, 8);
        };
#if defined(__SSE4_1__)
        if (simd && mask) {
            // Only mask value 1 requests a fit. Skip empty runs in one load.
            static_assert(bw % 16 == 0, "whole mask vectors per row");
            for (unsigned base = 0; base < bw; base += 16) {
                const auto bytes = _mm_loadu_si128(reinterpret_cast<const __m128i *>(mask + by * bw + base));
                unsigned bits = _mm_movemask_epi8(_mm_cmpeq_epi8(bytes, _mm_set1_epi8(1)));
                while (bits) {
                    fit(base + __builtin_ctz(bits));
                    bits &= bits - 1;
                }
            }
            continue;
        }
#endif
        for (unsigned bx = 0; bx < bw; ++bx)
            if (!mask || mask[by * bw + bx] == 1)
                fit(bx);
    }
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
               uint8_t *out, size_t stride, bool simd, PackScratch *scratch, BlockCache *cache = nullptr)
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
                    pack_rgb(a, w, h, start, x, y, y + 1, out + (start - x0) * 8, stride, true, scratch, nullptr, cache);
                fit_luma(a, w, h, 4 * x, 4 * y, out + (x - x0) * 8, scratch->stats);
                start = x + 4;
            }
            if (start < x1)
                pack_rgb(a, w, h, start, x1, y, y + 1, out + (start - x0) * 8, stride, true, scratch, nullptr, cache);
            if (y + 1 < y1)
                out += stride * 8;
        }
        return;
    }
#endif
    pack_rgb(a, w, h, x0, x1, y0, y1, out, stride, simd, scratch, nullptr, cache);
}

/* Block rows by0 .. by1 - 1. */
void pack_rows(const uint8_t *atlas, uint32_t w, uint32_t h, uint32_t by0, uint32_t by1, uint8_t *out, bool simd,
               PackScratch *scratch, const uint8_t *mask = nullptr, bool batch = false, BlockCache *cache = nullptr)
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
                    pack_rgb<true>(atlas, w, h, 0, bw, y, y+1, out + offset*8, bw, simd, scratch, row, cache);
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
                    pack_part(atlas, w, h, start, x, y, y + 1, out + (offset + start) * 8, bw, simd, scratch, cache);
            }
        }
        return;
    }
    pack_part(atlas, w, h, 0, bw, by0, by1, out + (size_t)by0 * bw * 8, bw, simd, scratch, cache);
}

/* At most one persistent helper. Both participants claim disjoint groups
 * of block rows. If either is preempted the other keeps draining the queue.
 * The mutex publishes the job and protects the lifetime of all buffers.
 * The relaxed cursor is used only to allocate ranges within that job. */
class PackPool {
public:
    ~PackPool()
    {
        {
            std::lock_guard<std::mutex> lock(mu_);
            stop_ = true;
        }
        cv_work_.notify_one();
        if (worker_.joinable())
            worker_.join();
    }

    void run(const uint8_t *atlas, uint32_t w, uint32_t h, uint8_t *out,
             const uint8_t *mask, PackStats *stats, bool batch, PackRun *run,
             unsigned contention, uint64_t work_blocks, BlockCache *cache,
             MapRowFn task = nullptr, void *context = nullptr)
    {
        using Clock = std::chrono::steady_clock;
        std::lock_guard<std::mutex> call_lock(call_mu_);
        caller_scratch_.stats = {};
        caller_scratch_.cache_lane = 0;
        if (!worker_.joinable()) {
            try {
                worker_ = std::thread([this] { worker(); });
            } catch (const std::system_error &) {
                /* No helper available: the caller still packs every row. */
            }
        }
        const uint32_t rows = h / 4;
        const uint64_t work = work_blocks ? work_blocks : (uint64_t)(w / 4) * rows;
        const unsigned pressure = std::min(contention, 2u);
        const unsigned size = work <= 4096 ? 0 : work <= 12000 ? 1 : 2;
        // The last claim can leave the caller waiting for a descheduled
        // worker. Three RD rows bound that tail to half the previous work.
        const unsigned chunk = task ? 3 : choose_chunk(rows, pressure, size);
        const auto job_start = Clock::now();
        if (!worker_.joinable()) {
            if (task)
                task(context, 0, rows);
            else
                pack_rows(atlas, w, h, 0, rows, out, true, &caller_scratch_, mask, batch, cache);
            if (stats)
                stats->add(caller_scratch_.stats);
            if (run) {
                run->caller_rows = rows;
                run->elapsed_us = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - job_start).count();
            }
            return;
        }
        {
            std::lock_guard<std::mutex> lock(mu_);
            totals_ = {};
            collect_ = stats != nullptr;
            measure_ = (collect_ || task) && run != nullptr;
            task_ = task;
            context_ = context;
            cpu_us_ = wait_us_ = 0;
            atlas_ = atlas;
            mask_ = mask;
            batch_ = batch;
            w_ = w;
            h_ = h;
            out_ = out;
            cache_ = cache;
            step_ = chunk;
            next_.store(0, std::memory_order_relaxed);
            state_ = State::Offered;
        }
        cv_work_.notify_one();
        const unsigned caller_rows = drain(caller_scratch_);
        const auto before = run ? Clock::now() : Clock::time_point{};
        std::unique_lock<std::mutex> lock(mu_);
        // When the caller ran the whole job before the helper woke up,
        // withdraw the offer. A running helper must finish its last claim.
        if (state_ == State::Offered)
            state_ = State::Idle;
        else if (state_ == State::Running)
            cv_done_.wait(lock, [this] { return state_ == State::Idle; });
        const uint64_t elapsed = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - job_start).count();
        task_ = nullptr;
        context_ = nullptr;
        // Short jobs use a fixed chunk and never initialize a tuning slot.
        if (!task && rows >= 32)
            record_chunk(pressure, size, chunk, elapsed, work);
        if (run) {
            run->threads = 2;
            run->caller_rows = caller_rows;
            run->helper_rows = rows - caller_rows;
            run->chunk_rows = chunk;
            run->elapsed_us = elapsed;
            run->helper_cpu_us = cpu_us_;
            run->helper_wait_us = wait_us_;
            run->join_us = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - before).count();
        }
        if (stats) {
            stats->add(totals_);
            stats->add(caller_scratch_.stats);
        }
    }

private:
    enum class State { Idle, Offered, Running };

    struct ChunkTune {
        double cost[4]{};
        uint32_t samples[4]{};
        uint32_t calls = 0;
        unsigned selected = 4;
    };

    static unsigned chunk_index(unsigned rows)
    {
        return rows == 1 ? 0 : rows == 2 ? 1 : rows == 4 ? 2 : 3;
    }

    unsigned choose_chunk(uint32_t rows, unsigned pressure, unsigned size)
    {
        if (rows < 32)
            return 1;
        static const unsigned chunks[] = {1, 2, 4, 8};
        static const unsigned initial[] = {2, 1, 0};
        ChunkTune &t = tune_[pressure][size];
        if (t.selected >= 4)
            t.selected = initial[pressure];
        // One bounded probe every 16 jobs. The selected size changes only
        // after two normalized observations beat it by a useful margin.
        if (t.calls && !(t.calls % 16)) {
            unsigned probe = (t.calls / 16) % 4;
            if (probe == t.selected)
                probe = (probe + 1) % 4;
            return chunks[probe];
        }
        return chunks[t.selected];
    }

    void record_chunk(unsigned pressure, unsigned size, unsigned rows, uint64_t elapsed_us, uint64_t work)
    {
        ChunkTune &t = tune_[pressure][size];
        const unsigned i = chunk_index(rows);
        const double sample = (double)elapsed_us / std::max<uint64_t>(work, 1);
        t.cost[i] = t.samples[i] ? (t.cost[i] * 7.0 + sample) / 8.0 : sample;
        ++t.samples[i];
        ++t.calls;
        if (i != t.selected && t.samples[i] >= 2 && t.samples[t.selected] >= 2 &&
            t.cost[i] * 1.02 < t.cost[t.selected])
            t.selected = i;
    }

    unsigned drain(PackScratch &scratch)
    {
        unsigned claimed = 0;
        const uint32_t rows = h_ / 4;
        for (;;) {
            const uint32_t from = next_.fetch_add(step_, std::memory_order_relaxed);
            if (from >= rows)
                return claimed;
            const uint32_t to = std::min(rows, from + step_);
            if (task_)
                task_(context_, from, to);
            else
                pack_rows(atlas_, w_, h_, from, to, out_, true, &scratch, mask_, batch_, cache_);
            claimed += to - from;
        }
    }

    void worker()
    {
        name_thread("map-pack");
        PackScratch scratch;
        scratch.cache_lane = 1;
        std::unique_lock<std::mutex> lock(mu_);
        for (;;) {
            cv_work_.wait(lock, [this] { return stop_ || state_ == State::Offered; });
            if (stop_)
                return;
            state_ = State::Running;
            lock.unlock();
            HelperTiming start;
            if (measure_)
                start.sample();
            scratch.stats = {};
            drain(scratch);
            if (measure_)
                start.elapsed(cpu_us_, wait_us_);
            lock.lock();
            if (collect_)
                totals_ = scratch.stats;
            state_ = State::Idle;
            cv_done_.notify_one();
        }
    }

    std::mutex call_mu_;
    std::mutex mu_;
    std::condition_variable cv_work_;
    std::condition_variable cv_done_;
    std::thread worker_;
    PackScratch caller_scratch_;
    PackStats totals_;
    uint64_t cpu_us_ = 0, wait_us_ = 0;
    bool collect_ = false, batch_ = false, measure_ = false;
    const uint8_t *atlas_ = nullptr, *mask_ = nullptr;
    uint8_t *out_ = nullptr;
    BlockCache *cache_ = nullptr;
    MapRowFn task_ = nullptr;
    void *context_ = nullptr;
    uint32_t w_ = 0, h_ = 0, step_ = 1;
    ChunkTune tune_[3][3]{};
    State state_ = State::Idle;
    bool stop_ = false;
    alignas(64) std::atomic<uint32_t> next_{0};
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

void pack_map_motion(const uint8_t *atlas, const uint8_t *mask, uint8_t *out, bool simd)
{
    pack_map_motion_impl(atlas, mask, out, simd, 0, 180);
}

void pack_motion_rows(const uint8_t *atlas, const uint8_t *mask, uint8_t *out, unsigned first, unsigned end)
{
    pack_map_motion_impl(atlas, mask, out, true, first, end);
}

void run_map_rows(MapRowFn fn, void *context, PackRun &run)
{
    pack_pool().run(nullptr, 1920, 720, nullptr, nullptr, nullptr, false, &run, 0, 0, nullptr, fn, context);
}

BlockCache::BlockCache() = default;
BlockCache::~BlockCache() = default;

bool BlockCache::set_mib(unsigned mib)
{
    if (mib != 0 && mib != 1 && mib != 4 && mib != 16 && mib != 32 && mib != 64 && mib != 128)
        return false;
    // calloc lets the OS populate large anonymous mappings on demand.
    // C++14 new[] need not align 64-byte entries to their cache lines.
    const size_t size = size_t(mib) << 20;
    auto *raw = size ? static_cast<uint8_t *>(std::calloc(1, size + 63)) : nullptr;
    if (size && !raw)
        return false;
    storage_.reset(raw);
    base_ = raw ? raw + ((-reinterpret_cast<uintptr_t>(raw)) & 63) : nullptr;
    count_ = size / 64;
    lanes_[0] = lanes_[1] = Lane{};
    return true;
}

void BlockCache::clear()
{
    if (base_)
        std::memset(base_, 0, bytes());
    lanes_[0] = lanes_[1] = Lane{};
}

bool BlockCache::lookup(const uint8_t rgb[48], uint8_t packed[8], unsigned lane, uint64_t *key)
{
    if (!count_)
        return false;
    lane &= 1;
    ++lanes_[lane].probes;
    const uint64_t hash = block_hash(rgb), signature = (hash << 1) | 2;
    if (key)
        *key = hash;
    const auto *slot = entry(hash, lane);
    if (std::memcmp(slot, &signature, 8) || std::memcmp(slot + 16, rgb, 48))
        return false;
    std::memcpy(packed, slot + 8, 8);
    ++lanes_[lane].hits;
    return true;
}

void BlockCache::remember(const uint8_t rgb[48], const uint8_t packed[8], unsigned lane, uint64_t key)
{
    if (!count_)
        return;
    lane &= 1;
    const uint64_t hash = key ? key : block_hash(rgb), signature = (hash << 1) | 2;
    auto *slot = entry(hash, lane);
    std::memcpy(slot, &signature, 8);
    std::memcpy(slot + 8, packed, 8);
    std::memcpy(slot + 16, rgb, 48);
}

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
                 uint8_t *out, unsigned threads, PackStats *stats, bool batch, PackRun *run,
                 unsigned contention, uint64_t work_blocks, BlockCache *cache)
{
    if (run) {
        *run = {};
        run->caller_rows = h / 4;
    }
    const unsigned n = std::min({threads, h / 4, kMaxPackThreads});
    if (n <= 1) {
        auto &scratch = local_scratch();
        scratch.stats = {};
        pack_rows(atlas, w, h, 0, h / 4, out, true, &scratch, mask, batch, cache);
        if (stats)
            stats->add(scratch.stats);
    } else {
        pack_pool().run(atlas, w, h, out, mask, stats, batch, run, contention, work_blocks, cache);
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
