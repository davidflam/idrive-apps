/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Robert Nisipeanu */
/* The packed map's shaders (kit/block_pack.h) drawn by a GLES 2 context on
 * the host (Mesa's software renderer, through EGL loaded at run time): a
 * packed picture drawn at its own size with kBlockFragmentShader and with
 * kBlockSharpFragmentShader, pixel for pixel against their CPU twins
 * block_rgb and block_rgb_sharp. Skipped, and says so, where the host has
 * no EGL; failed instead with CR_REQUIRE_GL set (CI). */
#include <dlfcn.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "block_pack.h"
#include "palette.h"
#include "../src/map_upload.h"
#include "yuv_atlas.h"

namespace {

int failures = 0;

void ok(const char *what, bool good)
{
    std::printf("%s %s\n", good ? "ok  " : "FAIL", what);
    failures += !good;
}

typedef void *(*GetProc)(const char *);
GetProc get_proc = nullptr;

template <typename F> F gl(const char *name) { return (F)get_proc(name); }

bool context(std::string *why)
{
    void *egl = dlopen("libEGL.so.1", RTLD_NOW);
    if (!egl) {
        *why = "no libEGL.so.1";
        return false;
    }
    get_proc = (GetProc)dlsym(egl, "eglGetProcAddress");
    typedef void *Display;
    auto platform_display = (Display(*)(unsigned, void *, const int *))get_proc("eglGetPlatformDisplayEXT");
    auto initialize = (unsigned (*)(Display, int *, int *))dlsym(egl, "eglInitialize");
    auto bind_api = (unsigned (*)(unsigned))dlsym(egl, "eglBindAPI");
    auto choose = (unsigned (*)(Display, const int *, void **, int, int *))dlsym(egl, "eglChooseConfig");
    auto create = (void *(*)(Display, void *, void *, const int *))dlsym(egl, "eglCreateContext");
    auto make_current = (unsigned (*)(Display, void *, void *, void *))dlsym(egl, "eglMakeCurrent");
    Display d = platform_display ? platform_display(0x31DD /* EGL_PLATFORM_SURFACELESS_MESA */, nullptr, nullptr)
                                 : nullptr;
    int major = 0, minor = 0;
    if (!d || !initialize || !initialize(d, &major, &minor)) {
        *why = "no surfaceless EGL display";
        return false;
    }
    bind_api(0x30A0 /* EGL_OPENGL_ES_API */);
    const int config_attrs[] = {0x3040 /* EGL_RENDERABLE_TYPE */, 4 /* EGL_OPENGL_ES2_BIT */, 0x3038};
    void *config = nullptr;
    int n = 0;
    choose(d, config_attrs, &config, 1, &n);
    const int es2_attrs[] = {0x3098 /* EGL_CONTEXT_CLIENT_VERSION */, 2, 0x3038};
    void *c = create(d, n ? config : nullptr, nullptr, es2_attrs);
    if (!c || !make_current(d, nullptr, nullptr, c)) {
        *why = "no GLES 2 context";
        return false;
    }
    return true;
}

const unsigned GL_FRAGMENT_SHADER = 0x8B30, GL_VERTEX_SHADER = 0x8B31, GL_COMPILE_STATUS = 0x8B81,
               GL_LINK_STATUS = 0x8B82, GL_TEXTURE_2D = 0x0DE1, GL_RGBA = 0x1908, GL_UNSIGNED_BYTE = 0x1401,
               GL_TEXTURE_MIN_FILTER = 0x2801, GL_TEXTURE_MAG_FILTER = 0x2800, GL_TEXTURE_WRAP_S = 0x2802,
               GL_TEXTURE_WRAP_T = 0x2803, GL_NEAREST = 0x2600, GL_CLAMP_TO_EDGE = 0x812F,
               GL_FRAMEBUFFER = 0x8D40, GL_COLOR_ATTACHMENT0 = 0x8CE0, GL_FRAMEBUFFER_COMPLETE = 0x8CD5,
               GL_COLOR_BUFFER_BIT = 0x4000, GL_FLOAT = 0x1406, GL_TRIANGLES = 0x0004,
               GL_UNPACK_ALIGNMENT = 0x0CF5, GL_PACK_ALIGNMENT = 0x0D05;

/* The service's quad vertex shader (src/compositor.cpp kQuadVertexShader). */
const char *const kQuadVs = R"(#version 100
attribute vec2 a_position;
uniform mat4 u_mvp;
varying vec2 v_uv;
void main() {
    v_uv = vec2(a_position.x, 1.0 - a_position.y);
    gl_Position = u_mvp * vec4(a_position, 0.0, 1.0);
})";

unsigned shader(unsigned kind, const char *src)
{
    const unsigned s = gl<unsigned (*)(unsigned)>("glCreateShader")(kind);
    gl<void (*)(unsigned, int, const char *const *, const int *)>("glShaderSource")(s, 1, &src, nullptr);
    gl<void (*)(unsigned)>("glCompileShader")(s);
    int good = 0;
    gl<void (*)(unsigned, unsigned, int *)>("glGetShaderiv")(s, GL_COMPILE_STATUS, &good);
    if (!good) {
        char log[1024] = {};
        gl<void (*)(unsigned, int, int *, char *)>("glGetShaderInfoLog")(s, sizeof log, nullptr, log);
        std::printf("     %s\n", log);
    }
    return good ? s : 0;
}

unsigned texture(int tw, int th, const void *px, unsigned format = 0x1908)
{
    unsigned t = 0;
    gl<void (*)(int, unsigned *)>("glGenTextures")(1, &t);
    gl<void (*)(unsigned, unsigned)>("glBindTexture")(GL_TEXTURE_2D, t);
    gl<void (*)(unsigned, int)>("glPixelStorei")(GL_UNPACK_ALIGNMENT, 1);
    gl<void (*)(unsigned, int, int, int, int, int, unsigned, unsigned, const void *)>("glTexImage2D")(
        GL_TEXTURE_2D, 0, (int)format, tw, th, 0, format, GL_UNSIGNED_BYTE, px);
    auto param = gl<void (*)(unsigned, unsigned, int)>("glTexParameteri");
    param(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    param(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    param(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    param(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return t;
}

/* The packed buffer of a w x h picture drawn w x h with fs: RGB rows from the
 * top, empty when the program does not build. */
struct Motion {
    const std::vector<uint8_t> *half = nullptr;   /* palette_texels_w(w / 2) x h / 2 indexes */
    float roll = 0, glide = 0, fx0 = 0, fx1 = 0;
};

std::vector<uint8_t> draw(const char *fs_src, const std::vector<uint8_t> &packed, int w, int h,
                          const uint8_t *palette = nullptr, const Motion *motion = nullptr, int qw = 0, int qh = 0,
                          float indexed = 0, bool side_indexed = false)
{
    if (!qw || !qh) {   /* drawn the picture's size unless a quad size is given */
        qw = w;
        qh = h;
    }
    const bool es3 = !std::strncmp(fs_src, "#version 300 es", 15);
    const unsigned vs = shader(GL_VERTEX_SHADER, es3 ? crk::kMapVertex300 : kQuadVs);
    const unsigned fs = shader(GL_FRAGMENT_SHADER, fs_src);
    if (!vs || !fs)
        return {};
    const unsigned prog = gl<unsigned (*)()>("glCreateProgram")();
    gl<void (*)(unsigned, unsigned)>("glAttachShader")(prog, vs);
    gl<void (*)(unsigned, unsigned)>("glAttachShader")(prog, fs);
    gl<void (*)(unsigned, unsigned, const char *)>("glBindAttribLocation")(prog, 0, "a_position");
    gl<void (*)(unsigned)>("glLinkProgram")(prog);
    int linked = 0;
    gl<void (*)(unsigned, unsigned, int *)>("glGetProgramiv")(prog, GL_LINK_STATUS, &linked);
    if (!linked)
        return {};
    gl<void (*)(unsigned)>("glUseProgram")(prog);
    auto loc = [&](const char *name) { return gl<int (*)(unsigned, const char *)>("glGetUniformLocation")(prog, name); };
    const unsigned target = texture(qw, qh, nullptr);
    unsigned fbo = 0;
    gl<void (*)(int, unsigned *)>("glGenFramebuffers")(1, &fbo);
    gl<void (*)(unsigned, unsigned)>("glBindFramebuffer")(GL_FRAMEBUFFER, fbo);
    gl<void (*)(unsigned, unsigned, unsigned, unsigned, int)>("glFramebufferTexture2D")(
        GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, target, 0);
    if (gl<unsigned (*)(unsigned)>("glCheckFramebufferStatus")(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        return {};
    if (motion) {   /* the half-size indexes on unit 2 */
        gl<void (*)(unsigned)>("glActiveTexture")(0x84C2 /* GL_TEXTURE2 */);
        texture((int)crk::palette_texels_w((uint32_t)w / 2), h / 2, motion->half->data(), 0x1909);
        gl<void (*)(unsigned)>("glActiveTexture")(0x84C0);
        gl<void (*)(int, int)>("glUniform1i")(loc("u_half"), 2);
        gl<void (*)(int, float)>("glUniform1f")(loc("u_roll"), motion->roll);
        gl<void (*)(int, float)>("glUniform1f")(loc("u_glide"), motion->glide);
        gl<void (*)(int, float, float)>("glUniform2f")(loc("u_fovea"), motion->fx0, motion->fx1);
    }
    if (palette) {   /* the indexes as R8 (GL_LUMINANCE: .r is the byte) on unit 0, the palette on 1 */
        gl<void (*)(unsigned)>("glActiveTexture")(0x84C1 /* GL_TEXTURE1 */);
        texture((int)crk::kPaletteColours, 1, palette);
        gl<void (*)(unsigned)>("glActiveTexture")(0x84C0 /* GL_TEXTURE0 */);
        texture((int)crk::palette_texels_w((uint32_t)w), h, packed.data(), 0x1909 /* GL_LUMINANCE */);
        gl<void (*)(int, int)>("glUniform1i")(loc("u_palette"), 1);
    } else {
        texture((int)crk::block_texels_w((uint32_t)w), (int)crk::block_texels_h((uint32_t)h), packed.data());
    }
    gl<void (*)(int, float)>("glUniform1f")(loc("u_indexed"), indexed);
    gl<void (*)(int, float)>("glUniform1f")(loc("u_side_indexed"), side_indexed ? 1.f : 0.f);
    const float mvp[16] = {2, 0, 0, 0, 0, 2, 0, 0, 0, 0, 1, 0, -1, -1, 0, 1};
    gl<void (*)(int, int, unsigned char, const float *)>("glUniformMatrix4fv")(loc("u_mvp"), 1, 0, mvp);
    gl<void (*)(int, int)>("glUniform1i")(loc("u_image"), 0);
    gl<void (*)(int, float, float)>("glUniform2f")(loc("u_size"), (float)w, (float)h);
    gl<void (*)(int, float)>("glUniform1f")(loc("u_opacity"), 1.0f);
    gl<void (*)(int, int, int, int)>("glViewport")(0, 0, qw, qh);
    gl<void (*)(float, float, float, float)>("glClearColor")(0, 0, 0, 0);
    gl<void (*)(unsigned)>("glClear")(GL_COLOR_BUFFER_BIT);
    const float quad[12] = {0, 0, 1, 0, 0, 1, 0, 1, 1, 0, 1, 1};
    gl<void (*)(unsigned, int, unsigned, unsigned char, int, const void *)>("glVertexAttribPointer")(0, 2, GL_FLOAT, 0, 0,
                                                                                                   quad);
    gl<void (*)(unsigned)>("glEnableVertexAttribArray")(0);
    gl<void (*)(unsigned, int, int)>("glDrawArrays")(GL_TRIANGLES, 0, 6);
    std::vector<uint8_t> px((size_t)qw * qh * 4), rgb((size_t)qw * qh * 3);
    gl<void (*)(unsigned, int)>("glPixelStorei")(GL_PACK_ALIGNMENT, 1);
    gl<void (*)(int, int, int, int, unsigned, unsigned, void *)>("glReadPixels")(0, 0, qw, qh, GL_RGBA, GL_UNSIGNED_BYTE,
                                                                                  px.data());
    for (int y = 0; y < qh; y++)   /* GL's rows from the bottom */
        for (int x = 0; x < qw; x++)
            std::memcpy(&rgb[((size_t)y * qw + x) * 3], &px[((size_t)(qh - 1 - y) * qw + x) * 4], 3);
    return rgb;
}

/* Largest channel difference between the drawn picture and the twin's. */
template <typename Twin> int worst(const std::vector<uint8_t> &drawn, int w, int h, Twin twin)
{
    int d = 0;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            uint8_t o[3];
            twin((uint32_t)x, (uint32_t)y, o);
            for (int c = 0; c < 3; c++)
                d = std::max(d, std::abs(o[c] - drawn[((size_t)y * w + x) * 3 + c]));
        }
    return d;
}

#if CR_MAP_TEMPORAL
std::vector<uint8_t> temporal_texture(const std::vector<uint8_t> &direct)
{
    constexpr size_t blocks = 480 * 180;
    std::vector<uint8_t> coded(direct.size());
    std::map<uint32_t, uint16_t> endpoints, patterns;
    std::map<uint64_t, uint16_t> records;
    std::vector<uint16_t> block_record(blocks);
    auto id = [](auto &table, auto key) {
        const auto found = table.find(key);
        if (found != table.end())
            return found->second;
        const uint16_t next = (uint16_t)table.size();
        table.emplace(key, next);
        return next;
    };
    auto put16 = [&coded](size_t at, uint16_t value) {
        coded[at] = uint8_t(value);
        coded[at + 1] = uint8_t(value >> 8);
    };
    for (size_t n = 0; n < blocks; ++n) {
        uint32_t endpoint, pattern;
        std::memcpy(&endpoint, direct.data() + 8*n, 4);
        std::memcpy(&pattern, direct.data() + 8*n + 4, 4);
        const uint16_t e = id(endpoints, endpoint), s = id(patterns, pattern);
        block_record[n] = id(records, uint64_t(e) | uint64_t(s) << 32);
    }
    for (const auto &entry : endpoints)
        std::memcpy(coded.data() + (110 * 960 + entry.second) * 4, &entry.first, 4);
    for (const auto &entry : patterns)
        std::memcpy(coded.data() + (128 * 960 + entry.second) * 4, &entry.first, 4);
    for (const auto &entry : records) {
        const size_t at = (58 * 960 + entry.second) * 4;
        put16(at, uint16_t(entry.first));
        put16(at + 2, uint16_t(entry.first >> 32));
    }
    for (uint16_t record = 0; record < std::min<size_t>(192, records.size()); ++record)
        put16(10800 + 2*record, record);
    size_t local = 0;
    for (size_t first = 0; first < blocks; first += 32) {
        uint16_t first_id = 0;
        for (size_t n = first; n < first + 32; ++n)
            if (block_record[n] >= 192) {
                first_id = block_record[n];
                break;
            }
        put16(4 * (first / 32), first_id);
        put16(4 * (first / 32) + 2, uint16_t(local));
        std::map<uint16_t, uint8_t> codes;
        for (size_t n = first; n < first + 32; ++n) {
            const uint16_t record = block_record[n];
            if (record < 192) {
                coded[11520 + n] = uint8_t(record);
                continue;
            }
            if (record >= first_id && record < first_id + 32) {
                coded[11520 + n] = uint8_t(192 + record - first_id);
                continue;
            }
            auto found = codes.find(record);
            if (found == codes.end()) {
                const uint8_t code = uint8_t(224 + codes.size());
                found = codes.emplace(record, code).first;
                put16(97920 + 2*local++, record);
            }
            coded[11520 + n] = found->second;
        }
    }
    return coded;
}
#endif

}  // namespace

int main()
{
    std::string why;
    if (!context(&why)) {
        if (std::getenv("CR_REQUIRE_GL")) {
            std::printf("FAIL block GL: %s, and CR_REQUIRE_GL is set\n", why.c_str());
            return 1;
        }
        std::printf("skip block_gl_check: %s: the block shaders are not drawn on this host\n", why.c_str());
        return 0;
    }
    /* A map-like 64 x 32 picture: a light ground, dark lines a pixel wide
     * and coloured blocks, so the blocks hold two colours and edges. */
    const uint32_t W = 64, H = 32;
    std::vector<uint8_t> atlas((size_t)W * H * 3 / 2);
    for (uint32_t y = 0; y < H; y++)
        for (uint32_t x = 0; x < W; x++)
            atlas[(size_t)y * W + x] = (uint8_t)(x % 7 == 3 || y % 5 == 1 ? 40 : 200 + (x * 3 + y) % 40);
    for (uint32_t y = 0; y < H / 2; y++)
        for (uint32_t x = 0; x < W / 2; x++) {
            atlas[(size_t)W * H + (size_t)y * W + x] = (uint8_t)(100 + (x * 9) % 60);          /* U */
            atlas[(size_t)W * H + (size_t)y * W + W / 2 + x] = (uint8_t)(150 - (y * 7) % 50);  /* V */
        }
    std::vector<uint8_t> packed(crk::block_bytes(W, H));
    crk::pack_blocks(atlas.data(), W, H, packed.data(), 1);

    const std::vector<uint8_t> plain = draw(crk::kBlockFragmentShader, packed, W, H);
    ok("block GL: kBlockFragmentShader compiled, linked and drawn", !plain.empty());
    if (!plain.empty()) {
        const int d = worst(plain, W, H, [&](uint32_t x, uint32_t y, uint8_t o[3]) { crk::block_rgb(packed.data(), W, x, y, o); });
        char name[96];
        std::snprintf(name, sizeof name, "block GL: the plain shader draws block_rgb (worst %d)", d);
        ok(name, d <= 1);
    }
    const std::vector<uint8_t> sharp = draw(crk::kBlockSharpFragmentShader, packed, W, H);
    ok("block GL: kBlockSharpFragmentShader compiled, linked and drawn", !sharp.empty());
    if (!sharp.empty()) {
        const int d = worst(sharp, W, H, [&](uint32_t x, uint32_t y, uint8_t o[3]) {
            crk::block_rgb_sharp(packed.data(), W, H, x, y, o);
        });
        char name[96];
        std::snprintf(name, sizeof name, "block GL: the sharp shader draws block_rgb_sharp (worst %d)", d);
        ok(name, d <= 1);
        bool differs = false;
        for (size_t i = 0; i < sharp.size() && !plain.empty(); i++)
            differs = differs || sharp[i] != plain[i];
        ok("block GL: the sharp shader changes the picture", differs);
    }
    /* the palette: a map-like picture's indexes, every pixel as the twin */
    crk::Palette pal;
    pal.fit(atlas.data(), W, H);
    std::vector<uint8_t> idx(crk::palette_bytes(W, H));
    pal.pack_rect(atlas.data(), W, H, 0, 0, W / 4, H / 4, idx.data(), crk::palette_texels_w(W));
    const std::vector<uint8_t> pd = draw(crk::kPaletteFragmentShader, idx, W, H, pal.rgba());
    ok("block GL: kPaletteFragmentShader compiled, linked and drawn", !pd.empty());
    if (!pd.empty()) {
        const int d = worst(pd, W, H, [&](uint32_t x, uint32_t y, uint8_t o[3]) {
            crk::palette_rgb(idx.data(), pal.rgba(), W, x, y, o);
        });
        char name[96];
        std::snprintf(name, sizeof name, "block GL: the palette shader draws palette_rgb (worst %d)", d);
        ok(name, d == 0);
    }
    /* every index in every place of its group, all 64 colours distinct */
    uint8_t rgb[crk::kPaletteColours * 3];
    for (unsigned i = 0; i < crk::kPaletteColours; i++) {
        rgb[3 * i] = (uint8_t)(i * 4);
        rgb[3 * i + 1] = (uint8_t)(255 - i * 4);
        rgb[3 * i + 2] = (uint8_t)(i * 37);
    }
    pal.set(rgb, crk::kPaletteColours);
    for (uint32_t y = 0; y < H; y++)
        for (uint32_t gx = 0; gx < W / 4; gx++) {
            uint32_t v = 0;
            for (uint32_t k = 0; k < 4; k++)
                v |= ((gx * 4 + k + y * 7) % 64) << (6 * k);
            uint8_t *p = idx.data() + (size_t)y * crk::palette_texels_w(W) + gx * 3;
            p[0] = (uint8_t)v;
            p[1] = (uint8_t)(v >> 8);
            p[2] = (uint8_t)(v >> 16);
        }
    const std::vector<uint8_t> all = draw(crk::kPaletteFragmentShader, idx, W, H, pal.rgba());
    if (!all.empty()) {
        const int d = worst(all, W, H, [&](uint32_t x, uint32_t y, uint8_t o[3]) {
            crk::palette_rgb(idx.data(), pal.rgba(), W, x, y, o);
        });
        ok("block GL: every index in every place of its 3 bytes drawn as its colour", d == 0);
    }
    /* the motion shader: rolled rows, a glide and half-size sides, as its
     * twin draws them (the half indexes another pattern) */
    std::vector<uint8_t> half(crk::palette_bytes(W / 2, H / 2));
    for (size_t i = 0; i < half.size(); i++)
        half[i] = (uint8_t)(i * 131 + (i >> 7));
    const uint32_t fx0 = (W / 4) & ~7u, fx1 = W - fx0;
    struct { uint32_t roll, glide, fx0, fx1; } cases[] = {{0, 0, 0, W}, {6, 0, 0, W}, {H - 2, 17, 0, W},
                                                          {20, 9, fx0, fx1}, {0, 0, fx0, fx1}, {H - 4, 3, fx0, fx1}};
    for (const auto &c : cases) {
        Motion m;
        m.half = &half;
        m.roll = (float)c.roll;
        m.glide = (float)c.glide;
        m.fx0 = (float)c.fx0;
        m.fx1 = (float)c.fx1;
        const std::vector<uint8_t> md = draw(crk::kPaletteMotionFragmentShader, idx, W, H, pal.rgba(), &m);
        int d = 999;
        if (!md.empty())
            d = worst(md, W, H, [&](uint32_t x, uint32_t y, uint8_t o[3]) {
                crk::palette_motion_rgb(idx.data(), half.data(), pal.rgba(), W, H, c.roll, c.glide, c.fx0, c.fx1, x,
                                        y, o);
            });
        char name[128];
        std::snprintf(name, sizeof name,
                      "block GL: the motion shader draws palette_motion_rgb (roll %u, glide %u, fovea %u-%u; worst %d)",
                      c.roll, c.glide, c.fx0, c.fx1, d);
        ok(name, d == 0);
    }
    /* the upscale shader: the picture drawn 1.25, 1.5 and 2 times its size
     * (and 1:1), bilinear, as its twin mixes the motion shader's texels */
    struct { uint32_t qw, qh, roll, glide, fx0, fx1; } ups[] = {
        {W * 5 / 4, H * 5 / 4, 0, 0, 0, W}, {W * 3 / 2, H * 3 / 2, 6, 0, fx0, fx1},
        {W * 2, H * 2, H - 2, 5, fx0, fx1}, {W, H, 0, 0, 0, W}};
    for (const auto &c : ups) {
        Motion m;
        m.half = &half;
        m.roll = (float)c.roll;
        m.glide = (float)c.glide;
        m.fx0 = (float)c.fx0;
        m.fx1 = (float)c.fx1;
        const std::vector<uint8_t> ud =
            draw(crk::kPaletteUpscaleFragmentShader, idx, W, H, pal.rgba(), &m, (int)c.qw, (int)c.qh);
        int d = 999;
        if (!ud.empty())
            d = worst(ud, (int)c.qw, (int)c.qh, [&](uint32_t x, uint32_t y, uint8_t o[3]) {
                crk::palette_upscale_rgb(idx.data(), half.data(), pal.rgba(), W, H, c.roll, c.glide, c.fx0, c.fx1,
                                         c.qw, c.qh, x, y, o);
            });
        char name[128];
        std::snprintf(name, sizeof name,
                      "block GL: the upscale shader draws palette_upscale_rgb (%ux%u on %ux%u, roll %u; worst %d)", W,
                      H, c.qw, c.qh, c.roll, d);
        ok(name, d <= 2);
    }
    /* drawn 1:1 the upscale shader is the motion shader */
    {
        Motion m;
        m.half = &half;
        m.fx1 = (float)W;
        const std::vector<uint8_t> a = draw(crk::kPaletteUpscaleFragmentShader, idx, W, H, pal.rgba(), &m),
                                   b = draw(crk::kPaletteMotionFragmentShader, idx, W, H, pal.rgba(), &m);
        int d = 999;
        if (!a.empty() && a.size() == b.size()) {
            d = 0;
            for (size_t i = 0; i < a.size(); i++)
                d = std::max(d, std::abs((int)a[i] - (int)b[i]));
        }
        char name[96];
        std::snprintf(name, sizeof name, "block GL: drawn 1:1, the upscale shader draws as the motion shader (worst %d)", d);
        ok(name, d == 0);
    }
    const char *version = gl<const char *(*)(unsigned)>("glGetString")(0x1F02);
    const bool es3 = version && std::strstr(version, "OpenGL ES 3.");
    if (!es3)
        std::printf("skip integer decoder: no ES 3 context\n");
#if CR_MAP_TEMPORAL
    {
        constexpr unsigned w = 1920, h = 720, blocks = 480 * 180;
        std::vector<uint8_t> raw((size_t)blocks * 8);
        auto put = [&raw](unsigned n, unsigned record) {
            const uint32_t endpoint = 0x1020u + record * 0x10001u;
            const uint32_t selectors = 0x1b1b1b1bu * (record % 10);
            std::memcpy(raw.data() + 8*n, &endpoint, 4);
            std::memcpy(raw.data() + 8*n + 4, &selectors, 4);
        };
        for (unsigned n = 0; n < 260; ++n)
            put(n, n);
        for (unsigned n = 260; n < blocks; ++n)
            put(n, n % 8 ? n % 192 : (n & 16 ? 192 : 259));
        const auto coded = temporal_texture(raw);
        for (bool sharpen : {false, true}) {
            const auto direct = draw(sharpen ? crk::kBlockSharpFragmentShader : crk::kBlockFragmentShader,
                                     raw, w, h);
            const auto es2 = draw(crk::map_block_shader(sharpen).c_str(), coded, w, h,
                                  nullptr, nullptr, 0, 0, 4);
            char name[128];
            std::snprintf(name, sizeof name, "ES 2 temporal layout sharp %d matches direct", sharpen);
            ok(name, !direct.empty() && direct == es2);
            if (es3) {
                const auto es300 = draw(crk::map_block_shader300(sharpen).c_str(), coded, w, h,
                                        nullptr, nullptr, 0, 0, 4);
                std::snprintf(name, sizeof name, "ES 3 temporal layout sharp %d matches direct", sharpen);
                ok(name, direct == es300);
            }
        }
    }
#endif
    // Exercise the production encoder and compare the two shaders on
    // identical physical textures, including odd half-plane widths.
    for (auto dim : {std::pair<unsigned, unsigned>{1920, 720}, {1744, 648}, {1536, 576}, {1280, 480},
                     {1096, 408}, {960, 360}, {1088, 480}, {800, 480}, {484, 244}}) {
        const unsigned w = dim.first, h = dim.second;
        const auto encode = [](unsigned width, unsigned height, bool palette, std::vector<uint8_t> &direct,
                               int layout = 1) {
            crs::MapUpload upload(width, height, palette, layout > 1);
            direct.resize(palette ? crk::palette_bytes(width, height) : crk::block_bytes(width, height));
            for (size_t i = 0; i < direct.size(); ++i)
                direct[i] = (uint8_t)((i * 131 + i / (width * 3)) % 251);
            // Mix equal endpoints with arbitrary selectors into the strip.
            if (!palette)
                for (size_t i = 0; i + 8 <= direct.size(); i += 19 * 8) {
                    direct[i + 2] = direct[i];
                    direct[i + 3] = direct[i + 1];
                }
            // Repeat a strip, retaining enough distinct tiles for two-byte ids.
            const size_t strip = (size_t)width * (palette ? 24 : 16);
            for (size_t i = strip; i < direct.size(); ++i)
                direct[i] = direct[i % strip];
            if (layout == 2) {
                // More distinct squares than the table can hold, with a
                // reused pair on each half. Force the horizontal fallback.
                for (unsigned y = 0; y < 180; ++y)
                    for (unsigned x = 0; x < 480; x += 2) {
                        const uint32_t id = y%2 ? 240 + y/2 : x/2;
                        std::memcpy(&direct[(y*480+x)*8], &id, sizeof(id));
                        std::fill_n(&direct[(y*480+x)*8+4], 12, uint8_t(id));
                    }
            }
            const auto plan = upload.patch(direct, {{0, 0, width / 4, height / 4}}, 0, true);
            auto result = upload.pixels(0);
            ok("indexed texture uses expected layout and saves bytes",
               upload.layout(0) == layout && plan.bytes < direct.size());
            result.resize(direct.size());
            return result;
        };
        char name[130];
        std::vector<uint8_t> raw, small;
        const auto coded = encode(w, h, false, raw);

        for (bool sharpen : {false, true}) {
            const auto a = draw(sharpen ? crk::kBlockSharpFragmentShader : crk::kBlockFragmentShader, raw, w, h);
            const auto b = draw(crk::map_block_shader(sharpen).c_str(), coded, w, h, nullptr, nullptr, 0, 0, true);
            std::snprintf(name, sizeof name, "indexed blocks %ux%u, sharpen %d match direct", w, h, sharpen);
            ok(name, !a.empty() && a == b);
            if (es3) {
                const auto fs = crk::map_block_shader300(sharpen);
                for (bool indexed : {false, true}) {
                    const auto c = draw(fs.c_str(), indexed ? coded : raw, w, h, nullptr, nullptr, 0, 0, indexed);
                    std::snprintf(name, sizeof name, "ES 3 %ux%u sharp %d indexed %d matches ES 2", w, h, sharpen, indexed);
                    ok(name, !a.empty() && a == c);
                }
            }
        }
        if (w == 1920 && h == 720) {
            for (int layout : {2, 3}) {
                const auto groups = encode(w, h, false, raw, layout);
                for (bool sharpen : {false, true}) {
                    const auto plain = sharpen ? crk::kBlockSharpFragmentShader : crk::kBlockFragmentShader;
                    const auto a = draw(plain, raw, w, h);
                    for (int es = 2; es <= (es3 ? 3 : 2); ++es) {
                        const auto fs = es == 2 ? crk::map_block_shader(sharpen) : crk::map_block_shader300(sharpen);
                        const auto b = draw(fs.c_str(), groups, w, h, nullptr, nullptr, 0, 0, layout);
                        std::snprintf(name, sizeof name, "ES %d layout %d sharp %d matches direct", es, layout, sharpen);
                        ok(name, !a.empty() && a == b);
                    }
                }
            }
        }
        if (w % 8 || h % 8)
            continue;
        const auto full = encode(w, h, true, raw);
        const auto side = encode(w / 2, h / 2, true, small);
        Motion m;
        m.roll = 6;
        m.glide = 3;
        m.fx0 = (w / 4) & ~7u;
        m.fx1 = w - m.fx0;
        for (int mode = 0; mode < 3; ++mode) {
            m.half = &small;
            const int qw = mode == 2 ? 1920 : w, qh = mode == 2 ? 720 : h;
            const char *plain_shader = mode == 2 ? crk::kPaletteUpscaleFragmentShader :
                                       mode == 1 ? crk::kPaletteMotionFragmentShader : crk::kPaletteFragmentShader;
            const auto a = draw(plain_shader, raw, w, h, pal.rgba(), mode ? &m : nullptr, qw, qh);
            const auto shader = crk::map_palette_shader(mode != 0, mode == 2);
            for (int flags : {3, 1, 2, 0}) {
                if (flags != 3 && (w != 1096 || !mode))
                    continue;
                m.half = flags & 2 ? &side : &small;
                const auto b = draw(shader.c_str(), flags & 1 ? full : raw, w, h, pal.rgba(), mode ? &m : nullptr,
                                    qw, qh, flags & 1, flags & 2);
                std::snprintf(name, sizeof name, "indexed palette %ux%u, mode %d, planes %d match direct", w, h, mode, flags);
                ok(name, !a.empty() && a == b);
            }
        }
    }
    return failures ? 1 : 0;
}
