/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Robert Nisipeanu */
/* codec_bench: the map's codecs on one picture, as the upload sees them:
 * the KiB a whole frame takes, PSNR against the picture (and on its strong
 * edges alone: route lines, text, arrows), and the encoding's time on this
 * machine. (ETC2, tried here once, came out below the packed blocks at the
 * same bytes, 37.4 against 38.9 dB on a real map, at 25 times the encoding
 * time, and was taken out.) Not a test: a measure, run by hand (make codec-bench), for
 * pictures taken from the car or the docs, e.g.
 *
 *   ffmpeg -i ../../docs/hud/cluster-map.jpg -vf crop=1096:864:0:0 \
 *          -f rawvideo -pix_fmt rgb24 /tmp/map.rgb
 *   build/host/codec_bench /tmp/map.rgb 1096 864
 *
 * The picture goes through the decoder's YUV 4:2:0 (full-range BT.601,
 * chroma the 2x2 mean) first, as the map's frames do. */
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

#include "../kit/block_pack.h"
#include "../kit/palette.h"
#include "../kit/yuv_atlas.h"

using namespace crk;

static double now_ms()
{
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
static uint8_t cl(double v) { return v < 0 ? 0 : v > 255 ? 255 : (uint8_t)std::lround(v); }

int main(int argc, char **argv)
{
    if (argc != 4) {
        std::fprintf(stderr, "usage: codec_bench picture.rgb width height (rgb24; width a multiple of 8, height of 4)\n");
        return 2;
    }
    const uint32_t w = (uint32_t)std::atoi(argv[2]), h = (uint32_t)std::atoi(argv[3]);
    if (!w || !h || w % 8 || h % 4) {
        std::fprintf(stderr, "codec_bench: width a multiple of 8, height of 4\n");
        return 2;
    }
    std::vector<uint8_t> rgb((size_t)w * h * 3);
    FILE *f = std::fopen(argv[1], "rb");
    if (!f || std::fread(rgb.data(), 1, rgb.size(), f) != rgb.size()) {
        std::fprintf(stderr, "codec_bench: cannot read %zu bytes from %s\n", rgb.size(), argv[1]);
        return 1;
    }
    std::fclose(f);
    std::vector<uint8_t> at((size_t)w * atlas_height(h));
    std::vector<double> U((size_t)w / 2 * (h / 2)), V(U.size());
    for (uint32_t y = 0; y < h; y++)
        for (uint32_t x = 0; x < w; x++) {
            const uint8_t *p = &rgb[((size_t)y * w + x) * 3];
            at[(size_t)y * w + x] = cl(0.299 * p[0] + 0.587 * p[1] + 0.114 * p[2]);
            const size_t c = (size_t)(y / 2) * (w / 2) + x / 2;
            U[c] += (-0.168736 * p[0] - 0.331264 * p[1] + 0.5 * p[2]) / 4;
            V[c] += (0.5 * p[0] - 0.418688 * p[1] - 0.081312 * p[2]) / 4;
        }
    for (uint32_t y = 0; y < h / 2; y++)
        for (uint32_t x = 0; x < w / 2; x++) {
            at[(size_t)(h + y) * w + x] = cl(U[(size_t)y * (w / 2) + x] + 128);
            at[(size_t)(h + y) * w + w / 2 + x] = cl(V[(size_t)y * (w / 2) + x] + 128);
        }
    /* strong edges: a luma gradient over 60 */
    std::vector<uint8_t> edge((size_t)w * h);
    auto lum = [&](uint32_t x, uint32_t y) {
        const uint8_t *p = &rgb[((size_t)y * w + x) * 3];
        return 0.299 * p[0] + 0.587 * p[1] + 0.114 * p[2];
    };
    for (uint32_t y = 1; y + 1 < h; y++)
        for (uint32_t x = 1; x + 1 < w; x++)
            edge[(size_t)y * w + x] = std::fabs(lum(x + 1, y) - lum(x - 1, y)) + std::fabs(lum(x, y + 1) - lum(x, y - 1)) > 60;
    auto psnr = [&](const std::vector<uint8_t> &out, bool edges) {
        double se = 0;
        size_t n = 0;
        for (size_t i = 0; i < (size_t)w * h; i++) {
            if (edges && !edge[i])
                continue;
            for (int c = 0; c < 3; c++) {
                const double d = (double)out[i * 3 + c] - rgb[i * 3 + c];
                se += d * d;
            }
            n++;
        }
        return n && se > 0 ? 10 * std::log10(255.0 * 255.0 / (se / (n * 3.0))) : 99.0;
    };
    std::vector<uint8_t> out((size_t)w * h * 3);
    auto line = [&](const char *name, size_t bytes, double ms, const char *more) {
        std::printf("  %-14s %8.1f %8.2f %8.2f %9.1f%s\n", name, bytes / 1024.0, psnr(out, false), psnr(out, true), ms, more);
    };
    std::printf("%s %ux%u, %zu edge pixels\n  %-14s %8s %8s %8s %9s\n", argv[1], w, h,
                (size_t)std::count(edge.begin(), edge.end(), 1), "codec", "KiB", "PSNR", "edges", "encode ms");
    const int runs = 5;
    atlas_to_rgb(at.data(), w, h, out.data());
    line("YUV420 exact", (size_t)w * h * 3 / 2, 0, "");

    std::vector<uint8_t> pk(block_bytes(w, h));
    double t = now_ms();
    for (int i = 0; i < runs; i++)
        pack_blocks(at.data(), w, h, pk.data(), 1);
    const double t_pk = (now_ms() - t) / runs;
    for (uint32_t y = 0; y < h; y++)
        for (uint32_t x = 0; x < w; x++)
            block_rgb(pk.data(), w, x, y, &out[((size_t)y * w + x) * 3]);
    line("packed 4bpp", pk.size(), t_pk, "");

    Palette pal;
    std::vector<uint8_t> ix(palette_bytes(w, h));
    t = now_ms();
    for (int i = 0; i < runs; i++)
        pal.fit(at.data(), w, h);
    const double t_fit = (now_ms() - t) / runs;
    t = now_ms();
    for (int i = 0; i < runs; i++)
        pal.pack_rect(at.data(), w, h, 0, 0, w / 4, h / 4, ix.data(), palette_texels_w(w));
    const double t_pal = (now_ms() - t) / runs;
    for (uint32_t y = 0; y < h; y++)
        for (uint32_t x = 0; x < w; x++)
            palette_rgb(ix.data(), pal.rgba(), w, x, y, &out[((size_t)y * w + x) * 3]);
    char more[80];
    std::snprintf(more, sizeof more, "  (fit %.1f ms, %u colours)", t_fit, pal.size());
    line("palette 6bpp", ix.size() + kPaletteTextureBytes, t_pal, more);

    return 0;
}
