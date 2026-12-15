// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/* A bounded, display-less EGL/GLES capability and compute probe. The caller
 * runs this in a short-lived child process. It never opens a window or uses
 * the compositor's EGL display. */
#include "block_pack.h"
#include "gpu_rgb_shader.h"
#include "headless_gles.h"

#include <dlfcn.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <string>
#include <vector>

namespace {

using namespace crk::gpu;

uint64_t now_us()
{
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return uint64_t(ts.tv_sec) * 1000000 + uint64_t(ts.tv_nsec) / 1000;
}

std::string clean(const char *text)
{
    std::string out = text ? text : "?";
    for (char &c : out)
        if (c == '\n' || c == '\r' || c == '\t')
            c = ' ';
    if (out.size() > 180)
        out.resize(180);
    return out;
}

void line(const char *kind, const char *message)
{
    printf("%s: %s\n", kind, message);
    fflush(stdout);
}

uint32_t hash_pair(uint32_t a, uint32_t b)
{
    uint32_t x = a ^ b;
    x ^= x >> 16;
    x *= 0x7feb352dU;
    x ^= x >> 15;
    x *= 0x846ca68bU;
    return x ^ (x >> 16);
}

GLuint program(GL &gl, bool rgb)
{
    // Synthetic full-range luma blocks with fixed white and black endpoints.
    // The histogram exercises shared writes without publishing dictionary IDs.
    static const char *source = R"(#version 310 es
precision highp int;
layout(local_size_x=64) in;
layout(std430,binding=0) readonly buffer Input { uvec4 pixels[]; };
layout(std430,binding=1) writeonly buffer Output { uvec2 blocks[]; };
layout(std430,binding=2) buffer Histogram { uint buckets[]; };
uniform uint count;
void main() {
    uint i=gl_GlobalInvocationID.x;
    if (i>=count) return;
    uvec4 rows=pixels[i];
    uint selectors=0u;
    for (uint j=0u; j<16u; ++j) {
        uint y=(rows[j/4u] >> (8u*(j%4u))) & 255u;
        uint sel=y<43u ? 1u : y<128u ? 3u : y<213u ? 2u : 0u;
        selectors |= sel << (2u*j);
    }
    blocks[i]=uvec2(65535u,selectors);
    uint x=65535u ^ selectors;
    x^=x>>16; x*=0x7feb352du; x^=x>>15; x*=0x846ca68bu; x^=x>>16;
    atomicAdd(buckets[x & 65535u],1u);
})";
    const char *shader_text = rgb ? kRgbShader : source;
    std::string error;
    const GLuint result = compile(gl, shader_text, &error);
    if (!result)
        line("compute", clean(error.c_str()).c_str());
    return result;
}

bool read_buffer(GL &gl, GLuint buffer, std::vector<uint32_t> &out)
{
    gl.bind_buffer(GL_SHADER_STORAGE_BUFFER, buffer);
    const size_t bytes = out.size() * sizeof(uint32_t);
    const void *ptr = gl.map_buffer_range(GL_SHADER_STORAGE_BUFFER, 0, bytes, GL_MAP_READ_BIT);
    if (!ptr)
        return false;
    memcpy(out.data(), ptr, bytes);
    return gl.unmap_buffer(GL_SHADER_STORAGE_BUFFER) != 0;
}

// Read only the bounded anonymous input supplied by the parent. An empty
// stdin keeps the synthetic capability check useful on a static stream.
bool rgb_trial(GL &gl)
{
    const int first = fgetc(stdin);
    if (first == EOF)
        return false;
    ungetc(first, stdin);
    const auto compile = now_us();
    const GLuint p = program(gl, true);
    if (!p) {
        line("rgb", "shader unavailable");
        return true;
    }
    const GLint width = gl.get_uniform(p, "width"), height = gl.get_uniform(p, "height");
    const GLint count_uniform = gl.get_uniform(p, "count"), sparse = gl.get_uniform(p, "sparse");
    if (width < 0 || height < 0 || count_uniform < 0 || sparse < 0) {
        line("rgb", "missing size uniforms");
        gl.delete_program(p);
        return true;
    }
    gl.use_program(p);
    GLuint buffers[3]{};
    gl.gen_buffers(3, buffers);
    printf("rgb: full atlas 3 CPU threads compile_us %llu\n", (unsigned long long)(now_us() - compile));
    size_t capacity = 0;
    for (unsigned pass = 0; pass < 3; ++pass) {
        uint32_t shape[2];
        const size_t got = fread(shape, 1, sizeof shape, stdin);
        if (!got && feof(stdin))
            break;
        if (got != sizeof shape || !shape[0] || !shape[1] || (shape[0] | shape[1]) % 4 ||
            shape[0] > 1920 || shape[1] > 720) {
            line("rgb", "invalid sample dimensions");
            break;
        }
        const unsigned w = shape[0], h = shape[1], count = w*h/16;
        std::vector<uint8_t> atlas(w*h*3/2), expected(crk::block_bytes(w,h));
        std::vector<uint32_t> output(count*2);
        if (fread(atlas.data(), 1, atlas.size(), stdin) != atlas.size()) {
            line("rgb", "truncated sample");
            break;
        }
        gl.uniform_1ui(width, w);
        gl.uniform_1ui(height, h);
        gl.uniform_1ui(count_uniform, count);
        gl.uniform_1ui(sparse, 0);
        if (capacity < atlas.size()) {
            capacity = atlas.size();
            for (unsigned i = 0; i < 3; ++i) {
                gl.bind_buffer(GL_SHADER_STORAGE_BUFFER, buffers[i]);
                const size_t bytes = i == 0 ? capacity : i == 1 ? expected.size() : sizeof(uint32_t);
                gl.buffer_data(GL_SHADER_STORAGE_BUFFER, bytes, nullptr, GL_DYNAMIC_DRAW);
                gl.bind_buffer_base(GL_SHADER_STORAGE_BUFFER, i, buffers[i]);
            }
        }
        gl.finish();
        const auto cpu = now_us();
        crk::pack_blocks(atlas.data(), w, h, expected.data(), crk::kMaxPackThreads);
        const auto start = now_us();
        gl.bind_buffer(GL_SHADER_STORAGE_BUFFER, buffers[0]);
        gl.buffer_sub_data(GL_SHADER_STORAGE_BUFFER, 0, atlas.size(), atlas.data());
        gl.finish();
        const auto uploaded = now_us();
        gl.dispatch_compute((count+63)/64, 1, 1);
        gl.memory_barrier(GL_BUFFER_UPDATE_BARRIER_BIT);
        gl.finish();
        const auto computed = now_us();
        if (!read_buffer(gl, buffers[1], output)) {
            line("rgb", "readback failed");
            break;
        }
        const auto done = now_us();
        unsigned mismatch = 0, colors = 0, selectors = 0;
        for (unsigned j = 0; j < count; ++j) {
            const bool c = memcmp(&output[2*j], &expected[8*j], 4) != 0;
            const bool s = memcmp(&output[2*j+1], &expected[8*j+4], 4) != 0;
            colors += c;
            selectors += s;
            mismatch += c || s;
        }
        printf("rgb: %s pass %u %ux%u blocks %u cpu_us %llu upload_us %llu compute_us %llu "
               "read_us %llu total_us %llu mismatch %u endpoints %u selectors %u verify %s\n",
               pass ? "warm" : "cold", pass, w, h, count, (unsigned long long)(start-cpu),
               (unsigned long long)(uploaded-start), (unsigned long long)(computed-uploaded),
               (unsigned long long)(done-computed), (unsigned long long)(done-start),
               mismatch, colors, selectors, mismatch ? "failed" : "ok");
        // Drivers may compile lazily on the first dispatch.
        if (mismatch || done-start > (pass ? 100000u : 1500000u)) {
            line("rgb", mismatch ? "stopped on mismatch" : "stopped on slow pass");
            break;
        }
    }
    gl.delete_buffers(3, buffers);
    gl.delete_program(p);
    return true;
}

void benchmark(GL &gl)
{
    constexpr unsigned count = 86400, bins = 65536;
    std::vector<uint32_t> input(count * 4), expected(count * 2), histogram(bins);
    std::vector<uint32_t> output(count * 2), buckets(bins), zeros(bins);
    uint32_t seed = 123;
    for (unsigned i = 0; i < count; ++i) {
        // White and black in every block. Mix repeated and distinct patterns.
        for (unsigned r = 0; r < 4; ++r) {
            seed = seed * 1664525u + 1013904223u;
            input[i*4+r] = i % 32 < 16 ? 0x55aaff00u : seed;
        }
        input[i*4] = (input[i*4] & 0xffff0000u) | 0xff00u;
    }
    const auto cpu = now_us();
    const unsigned selector[] = {1, 3, 2, 0};
    for (unsigned i = 0; i < count; ++i) {
        uint32_t bits = 0;
        for (unsigned j = 0; j < 16; ++j) {
            const unsigned y = (input[4*i+j/4] >> (8*(j%4))) & 255u;
            bits |= selector[(3*y+127)/255] << (2*j);
        }
        expected[2*i] = 65535;
        expected[2*i+1] = bits;
        ++histogram[hash_pair(65535, bits) & 65535];
    }
    printf("compute: synthetic luma4x4 fixed endpoints blocks %u bins %u scalar_us %llu\n",
           count, bins, (unsigned long long)(now_us()-cpu));
    const GLuint p = program(gl, false);
    if (!p)
        return;
    GLuint buffers[3]{};
    gl.gen_buffers(3, buffers);
    gl.use_program(p);
    gl.uniform_1ui(gl.get_uniform(p, "count"), count);
    const size_t sizes[] = {input.size()*4, output.size()*4, buckets.size()*4};
    for (unsigned i = 0; i < 3; ++i) {
        gl.bind_buffer(GL_SHADER_STORAGE_BUFFER, buffers[i]);
        gl.buffer_data(GL_SHADER_STORAGE_BUFFER, sizes[i], nullptr, GL_DYNAMIC_DRAW);
        gl.bind_buffer_base(GL_SHADER_STORAGE_BUFFER, i, buffers[i]);
    }
    gl.finish();
    for (unsigned pass = 0; pass < 4; ++pass) {
        // Change the input each pass to catch stale results. Swapping
        // two blocks leaves the reference histogram unchanged.
        std::swap_ranges(input.begin(), input.begin()+4, input.end()-4);
        std::swap_ranges(expected.begin(), expected.begin()+2, expected.end()-2);
        const auto start = now_us();
        gl.bind_buffer(GL_SHADER_STORAGE_BUFFER, buffers[0]);
        gl.buffer_sub_data(GL_SHADER_STORAGE_BUFFER, 0, sizes[0], input.data());
        gl.bind_buffer(GL_SHADER_STORAGE_BUFFER, buffers[2]);
        gl.buffer_sub_data(GL_SHADER_STORAGE_BUFFER, 0, sizes[2], zeros.data());
        gl.finish();
        const auto uploaded = now_us();
        gl.dispatch_compute((count + 63) / 64, 1, 1);
        gl.memory_barrier(GL_BUFFER_UPDATE_BARRIER_BIT);
        gl.finish();
        const auto computed = now_us();
        const bool read = read_buffer(gl, buffers[1], output) && read_buffer(gl, buffers[2], buckets);
        const auto done = now_us();
        const bool match = read && output == expected && buckets == histogram;
        printf("compute: %s pass %u upload_us %llu compute_us %llu read_us %llu total_us %llu verify %s\n",
               pass ? "warm" : "cold", pass, (unsigned long long)(uploaded-start),
               (unsigned long long)(computed-uploaded), (unsigned long long)(done-computed),
               (unsigned long long)(done-start), match ? "ok" : "failed");
        if (!match || done - start > 50000)
            break;
    }
    gl.delete_buffers(3, buffers);
    gl.delete_program(p);
}

}  // namespace

void probe_egl(bool allow_software)
{
    EGL egl;
    if (!egl.open()) {
        line("egl", "libEGL unavailable");
        return;
    }
    std::string method;
    Display owner;
    make_display(egl, &method, &owner);
    EGLDisplay display = owner.display;
    EGLint major = 0, minor = 0;
    if (display == EGL_NO_DISPLAY || !egl.initialize(display, &major, &minor)) {
        line("egl", "no isolated GBM or surfaceless display");
        return;
    }
    char info[240];
    snprintf(info, sizeof info, "%s %d.%d vendor %s version %s", method.c_str(), major, minor,
             clean(egl.query_string(display, EGL_VENDOR)).c_str(), clean(egl.query_string(display, EGL_VERSION)).c_str());
    line("egl", info);
    const char *display_extensions = egl.query_string(display, EGL_EXTENSIONS);
    snprintf(info, sizeof info, "dmabuf %s fence %s surfaceless %s",
             has_word(display_extensions, "EGL_EXT_image_dma_buf_import") ? "yes" : "no",
             has_word(display_extensions, "EGL_ANDROID_native_fence_sync") ||
                     has_word(display_extensions, "EGL_KHR_fence_sync") ? "yes" : "no",
             has_word(display_extensions, "EGL_KHR_surfaceless_context") ? "yes" : "no");
    line("egl", info);
    const bool no_surface = has_word(display_extensions, "EGL_KHR_surfaceless_context");
    const EGLint config_attrs[] = {EGL_SURFACE_TYPE, no_surface ? 0 : EGL_PBUFFER_BIT,
                                   EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
                                   EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_NONE};
    EGLConfig config = nullptr;
    EGLint configs = 0;
    if (!egl.bind_api(EGL_OPENGL_ES_API) || !egl.choose_config(display, config_attrs, &config, 1, &configs) || !configs) {
        line("egl", "ES 3 pbuffer configuration unavailable");
        egl.terminate(display);
        return;
    }
    const EGLint context31_attrs[] = {EGL_CONTEXT_MAJOR_VERSION_KHR, 3, EGL_CONTEXT_MINOR_VERSION_KHR, 1, EGL_NONE};
    const EGLint context30_attrs[] = {EGL_CONTEXT_MAJOR_VERSION_KHR, 3, EGL_NONE};
    EGLContext context = egl.create_context(display, config, EGL_NO_CONTEXT, context31_attrs);
    if (context == EGL_NO_CONTEXT)
        context = egl.create_context(display, config, EGL_NO_CONTEXT, context30_attrs);
    const EGLint surface_attrs[] = {EGL_WIDTH, 1, EGL_HEIGHT, 1, EGL_NONE};
    EGLSurface surface = context == EGL_NO_CONTEXT || no_surface ? EGL_NO_SURFACE :
                         egl.create_pbuffer(display, config, surface_attrs);
    if (context == EGL_NO_CONTEXT || (!no_surface && surface == EGL_NO_SURFACE) ||
        !egl.make_current(display, surface, surface, context)) {
        line("gles", "ES 3 context unavailable");
    } else {
        GL gl;
        const bool loaded = gl.open(egl);
        auto name = [&](GLenum key) {
            return clean(gl.get_string ? reinterpret_cast<const char *>(gl.get_string(key)) : nullptr);
        };
        const auto vendor = name(GL_VENDOR), renderer = name(GL_RENDERER), version = name(GL_VERSION);
        snprintf(info, sizeof info, "vendor %.60s renderer %.100s version %.50s", vendor.c_str(),
                 renderer.c_str(), version.c_str());
        line("gles", info);
        GLint gl_major = 0, gl_minor = 0;
        if (gl.get_integer) {
            gl.get_integer(0x821b /* GL_MAJOR_VERSION */, &gl_major);
            gl.get_integer(0x821c /* GL_MINOR_VERSION */, &gl_minor);
        }
        if (gl_major < 3 || (gl_major == 3 && gl_minor < 1))
            line("compute", "ES 3.1 context unavailable");
        else if (!loaded)
            line("compute", "ES 3.1 entry points unavailable");
        else {
            GLint invocations = 0, storage = 0, atomics = 0;
            gl.get_integer(GL_MAX_COMPUTE_WORK_GROUP_INVOCATIONS, &invocations);
            gl.get_integer(GL_MAX_COMPUTE_SHADER_STORAGE_BLOCKS, &storage);
            gl.get_integer(GL_MAX_COMPUTE_ATOMIC_COUNTERS, &atomics);
            snprintf(info, sizeof info, "invocations %d storage_blocks %d atomic_counters %d", invocations, storage, atomics);
            line("compute", info);
            std::string identity = vendor + " " + renderer;
            std::transform(identity.begin(), identity.end(), identity.begin(), [](char c) {
                return c >= 'A' && c <= 'Z' ? char(c - 'A' + 'a') : c;
            });
            const bool software = identity.find("llvmpipe") != std::string::npos ||
                                  identity.find("softpipe") != std::string::npos ||
                                  identity.find("swiftshader") != std::string::npos;
            if (software && !allow_software)
                line("compute", "software renderer skipped");
            else if (invocations >= 64 && storage >= 3) {
                if (!rgb_trial(gl)) {
                    line("rgb", "no sample, synthetic fallback");
                    benchmark(gl);
                }
            }
            else
                line("compute", "limits insufficient for block probe");
        }
        egl.make_current(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    }
    if (surface != EGL_NO_SURFACE)
        egl.destroy_surface(display, surface);
    if (context != EGL_NO_CONTEXT)
        egl.destroy_context(display, context);
    egl.terminate(display);
}

#ifdef GPU_PROBE_STANDALONE
int main()
{
    probe_egl(true);
    return 0;
}
#endif
