/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Robert Nisipeanu */
#include "palette.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

#include "block_pack.h"

namespace crk {

/* Pixel p = floor(v_uv * u_size), as the atlas shader places it. Its group
 * g = floor(p.x / 4) and place k = p.x - 4 g; its 6 bits lie within two
 * bytes: k 0 in byte 0 (bits 0-5), k 1 in bytes 0-1 (6-11), k 2 in bytes
 * 1-2 (4-9 of the pair), k 3 in byte 2 (10-15 of the pair). The pair read
 * as lo + 256 hi is an integer below 65536, exact in a highp float, as are
 * its divisions by powers of two. */
const char *const kPaletteFragmentShader = R"(#version 100
precision highp float;
uniform sampler2D u_image;
uniform sampler2D u_palette;
uniform vec2 u_size;
uniform float u_opacity;
varying vec2 v_uv;
void main() {
    vec2 p = clamp(floor(v_uv * u_size), vec2(0.0), u_size - 1.0);
    float g = floor(p.x * 0.25);
    float k = p.x - g * 4.0;
    float tw = u_size.x * 0.75;
    float t = p.y;
#ifdef MAP_INDEX
    lookup_main(g, t);
#endif
    float ty = (t + 0.5) / u_size.y;
    float i0 = g * 3.0 + (k < 1.5 ? 0.0 : 1.0);
    float lo = floor(texture2D(u_image, vec2((i0 + 0.5) / tw, ty)).r * 255.0 + 0.5);
    float hi = floor(texture2D(u_image, vec2((i0 + 1.5) / tw, ty)).r * 255.0 + 0.5);
    float sh = k < 0.5 ? 1.0 : k < 1.5 ? 64.0 : k < 2.5 ? 16.0 : 1024.0;
    float q = floor((lo + hi * 256.0) / sh);
    float idx = q - floor(q / 64.0) * 64.0;
    gl_FragColor = vec4(texture2D(u_palette, vec2((idx + 0.5) / 64.0, 0.5)).rgb, u_opacity);
})";

/* kPaletteFragmentShader's reading twice, from u_image and from u_half
 * (no sampler is passed to a function: some GLSL ES 1.00 compilers refuse
 * it). Rows wrap by comparison, not mod(): a division may round. */
const char *const kPaletteMotionFragmentShader = R"(#version 100
precision highp float;
uniform sampler2D u_image;
uniform sampler2D u_half;
uniform sampler2D u_palette;
uniform vec2 u_size;
uniform float u_opacity;
uniform float u_roll;
uniform float u_glide;
uniform vec2 u_fovea;
varying vec2 v_uv;
void main() {
    vec2 p = clamp(floor(v_uv * u_size), vec2(0.0), u_size - 1.0);
    float r = p.y + floor(max(u_glide, 0.0) + 0.5);
    if (r >= u_size.y) r -= u_size.y;
    float lo;
    float hi;
    float k;
    if (p.x >= u_fovea.x && p.x < u_fovea.y) {
        float t = r + u_roll;
        if (t >= u_size.y) t -= u_size.y;
        float g = floor(p.x * 0.25);
        k = p.x - g * 4.0;
        float tw = u_size.x * 0.75;
#ifdef MAP_INDEX
        lookup_main(g, t);
#endif
        float ty = (t + 0.5) / u_size.y;
        float i0 = g * 3.0 + (k < 1.5 ? 0.0 : 1.0);
        lo = floor(texture2D(u_image, vec2((i0 + 0.5) / tw, ty)).r * 255.0 + 0.5);
        hi = floor(texture2D(u_image, vec2((i0 + 1.5) / tw, ty)).r * 255.0 + 0.5);
    } else {
        float hh = u_size.y * 0.5;
        float t = floor(r * 0.5) + u_roll * 0.5;
        if (t >= hh) t -= hh;
        float x = floor(p.x * 0.5);
        float g = floor(x * 0.25);
        k = x - g * 4.0;
        float tw = u_size.x * 0.375;
#ifdef MAP_INDEX
        lookup_side(g, t);
#endif
        float ty = (t + 0.5) / hh;
        float i0 = g * 3.0 + (k < 1.5 ? 0.0 : 1.0);
        lo = floor(texture2D(u_half, vec2((i0 + 0.5) / tw, ty)).r * 255.0 + 0.5);
        hi = floor(texture2D(u_half, vec2((i0 + 1.5) / tw, ty)).r * 255.0 + 0.5);
    }
    float sh = k < 0.5 ? 1.0 : k < 1.5 ? 64.0 : k < 2.5 ? 16.0 : 1024.0;
    float q = floor((lo + hi * 256.0) / sh);
    float idx = q - floor(q / 64.0) * 64.0;
    gl_FragColor = vec4(texture2D(u_palette, vec2((idx + 0.5) / 64.0, 0.5)).rgb, u_opacity);
})";

/* The motion shader's colour of texel p (whole numbers) as a function,
 * read at the four texels round the screen pixel's place and mixed by its
 * fraction: bilinear, as the GPU would filter an RGB texture. */
const char *const kPaletteUpscaleFragmentShader = R"(#version 100
precision highp float;
uniform sampler2D u_image;
uniform sampler2D u_half;
uniform sampler2D u_palette;
uniform vec2 u_size;
uniform float u_opacity;
uniform float u_roll;
uniform float u_glide;
uniform vec2 u_fovea;
varying vec2 v_uv;
vec3 texel(vec2 p) {
    float r = p.y + floor(max(u_glide, 0.0) + 0.5);
    if (r >= u_size.y) r -= u_size.y;
    float lo;
    float hi;
    float k;
    if (p.x >= u_fovea.x && p.x < u_fovea.y) {
        float t = r + u_roll;
        if (t >= u_size.y) t -= u_size.y;
        float g = floor(p.x * 0.25);
        k = p.x - g * 4.0;
        float tw = u_size.x * 0.75;
#ifdef MAP_INDEX
        lookup_main(g, t);
#endif
        float ty = (t + 0.5) / u_size.y;
        float i0 = g * 3.0 + (k < 1.5 ? 0.0 : 1.0);
        lo = floor(texture2D(u_image, vec2((i0 + 0.5) / tw, ty)).r * 255.0 + 0.5);
        hi = floor(texture2D(u_image, vec2((i0 + 1.5) / tw, ty)).r * 255.0 + 0.5);
    } else {
        float hh = u_size.y * 0.5;
        float t = floor(r * 0.5) + u_roll * 0.5;
        if (t >= hh) t -= hh;
        float x = floor(p.x * 0.5);
        float g = floor(x * 0.25);
        k = x - g * 4.0;
        float tw = u_size.x * 0.375;
#ifdef MAP_INDEX
        lookup_side(g, t);
#endif
        float ty = (t + 0.5) / hh;
        float i0 = g * 3.0 + (k < 1.5 ? 0.0 : 1.0);
        lo = floor(texture2D(u_half, vec2((i0 + 0.5) / tw, ty)).r * 255.0 + 0.5);
        hi = floor(texture2D(u_half, vec2((i0 + 1.5) / tw, ty)).r * 255.0 + 0.5);
    }
    float sh = k < 0.5 ? 1.0 : k < 1.5 ? 64.0 : k < 2.5 ? 16.0 : 1024.0;
    float q = floor((lo + hi * 256.0) / sh);
    float idx = q - floor(q / 64.0) * 64.0;
    return texture2D(u_palette, vec2((idx + 0.5) / 64.0, 0.5)).rgb;
}
void main() {
    vec2 f = v_uv * u_size - 0.5;
    vec2 b = floor(f);
    vec2 t = f - b;
    vec2 p0 = clamp(b, vec2(0.0), u_size - 1.0);
    vec2 p1 = clamp(b + 1.0, vec2(0.0), u_size - 1.0);
    vec3 top = mix(texel(p0), texel(vec2(p1.x, p0.y)), t.x);
    vec3 bottom = mix(texel(vec2(p0.x, p1.y)), texel(p1), t.x);
    gl_FragColor = vec4(mix(top, bottom, t.y), u_opacity);
})";

// Resolve the physical row after scroll and glide. Each 3x4 R8 tile
// of the prefix addresses six tiles. Keep sampler names static for ES 2.
static std::string lookup(bool side)
{
    const std::string sampler = side ? "u_half" : "u_image";
    return std::string("void ") + (side ? "lookup_side" : "lookup_main") +
           "(inout float g, inout float t) {\n    if (" + (side ? "u_side_indexed" : "u_indexed") +
           " < 0.5) return;\n    vec2 size = u_size * " + (side ? "0.5" : "1.0") + R"(;
    float cols = size.x * 0.25;
    float by = floor(t * 0.25);
    float bank = floor((by + 0.5) / 6.0);
    float local = by - bank * 6.0;
    float pair = step(3.0, local);
    vec2 uv = vec2(g * 3.0 + local - pair * 3.0, bank * 4.0 + pair * 2.0) + 0.5;
    vec2 dim = vec2(cols * 3.0, size.y);
    float lo = floor(texture2D()" + sampler + R"(, uv / dim).r * 255.0 + 0.5);
    float hi = floor(texture2D()" + sampler + R"(, (uv + vec2(0.0, 1.0)) / dim).r * 255.0 + 0.5);
    float id = lo + 256.0 * hi;
    float row = floor((id + 0.5) / cols);
    g = id - row * cols;
    t = t - 4.0 * by + 4.0 * (floor((size.y * 0.25 + 5.5) / 6.0) + row);
}
)";
}

std::string map_palette_shader(bool motion, bool upscale)
{
    std::string shader = upscale ? kPaletteUpscaleFragmentShader :
                         motion ? kPaletteMotionFragmentShader : kPaletteFragmentShader;
    const std::string marker = "varying vec2 v_uv;";
    std::string header = "#define MAP_INDEX\nuniform float u_indexed;\n" + lookup(false);
    if (motion || upscale)
        header += "uniform float u_side_indexed;\n" + lookup(true);
    shader.insert(shader.find(marker), header);
    return shader;
}

int scroll_estimate(const uint8_t *prev, const uint8_t *cur, uint32_t w, uint32_t h, int max)
{
    max &= ~1;
    const uint32_t x0 = w * 3 / 10, x1 = w * 7 / 10, y0 = h * 3 / 20 & ~1u, y1 = h * 17 / 20;
    if (max <= 0 || x1 <= x0 || (int)y0 < max || y1 + max > h)
        return 0;
    const auto sad = [&](int dy, uint64_t *n) {
        uint64_t s = 0, c = 0;
        for (uint32_t y = y0; y < y1; y += 2) {
            const uint8_t *a = prev + (size_t)(y - dy) * w, *b = cur + (size_t)y * w;
            for (uint32_t x = x0; x < x1; x += 8, c++)
                s += (uint32_t)std::abs((int)a[x] - (int)b[x]);
        }
        *n = c;
        return s;
    };
    uint64_t n = 0;
    const uint64_t none = sad(0, &n);
    if (!n || none == 0)
        return 0;
    uint64_t best = none;
    int at = 0;
    for (int dy = -max; dy <= max; dy += 2) {
        if (!dy)
            continue;
        uint64_t c;
        const uint64_t s = sad(dy, &c);
        if (s < best) {
            best = s;
            at = dy;
        }
    }
    if (!at || best > 6 * n || (double)best > 0.6 * (double)none)
        return 0;
    return at;
}

void roll_atlas(uint8_t *atlas, uint32_t w, uint32_t h, int dy, std::vector<uint8_t> *scratch)
{
    const auto roll = [&](uint8_t *rows, uint32_t n, int d) {
        d %= (int)n;
        if (d < 0)
            d += (int)n;
        if (!d)
            return;
        /* new row y is old row y - d: the last d rows first */
        scratch->resize((size_t)n * w);
        std::memcpy(scratch->data(), rows + (size_t)(n - d) * w, (size_t)d * w);
        std::memcpy(scratch->data() + (size_t)d * w, rows, (size_t)(n - d) * w);
        std::memcpy(rows, scratch->data(), (size_t)n * w);
    };
    roll(atlas, h, dy);
    roll(atlas + (size_t)h * w, h / 2, dy / 2);
}

void half_atlas(const uint8_t *atlas, uint32_t w, uint32_t h, uint8_t *out)
{
    const uint32_t hw = w / 2, hh = h / 2;
    for (uint32_t y = 0; y < hh; y++) {
        const uint8_t *a = atlas + (size_t)2 * y * w, *b = a + w;
        uint8_t *o = out + (size_t)y * hw;
        for (uint32_t x = 0; x < hw; x++)
            o[x] = (uint8_t)((a[2 * x] + a[2 * x + 1] + b[2 * x] + b[2 * x + 1] + 2) >> 2);
    }
    /* chroma: each plane w / 2 x h / 2 to w / 4 x h / 4, side by side */
    const uint8_t *c = atlas + (size_t)h * w;
    uint8_t *oc = out + (size_t)hh * hw;
    for (uint32_t plane = 0; plane < 2; plane++)
        for (uint32_t y = 0; y < hh / 2; y++) {
            const uint8_t *a = c + (size_t)2 * y * w + plane * (w / 2), *b = a + w;
            uint8_t *o = oc + (size_t)y * hw + plane * (hw / 2);
            for (uint32_t x = 0; x < hw / 2; x++)
                o[x] = (uint8_t)((a[2 * x] + a[2 * x + 1] + b[2 * x] + b[2 * x + 1] + 2) >> 2);
        }
}

void palette_motion_rgb(const uint8_t *indexes, const uint8_t *half, const uint8_t *palette_rgba, uint32_t w,
                        uint32_t h, uint32_t roll, uint32_t glide, uint32_t fx0, uint32_t fx1, uint32_t x, uint32_t y,
                        uint8_t rgb[3])
{
    uint32_t r = y + glide;
    if (r >= h)
        r -= h;
    unsigned q;
    if (x >= fx0 && x < fx1) {
        uint32_t t = r + roll;
        if (t >= h)
            t -= h;
        q = palette_index(indexes, w, x, t);
    } else {
        uint32_t t = r / 2 + roll / 2;
        if (t >= h / 2)
            t -= h / 2;
        q = palette_index(half, w / 2, x / 2, t);
    }
    for (int c = 0; c < 3; c++)
        rgb[c] = palette_rgba[4 * q + c];
}

void palette_upscale_rgb(const uint8_t *indexes, const uint8_t *half, const uint8_t *palette_rgba, uint32_t w,
                         uint32_t h, uint32_t roll, uint32_t glide, uint32_t fx0, uint32_t fx1, uint32_t qw,
                         uint32_t qh, uint32_t sx, uint32_t sy, uint8_t rgb[3])
{
    const float fx = ((float)sx + 0.5f) / (float)qw * (float)w - 0.5f;
    const float fy = ((float)sy + 0.5f) / (float)qh * (float)h - 0.5f;
    const float bx = std::floor(fx), by = std::floor(fy), tx = fx - bx, ty = fy - by;
    const auto at = [&](float v, uint32_t n) { return (uint32_t)std::min(std::max(v, 0.0f), (float)n - 1.0f); };
    const uint32_t x0 = at(bx, w), x1 = at(bx + 1, w), y0 = at(by, h), y1 = at(by + 1, h);
    uint8_t c[4][3];
    palette_motion_rgb(indexes, half, palette_rgba, w, h, roll, glide, fx0, fx1, x0, y0, c[0]);
    palette_motion_rgb(indexes, half, palette_rgba, w, h, roll, glide, fx0, fx1, x1, y0, c[1]);
    palette_motion_rgb(indexes, half, palette_rgba, w, h, roll, glide, fx0, fx1, x0, y1, c[2]);
    palette_motion_rgb(indexes, half, palette_rgba, w, h, roll, glide, fx0, fx1, x1, y1, c[3]);
    for (int k = 0; k < 3; k++) {
        const float top = c[0][k] + (c[1][k] - c[0][k]) * tx, bottom = c[2][k] + (c[3][k] - c[2][k]) * tx;
        rgb[k] = (uint8_t)std::lround(top + (bottom - top) * ty);
    }
}

namespace {

/* A histogram bin: its pixels and their colours summed. */
struct Bin {
    uint32_t n;
    uint32_t r, g, b;
};

inline unsigned key18(unsigned r, unsigned g, unsigned b) { return (r >> 2) << 12 | (g >> 2) << 6 | (b >> 2); }

inline uint32_t dist2(const float a[3], const float b[3])
{
    const float d0 = a[0] - b[0], d1 = a[1] - b[1], d2 = a[2] - b[2];
    return (uint32_t)(d0 * d0 + d1 * d1 + d2 * d2);
}

/* More bins than this are merged to 5 bits a channel first: the k-means
 * costs bins x 64 a pass. */
const size_t kMaxBins = 4096;
const int kPasses = 8;

}  // namespace

Palette::Palette()
{
    std::memset(rgb_, 0, sizeof rgb_);
    std::memset(rgba_, 0, sizeof rgba_);
}

void Palette::reset_lut()
{
    lut_.assign(64 * 64 * 64, 0xFF);
}

void Palette::set(const uint8_t *rgb, unsigned n)
{
    n_ = std::min(n, kPaletteColours);
    std::memset(rgb_, 0, sizeof rgb_);
    std::memset(rgba_, 0, sizeof rgba_);
    for (unsigned i = 0; i < n_; i++)
        for (int c = 0; c < 3; c++)
            rgb_[i][c] = rgba_[4 * i + c] = rgb[3 * i + c];
    for (unsigned i = 0; i < kPaletteColours; i++)
        rgba_[4 * i + 3] = 255;
    reset_lut();
}

void Palette::fit(const uint8_t *atlas, uint32_t w, uint32_t h)
{
    /* the histogram: a bin per 6-bit colour seen, in order of first sight */
    std::vector<uint32_t> slot(64 * 64 * 64, 0);   /* bin + 1; 0: none */
    std::vector<Bin> bins;
    bins.reserve(4096);
    span_.resize((size_t)w * 3);
    uint8_t *r = span_.data(), *g = r + w, *b = g + w;
    for (uint32_t y = 0; y < h; y += 2) {
        atlas_rgb_span(atlas, w, h, y, 0, w, r, g, b);
        for (uint32_t x = 0; x < w; x += 2) {
            uint32_t &s = slot[key18(r[x], g[x], b[x])];
            if (!s) {
                bins.push_back(Bin{0, 0, 0, 0});
                s = (uint32_t)bins.size();
            }
            Bin &bn = bins[s - 1];
            bn.n++;
            bn.r += r[x];
            bn.g += g[x];
            bn.b += b[x];
        }
    }
    if (bins.size() > kMaxBins) {   /* merged to 5 bits a channel */
        std::fill(slot.begin(), slot.end(), 0);
        std::vector<Bin> merged;
        for (const Bin &bn : bins) {
            const unsigned k = key18(bn.r / bn.n & ~7u, bn.g / bn.n & ~7u, bn.b / bn.n & ~7u);
            uint32_t &s = slot[k];
            if (!s) {
                merged.push_back(Bin{0, 0, 0, 0});
                s = (uint32_t)merged.size();
            }
            Bin &m = merged[s - 1];
            m.n += bn.n;
            m.r += bn.r;
            m.g += bn.g;
            m.b += bn.b;
        }
        bins.swap(merged);
    }
    bins_ = bins.size();
    const size_t nb = bins.size();
    std::vector<float> pt(nb * 3), wt(nb);
    for (size_t i = 0; i < nb; i++) {
        wt[i] = (float)bins[i].n;
        pt[3 * i] = (float)bins[i].r / bins[i].n;
        pt[3 * i + 1] = (float)bins[i].g / bins[i].n;
        pt[3 * i + 2] = (float)bins[i].b / bins[i].n;
    }
    const unsigned k = (unsigned)std::min<size_t>(kPaletteColours, nb);
    std::vector<float> c((size_t)kPaletteColours * 3, 0.0f);
    if (k) {
        /* start: the heaviest bin, then each time the bin farthest from
         * those chosen, weighted by its pixels (a deterministic k-means++) */
        std::vector<float> near(nb);
        size_t first = 0;
        for (size_t i = 1; i < nb; i++)
            if (wt[i] > wt[first])
                first = i;
        std::copy(&pt[3 * first], &pt[3 * first] + 3, &c[0]);
        for (size_t i = 0; i < nb; i++)
            near[i] = (float)dist2(&pt[3 * i], &c[0]);
        for (unsigned j = 1; j < k; j++) {
            size_t best = 0;
            float score = -1;
            for (size_t i = 0; i < nb; i++)
                if (near[i] * wt[i] > score) {
                    score = near[i] * wt[i];
                    best = i;
                }
            std::copy(&pt[3 * best], &pt[3 * best] + 3, &c[3 * j]);
            for (size_t i = 0; i < nb; i++)
                near[i] = std::min(near[i], (float)dist2(&pt[3 * i], &c[3 * j]));
        }
        /* Lloyd's passes, each centre the weighted mean of its bins */
        std::vector<double> sum((size_t)k * 4);
        for (int pass = 0; pass < kPasses; pass++) {
            std::fill(sum.begin(), sum.end(), 0.0);
            for (size_t i = 0; i < nb; i++) {
                unsigned best = 0;
                uint32_t bd = UINT32_MAX;
                for (unsigned j = 0; j < k; j++) {
                    const uint32_t d = dist2(&pt[3 * i], &c[3 * j]);
                    if (d < bd) {
                        bd = d;
                        best = j;
                    }
                }
                double *s = &sum[4 * best];
                s[0] += pt[3 * i] * wt[i];
                s[1] += pt[3 * i + 1] * wt[i];
                s[2] += pt[3 * i + 2] * wt[i];
                s[3] += wt[i];
            }
            for (unsigned j = 0; j < k; j++)
                if (sum[4 * j + 3] > 0)
                    for (int ch = 0; ch < 3; ch++)
                        c[3 * j + ch] = (float)(sum[4 * j + ch] / sum[4 * j + 3]);
        }
    }
    uint8_t rgb[kPaletteColours * 3];
    for (unsigned j = 0; j < k * 3; j++)
        rgb[j] = (uint8_t)std::min(255.0f, std::max(0.0f, c[j] + 0.5f));
    set(rgb, k);
}

uint8_t Palette::index_of(uint8_t r, uint8_t g, uint8_t b)
{
    if (lut_.empty())
        reset_lut();
    uint8_t &e = lut_[key18(r, g, b)];
    if (e != 0xFF)
        return e;
    /* the nearest colour to the cell's centre */
    const int cr = (r & ~3) + 2, cg = (g & ~3) + 2, cb = (b & ~3) + 2;
    unsigned best = 0;
    int bd = 1 << 30;
    for (unsigned j = 0; j < n_; j++) {
        const int d0 = cr - rgb_[j][0], d1 = cg - rgb_[j][1], d2 = cb - rgb_[j][2];
        const int d = d0 * d0 + d1 * d1 + d2 * d2;
        if (d < bd) {
            bd = d;
            best = j;
        }
    }
    e = (uint8_t)best;
    return e;
}

uint64_t Palette::pack_rect(const uint8_t *atlas, uint32_t w, uint32_t h, uint32_t bx0, uint32_t by0, uint32_t bx1,
                            uint32_t by1, uint8_t *out, size_t stride)
{
    if (bx0 >= bx1 || by0 >= by1)
        return 0;
    const uint32_t x0 = bx0 * 4, x1 = bx1 * 4, n = x1 - x0;
    span_.resize((size_t)n * 3);
    uint8_t *r = span_.data(), *g = r + n, *b = g + n;
    if (lut_.empty())
        reset_lut();
    const uint8_t *lut = lut_.data();
    uint64_t err = 0;
    for (uint32_t y = by0 * 4; y < by1 * 4; y++) {
        atlas_rgb_span(atlas, w, h, y, x0, x1, r, g, b);
        uint8_t *o = out + (size_t)(y - by0 * 4) * stride;
        uint32_t row_err = 0;   /* at most 1920 x 3 x 255^2 */
        for (uint32_t i = 0; i < n; i += 4, o += 3) {
            uint32_t v = 0;
            for (uint32_t k = 0; k < 4; k++) {
                const unsigned rr = r[i + k], gg = g[i + k], bb = b[i + k];
                unsigned q = lut[key18(rr, gg, bb)];
                if (q == 0xFF)
                    q = index_of((uint8_t)rr, (uint8_t)gg, (uint8_t)bb);
                v |= q << (6 * k);
                const int d0 = (int)rr - rgb_[q][0], d1 = (int)gg - rgb_[q][1], d2 = (int)bb - rgb_[q][2];
                row_err += (uint32_t)(d0 * d0 + d1 * d1 + d2 * d2);
            }
            o[0] = (uint8_t)v;
            o[1] = (uint8_t)(v >> 8);
            o[2] = (uint8_t)(v >> 16);
        }
        err += row_err;
    }
    return err;
}

unsigned palette_index(const uint8_t *indexes, uint32_t w, uint32_t x, uint32_t y)
{
    const uint8_t *p = indexes + (size_t)y * palette_texels_w(w) + x / 4 * 3;
    const uint32_t v = p[0] | p[1] << 8 | p[2] << 16;
    return (v >> (6 * (x % 4))) & 63;
}

void palette_rgb(const uint8_t *indexes, const uint8_t *palette_rgba, uint32_t w, uint32_t x, uint32_t y,
                 uint8_t rgb[3])
{
    const unsigned q = palette_index(indexes, w, x, y);
    for (int c = 0; c < 3; c++)
        rgb[c] = palette_rgba[4 * q + c];
}

}  // namespace crk
