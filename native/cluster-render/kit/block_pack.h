/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Robert Nisipeanu */
/* The map packed in 4x4 blocks, two colours each, for a persistent RGBA8
 * Texture2DBuffer (VideoConfig pan_blocks).
 *
 * The cluster takes no compressed texture format in a Texture2DBuffer
 * (createTexture2DBuffer refuses them), so the packing is our own, in an
 * ordinary RGBA8 buffer, unpacked by the fragment shader. Each 4x4 block of
 * the w x h picture is 8 bytes: two RGB565 endpoints c0 and c1 (bytes 0-1
 * and 2-3, little endian) and sixteen 2-bit selectors (bytes 4-7, one byte
 * a row, the left pixel in the low bits). A selector picks c0, c1,
 * (2 c0 + c1) / 3 or (c0 + 2 c1) / 3. The buffer is (w / 2) x (h / 4) RGBA8
 * texels: block (bx, by) is texels (2 bx, by), the endpoints, and
 * (2 bx + 1, by), the selectors; a 1088x480 map is 544x120, 261,120 B a
 * frame, a third of the R8 atlas.
 *
 * The packer reads the 4:2:0 atlas (yuv_atlas.h), turns it to RGB with the
 * atlas shader's own chroma siting and matrix (so the colours are what the
 * atlas path shows), and fits each block cheaply: the darkest and lightest
 * pixels as endpoints, the selectors by each pixel's place between them, one
 * least-squares refit of the endpoints for those selectors, the selectors
 * again. On the car's Waze capture that comes within 0.2 dB of a principal-
 * axis fit with two refits. */
#ifndef CRK_BLOCK_PACK_H
#define CRK_BLOCK_PACK_H

#include <stddef.h>
#include <stdint.h>
#include <cstdlib>
#include <memory>
#include <vector>
#include <string>

#ifndef CR_MAP_TEMPORAL
#define CR_MAP_TEMPORAL 0
#endif

#if CR_MAP_TEMPORAL != 0 && CR_MAP_TEMPORAL != 1
#error "CR_MAP_TEMPORAL must be 0 or 1"
#endif

namespace crk {

/* GLSL ES 1.00 fragment shader drawing the packed buffer: u_image the
 * buffer, sampled nearest; u_size the picture's w x h; u_opacity as the
 * atlas shader's. Bytes come back exactly from the RGBA8 texels as
 * floor(s * 255 + 0.5) in highp floats, a selector byte at a time. */
extern const char *const kBlockFragmentShader;
/* The same picture sharpened: each pixel decoded with its four neighbours
 * and put through contrast-adaptive sharpening (CAS, sharpness 0.6), for a
 * map drawn at its own size (VideoConfig sharpen). Same uniforms. */
extern const char *const kBlockSharpFragmentShader;
extern const char *const kMapLookup;
std::string map_block_shader(bool sharpen = false);
extern const char *const kMapVertex300;
std::string map_block_shader300(bool sharpen);

/* The buffer's size for a w x h picture (both multiples of 4). */
inline uint32_t block_texels_w(uint32_t w) { return w / 2; }
inline uint32_t block_texels_h(uint32_t h) { return h / 4; }
inline size_t block_bytes(uint32_t w, uint32_t h) { return (size_t)w / 4 * (h / 4) * 8; }

// Accumulated per worker, merged once per slice under the pool lock.
struct PackStats {
    uint64_t flat = 0, two = 0, luma = 0, rgb = 0, tail = 0, batched = 0, cached = 0;
    // RGB blocks handled by the fused uniform shortcut or the general fit.
    // The portable and narrow-tail paths are general fits.
    uint64_t rgb_flat = 0, rgb_fit = 0;
    void add(const PackStats &s) {
        flat += s.flat;
        two += s.two;
        luma += s.luma;
        rgb += s.rgb;
        tail += s.tail;
        batched += s.batched;
        cached += s.cached;
        rgb_flat += s.rgb_flat;
        rgb_fit += s.rgb_fit;
    }
};

/* An optional exact cache of expensive RGB block fits. Each direct-mapped
 * entry occupies one cache line: the 48 post-conversion RGB bytes, the eight
 * packed bytes and a signature. Caller and helper use independent halves,
 * avoiding synchronization and false sharing. Configure it before packing;
 * resizing while a pack is active is unsupported. */
class BlockCache {
public:
    BlockCache();
    ~BlockCache();
    BlockCache(const BlockCache &) = delete;
    BlockCache &operator=(const BlockCache &) = delete;

    // 0 disables the cache. Supported sizes are 1, 4, 16, 32, 64 and 128 MiB.
    bool set_mib(unsigned mib);
    size_t bytes() const { return count_ * 64; }
    void clear();
    uint64_t hits() const { return lanes_[0].hits + lanes_[1].hits; }
    uint64_t probes() const { return lanes_[0].probes + lanes_[1].probes; }

    bool lookup(const uint8_t rgb[48], uint8_t packed[8], unsigned lane = 0, uint64_t *key = nullptr);
    void remember(const uint8_t rgb[48], const uint8_t packed[8], unsigned lane = 0, uint64_t key = 0);

private:
    // Keep the counters written by different cores at least a line apart,
    // without requiring over-aligned C++14 allocation of the object.
    struct Lane {
        uint64_t hits = 0, probes = 0;
        uint8_t padding[64];
    } lanes_[2];
    std::unique_ptr<uint8_t, decltype(&std::free)> storage_{nullptr, std::free};
    uint8_t *base_ = nullptr;
    size_t count_ = 0;
    uint8_t *entry(uint64_t hash, unsigned lane) const
    {
        const size_t half = count_/2;
        return base_ + 64 * (lane*half + (hash & (half-1)));
    }
};

// Aligned regions around a sampled 4x4 block in the current packed picture.
struct RegionStats {
    struct Size {
        uint64_t samples = 0, flat = 0, within2 = 0, within4 = 0, within8 = 0, repeat = 0;
    };
    Size sizes[3]{};  // 4x4, 8x8, 16x16
    void sample(const uint8_t *packed, unsigned w, unsigned h, unsigned bx, unsigned by);
};

// Diagnostic only. Store disjoint ranges so each block needs at most one fit.
struct ChromaStats {
    struct Bin {
        uint64_t count = 0, identical = 0, abs_error = 0, over8 = 0;
    };
    Bin bins[5]{};  // 0, 1, 2, 3-4, 5-8
    uint64_t sampled = 0, same = 0, near2 = 0, near4 = 0;
    void sample(const uint8_t *atlas, unsigned w, unsigned h, unsigned bx, unsigned by,
                const uint8_t *packed, const uint8_t *previous);
};

/* The packer deliberately uses at most the caller and one persistent helper.
 * More runnable workers increased run-queue delay on the four-core head unit. */
constexpr unsigned kMaxPackThreads = 2;

// Charge a dispatch to the dual policy even if the caller wins every
// claim. A failed thread creation is a serial call. Counts are block rows.
struct PackRun {
    unsigned threads = 1;
    unsigned caller_rows = 0, helper_rows = 0;
    unsigned chunk_rows = 1;
    uint64_t elapsed_us = 0, join_us = 0, helper_cpu_us = 0, helper_wait_us = 0;
};

/* Packs the w x h picture of a w x atlas_height(h) atlas into out
 * (block_bytes(w, h)), its block rows split between at most `threads`
 * participants, capped by kMaxPackThreads. */
void pack_blocks(const uint8_t *atlas, uint32_t w, uint32_t h, uint8_t *out, unsigned threads, PackStats *stats = nullptr);
/* The same on one thread without SSE2, which pack_blocks equals byte for
 * byte. */
void pack_blocks_scalar(const uint8_t *atlas, uint32_t w, uint32_t h, uint8_t *out);
/* Fit mask entries equal to 1, keeping unchanged (0) and copied (2) blocks. */
void pack_marked(const uint8_t *atlas, uint32_t w, uint32_t h, const uint8_t *mask,
                 uint8_t *out, unsigned threads, PackStats *stats = nullptr, bool batch = false,
                 PackRun *run = nullptr, unsigned contention = 0, uint64_t work_blocks = 0,
                 BlockCache *cache = nullptr);
// Synchronous, disjoint ranges of native map block rows. The pool may
// withdraw a late offer and finish on the caller. No nested dispatch.
using MapRowFn = void (*)(void *, unsigned, unsigned);
void run_map_rows(MapRowFn fn, void *context, PackRun &run);
void pack_motion_rows(const uint8_t *atlas, const uint8_t *mask, uint8_t *out, unsigned first, unsigned end);
/* Fast transient encoder for the 1920x720 native map. Fit mask entries
 * equal to 1, preserving all other output blocks. `simd = false` selects
 * the independent scalar reference used by host tests. */
void pack_map_motion(const uint8_t *atlas, const uint8_t *mask, uint8_t *out, bool simd = true);
/* Blocks bx0 .. bx1 - 1 x by0 .. by1 - 1 alone, row by row into out
 * ((bx1 - bx0) * (by1 - by0) * 8 bytes): the bytes pack_blocks gives them,
 * which is texel rect (2 bx0, by0, 2 (bx1 - bx0), by1 - by0) of the buffer. */
void pack_block_rect(const uint8_t *atlas, uint32_t w, uint32_t h, uint32_t bx0, uint32_t by0, uint32_t bx1,
                     uint32_t by1, uint8_t *out, PackStats *stats = nullptr);
/* Whether block (bx, by) packs otherwise from atlas a than from b: a byte it
 * is made from differs (its 4x4 luma, and the chroma around it that the
 * atlas shader's siting reaches). */
bool block_differs(const uint8_t *a, const uint8_t *b, uint32_t w, uint32_t h, uint32_t bx, uint32_t by);

/* The RGB the atlas shader draws at every pixel, as the packer sees it:
 * w x h x 3 bytes into out. */
void atlas_to_rgb(const uint8_t *atlas, uint32_t w, uint32_t h, uint8_t *out);
/* The same without SSE2, which atlas_to_rgb equals byte for byte. */
void atlas_to_rgb_scalar(const uint8_t *atlas, uint32_t w, uint32_t h, uint8_t *out);

/* Row y, columns x0 .. x1 - 1 (both even), as atlas_to_rgb gives them, into
 * the planes r, g and b (x1 - x0 bytes each). */
void atlas_rgb_span(const uint8_t *atlas, uint32_t w, uint32_t h, uint32_t y, uint32_t x0, uint32_t x1, uint8_t *r,
                    uint8_t *g, uint8_t *b);

/* CPU twin of kBlockFragmentShader: the RGB it draws at pixel (x, y). */
void block_rgb(const uint8_t *packed, uint32_t w, uint32_t x, uint32_t y, uint8_t rgb[3]);
/* CPU twin of kBlockSharpFragmentShader at pixel (x, y) of the w x h picture. */
void block_rgb_sharp(const uint8_t *packed, uint32_t w, uint32_t h, uint32_t x, uint32_t y, uint8_t rgb[3]);

}  // namespace crk

#endif
