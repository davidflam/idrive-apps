/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Robert Nisipeanu */
/* The map as 64-colour palette indexes, 6 bits a pixel, for a persistent R8
 * Texture2DBuffer and a 64x1 RGBA8 palette (VideoConfig palette).
 *
 * The palette is adaptive: fit() makes it from the picture itself (every
 * other pixel of every other row, their colours in a histogram of 6 bits a
 * channel, each bin's mean colour, the bins clustered into 64 by weighted
 * k-means), so it follows the map's day and night colours, its route and
 * its icons. A pixel's index is the nearest palette colour to its RGB (as
 * the atlas shader draws it), looked up in a table of 64x64x64 entries filled
 * as colours come.
 *
 * Indexes go 4 pixels to 3 bytes: pixels 4g .. 4g + 3 of a row are bytes 3g
 * .. 3g + 2, read as b0 | b1 << 8 | b2 << 16, pixel 4g + k in bits 6k .. 6k
 * + 5. The buffer is (w / 4 * 3) x h R8 texels; a 1920x720 map is 1440x720,
 * 1,036,800 B, half its 4:2:0 atlas. The writer's unit is a 4x4 block of
 * pixels: 3 bytes by 4 rows. */
#ifndef CRK_PALETTE_H
#define CRK_PALETTE_H

#include <stddef.h>
#include <stdint.h>
#include <vector>
#include <string>

namespace crk {

static const unsigned kPaletteColours = 64;

/* GLSL ES 1.00 fragment shader drawing the indexes: u_image the R8 index
 * buffer, u_palette the 64x1 RGBA8 palette, both sampled nearest; u_size the
 * picture's w x h; u_opacity as the atlas shader's. */
extern const char *const kPaletteFragmentShader;
std::string map_palette_shader(bool motion, bool upscale);

inline uint32_t palette_texels_w(uint32_t w) { return w / 4 * 3; }
inline size_t palette_bytes(uint32_t w, uint32_t h) { return (size_t)palette_texels_w(w) * h; }
/* The palette texture's bytes: 64 RGBA8 texels. */
static const size_t kPaletteTextureBytes = kPaletteColours * 4;

class Palette {
public:
    Palette();
    /* Made anew from the w x h picture of a w x atlas_height(h) atlas. */
    void fit(const uint8_t *atlas, uint32_t w, uint32_t h);
    /* Made from these colours (n of them, at most 64, RGB), for tests. */
    void set(const uint8_t *rgb, unsigned n);
    bool empty() const { return n_ == 0; }
    unsigned size() const { return n_; }
    /* The palette texture: 64 RGBA8 texels, unused ones black. */
    const uint8_t *rgba() const { return rgba_; }
    /* The histogram bins the last fit clustered. */
    size_t bins() const { return bins_; }

    /* The indexes of blocks bx0 .. bx1 - 1 of block rows by0 .. by1 - 1, the
     * byte of pixel row by * 4 + j, column bx * 3 + i at out + (by - by0) * 4 *
     * stride + j * stride + (bx - bx0) * 3 + i. Returns the squared error of
     * those pixels against their palette colours, summed over the channels. */
    uint64_t pack_rect(const uint8_t *atlas, uint32_t w, uint32_t h, uint32_t bx0, uint32_t by0, uint32_t bx1,
                       uint32_t by1, uint8_t *out, size_t stride);
    /* The nearest colour's index. */
    uint8_t index_of(uint8_t r, uint8_t g, uint8_t b);

private:
    void reset_lut();
    unsigned n_ = 0;
    uint8_t rgb_[kPaletteColours][3];
    uint8_t rgba_[kPaletteColours * 4];
    std::vector<uint8_t> lut_;   /* 64x64x64, 0xFF: not looked up yet */
    std::vector<uint8_t> span_;  /* a row's RGB planes */
    size_t bins_ = 0;
};

/* The palette's motion features (VideoParams scroll, smooth, fovea), one
 * shader for any of them, kPaletteFragmentShader's indexes read otherwise:
 * - u_roll: the texel row frame row 0 is written at; frame row r is at
 *   texel row (r + u_roll) mod h, so a picture that moved down by dy rows
 *   is written as the rows it gained, u_roll less dy (scroll);
 * - u_glide: the picture drawn that many rows lower down the frame, rounded
 *   to a row (screen row s shows frame row s + glide, the rows past the
 *   frame's foot from its top): animated by the renderer from a scroll's dy
 *   to 0, the picture slides into place (smooth);
 * - u_fovea: columns [x, y) drawn from u_image; the others from u_half, the
 *   indexes of the picture at half size ((w / 2) / 4 * 3 x h / 2 texels,
 *   its rows rolled by u_roll / 2), each of its pixels 2x2 (fovea).
 * u_roll even; u_fovea multiples of 8; (0, w): no half. */
extern const char *const kPaletteMotionFragmentShader;

/* The motion shader drawn larger than its picture (VideoParams upscale):
 * the same uniforms, each screen pixel mixed from the four texels round
 * its place, bilinear, where the plain shaders take the nearest one. */
extern const char *const kPaletteUpscaleFragmentShader;
/* The rows a picture moved down (up: negative) from prev to cur, even, at
 * most max either way, or 0: their luma compared over the middle of the
 * picture (columns w * 3/10 to 7/10, rows h * 3/20 to 17/20, every 8th
 * column, every other row), the shift kept only when it matches far
 * better than none (its mean difference at most 6 levels, and at most
 * 0.6 of none's). Both w x atlas_height(h) atlases. */
int scroll_estimate(const uint8_t *prev, const uint8_t *cur, uint32_t w, uint32_t h, int max);
/* The atlas's picture rolled down by dy rows (even; negative: up), the rows
 * past its foot coming in at its top: luma rows by dy, chroma rows by
 * dy / 2. */
void roll_atlas(uint8_t *atlas, uint32_t w, uint32_t h, int dy, std::vector<uint8_t> *scratch);
/* The w x h picture at half size, (w / 2) x atlas_height(h / 2) at out:
 * each luma and chroma sample the mean of 2x2. w a multiple of 8, h of 4. */
void half_atlas(const uint8_t *atlas, uint32_t w, uint32_t h, uint8_t *out);
/* CPU twin of kPaletteMotionFragmentShader at screen pixel (x, y). */
void palette_motion_rgb(const uint8_t *indexes, const uint8_t *half, const uint8_t *palette_rgba, uint32_t w,
                        uint32_t h, uint32_t roll, uint32_t glide, uint32_t fx0, uint32_t fx1, uint32_t x, uint32_t y,
                        uint8_t rgb[3]);

/* CPU twin of kPaletteUpscaleFragmentShader drawn on a qw x qh quad, at
 * screen pixel (sx, sy) (within a level of the GPU's rounding). */
void palette_upscale_rgb(const uint8_t *indexes, const uint8_t *half, const uint8_t *palette_rgba, uint32_t w,
                         uint32_t h, uint32_t roll, uint32_t glide, uint32_t fx0, uint32_t fx1, uint32_t qw,
                         uint32_t qh, uint32_t sx, uint32_t sy, uint8_t rgb[3]);
/* CPU twin of kPaletteFragmentShader: the RGB it draws at pixel (x, y). */
void palette_rgb(const uint8_t *indexes, const uint8_t *palette_rgba, uint32_t w, uint32_t x, uint32_t y,
                 uint8_t rgb[3]);
/* Pixel (x, y)'s index. */
unsigned palette_index(const uint8_t *indexes, uint32_t w, uint32_t x, uint32_t y);

}  // namespace crk

#endif
