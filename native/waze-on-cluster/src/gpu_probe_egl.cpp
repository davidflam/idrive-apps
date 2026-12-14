// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/* A bounded, display-less EGL/GLES capability and compute probe. The caller
 * runs this in a short-lived child process. It never opens a window or uses
 * the compositor's EGL display. */
#include "block_pack.h"
#include "gpu_rgb_shader.h"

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

using EGLBoolean = unsigned int;
using EGLenum = unsigned int;
using EGLint = int;
using EGLDisplay = void *;
using EGLConfig = void *;
using EGLContext = void *;
using EGLSurface = void *;
using EGLNativeDisplayType = void *;
using GLbitfield = unsigned int;
using GLboolean = unsigned char;
using GLenum = unsigned int;
using GLint = int;
using GLsizei = int;
using GLuint = unsigned int;
using GLchar = char;
using GLsizeiptr = intptr_t;

constexpr EGLDisplay EGL_NO_DISPLAY = nullptr;
constexpr EGLContext EGL_NO_CONTEXT = nullptr;
constexpr EGLSurface EGL_NO_SURFACE = nullptr;
constexpr EGLNativeDisplayType EGL_DEFAULT_DISPLAY = nullptr;
constexpr EGLenum EGL_OPENGL_ES_API = 0x30a0;
constexpr EGLenum EGL_PLATFORM_GBM_KHR = 0x31d7;
constexpr EGLenum EGL_PLATFORM_SURFACELESS_MESA = 0x31dd;
constexpr EGLint EGL_NONE = 0x3038;
constexpr EGLint EGL_EXTENSIONS = 0x3055;
constexpr EGLint EGL_VENDOR = 0x3053;
constexpr EGLint EGL_VERSION = 0x3054;
constexpr EGLint EGL_SURFACE_TYPE = 0x3033;
constexpr EGLint EGL_PBUFFER_BIT = 0x0001;
constexpr EGLint EGL_RENDERABLE_TYPE = 0x3040;
constexpr EGLint EGL_OPENGL_ES3_BIT = 0x0040;
constexpr EGLint EGL_RED_SIZE = 0x3024;
constexpr EGLint EGL_GREEN_SIZE = 0x3023;
constexpr EGLint EGL_BLUE_SIZE = 0x3022;
constexpr EGLint EGL_WIDTH = 0x3057;
constexpr EGLint EGL_HEIGHT = 0x3056;
constexpr EGLint EGL_CONTEXT_MAJOR_VERSION_KHR = 0x3098;
constexpr EGLint EGL_CONTEXT_MINOR_VERSION_KHR = 0x30fb;

constexpr GLenum GL_VENDOR = 0x1f00;
constexpr GLenum GL_RENDERER = 0x1f01;
constexpr GLenum GL_VERSION = 0x1f02;
constexpr GLenum GL_COMPUTE_SHADER = 0x91b9;
constexpr GLenum GL_COMPILE_STATUS = 0x8b81;
constexpr GLenum GL_LINK_STATUS = 0x8b82;
constexpr GLenum GL_SHADER_STORAGE_BUFFER = 0x90d2;
constexpr GLenum GL_DYNAMIC_DRAW = 0x88e8;
constexpr GLenum GL_MAP_READ_BIT = 0x0001;
constexpr GLbitfield GL_BUFFER_UPDATE_BARRIER_BIT = 0x0200;
constexpr GLenum GL_MAX_COMPUTE_WORK_GROUP_INVOCATIONS = 0x90eb;
constexpr GLenum GL_MAX_COMPUTE_SHADER_STORAGE_BLOCKS = 0x90db;
constexpr GLenum GL_MAX_COMPUTE_ATOMIC_COUNTERS = 0x8265;

bool has_word(const char *words, const char *word)
{
    if (!words || !word || !*word)
        return false;
    const size_t n = strlen(word);
    for (const char *p = words; (p = strstr(p, word)); p += n)
        if ((p == words || p[-1] == ' ') && (!p[n] || p[n] == ' '))
            return true;
    return false;
}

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

template <typename T> T symbol(void *lib, const char *name)
{
    return reinterpret_cast<T>(dlsym(lib, name));
}

struct EGL {
    void *lib = nullptr;
    EGLBoolean (*initialize)(EGLDisplay, EGLint *, EGLint *) = nullptr;
    EGLBoolean (*terminate)(EGLDisplay) = nullptr;
    EGLBoolean (*bind_api)(EGLenum) = nullptr;
    EGLBoolean (*choose_config)(EGLDisplay, const EGLint *, EGLConfig *, EGLint, EGLint *) = nullptr;
    EGLContext (*create_context)(EGLDisplay, EGLConfig, EGLContext, const EGLint *) = nullptr;
    EGLBoolean (*destroy_context)(EGLDisplay, EGLContext) = nullptr;
    EGLSurface (*create_pbuffer)(EGLDisplay, EGLConfig, const EGLint *) = nullptr;
    EGLBoolean (*destroy_surface)(EGLDisplay, EGLSurface) = nullptr;
    EGLBoolean (*make_current)(EGLDisplay, EGLSurface, EGLSurface, EGLContext) = nullptr;
    const char *(*query_string)(EGLDisplay, EGLint) = nullptr;
    void *(*get_proc)(const char *) = nullptr;
    EGLDisplay (*get_platform_display)(EGLenum, void *, const EGLint *) = nullptr;

    bool open()
    {
        lib = dlopen("libEGL.so.1", RTLD_NOW | RTLD_LOCAL);
        if (!lib)
            return false;
#define EGL_LOAD(member, name) member = symbol<decltype(member)>(lib, name)
        EGL_LOAD(initialize, "eglInitialize");
        EGL_LOAD(terminate, "eglTerminate");
        EGL_LOAD(bind_api, "eglBindAPI");
        EGL_LOAD(choose_config, "eglChooseConfig");
        EGL_LOAD(create_context, "eglCreateContext");
        EGL_LOAD(destroy_context, "eglDestroyContext");
        EGL_LOAD(create_pbuffer, "eglCreatePbufferSurface");
        EGL_LOAD(destroy_surface, "eglDestroySurface");
        EGL_LOAD(make_current, "eglMakeCurrent");
        EGL_LOAD(query_string, "eglQueryString");
        EGL_LOAD(get_proc, "eglGetProcAddress");
#undef EGL_LOAD
        if (!initialize || !terminate || !bind_api || !choose_config || !create_context ||
            !destroy_context || !create_pbuffer || !destroy_surface || !make_current || !query_string || !get_proc)
            return false;
        get_platform_display = symbol<decltype(get_platform_display)>(lib, "eglGetPlatformDisplay");
        if (!get_platform_display)
            get_platform_display = reinterpret_cast<decltype(get_platform_display)>(get_proc("eglGetPlatformDisplayEXT"));
        return true;
    }
};

struct Display {
    EGLDisplay display = EGL_NO_DISPLAY;
    void *gbm_lib = nullptr;
    void *gbm = nullptr;
    int fd = -1;
    void (*gbm_destroy)(void *) = nullptr;

    Display() = default;
    Display(const Display &) = delete;
    Display &operator=(const Display &) = delete;

    ~Display()
    {
        if (gbm_destroy && gbm)
            gbm_destroy(gbm);
        if (gbm_lib)
            dlclose(gbm_lib);
        if (fd >= 0)
            close(fd);
    }
};

void make_display(EGL &egl, std::string *method, Display *d)
{
    const char *extensions = egl.query_string(EGL_NO_DISPLAY, EGL_EXTENSIONS);
    if (egl.get_platform_display &&
        (has_word(extensions, "EGL_KHR_platform_gbm") || has_word(extensions, "EGL_MESA_platform_gbm"))) {
        d->fd = open("/dev/dri/renderD128", O_RDWR | O_CLOEXEC);
        d->gbm_lib = dlopen("libgbm.so.1", RTLD_NOW | RTLD_LOCAL);
        auto create = d->gbm_lib ? symbol<void *(*)(int)>(d->gbm_lib, "gbm_create_device") : nullptr;
        d->gbm_destroy = d->gbm_lib ? symbol<void (*)(void *)>(d->gbm_lib, "gbm_device_destroy") : nullptr;
        if (d->fd >= 0 && create && d->gbm_destroy) {
            d->gbm = create(d->fd);
            if (d->gbm) {
                d->display = egl.get_platform_display(EGL_PLATFORM_GBM_KHR, d->gbm, nullptr);
                if (d->display != EGL_NO_DISPLAY) {
                    *method = "gbm renderD128";
                    return;
                }
            }
        }
    }
    if (egl.get_platform_display && has_word(extensions, "EGL_MESA_platform_surfaceless")) {
        d->display = egl.get_platform_display(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
        if (d->display != EGL_NO_DISPLAY)
            *method = "surfaceless";
    }
}

struct GL {
    void *lib = nullptr;
    const unsigned char *(*get_string)(GLenum) = nullptr;
    void (*get_integer)(GLenum, GLint *) = nullptr;
    GLuint (*create_shader)(GLenum) = nullptr;
    void (*shader_source)(GLuint, GLsizei, const GLchar *const *, const GLint *) = nullptr;
    void (*compile_shader)(GLuint) = nullptr;
    void (*get_shader)(GLuint, GLenum, GLint *) = nullptr;
    void (*get_shader_log)(GLuint, GLsizei, GLsizei *, GLchar *) = nullptr;
    void (*delete_shader)(GLuint) = nullptr;
    GLuint (*create_program)() = nullptr;
    void (*attach_shader)(GLuint, GLuint) = nullptr;
    void (*link_program)(GLuint) = nullptr;
    void (*get_program)(GLuint, GLenum, GLint *) = nullptr;
    void (*get_program_log)(GLuint, GLsizei, GLsizei *, GLchar *) = nullptr;
    void (*delete_program)(GLuint) = nullptr;
    void (*use_program)(GLuint) = nullptr;
    GLint (*get_uniform)(GLuint, const GLchar *) = nullptr;
    void (*uniform_1ui)(GLint, GLuint) = nullptr;
    void (*gen_buffers)(GLsizei, GLuint *) = nullptr;
    void (*delete_buffers)(GLsizei, const GLuint *) = nullptr;
    void (*bind_buffer)(GLenum, GLuint) = nullptr;
    void (*buffer_data)(GLenum, GLsizeiptr, const void *, GLenum) = nullptr;
    void (*buffer_sub_data)(GLenum, intptr_t, GLsizeiptr, const void *) = nullptr;
    void (*bind_buffer_base)(GLenum, GLuint, GLuint) = nullptr;
    void (*dispatch_compute)(GLuint, GLuint, GLuint) = nullptr;
    void (*memory_barrier)(GLbitfield) = nullptr;
    void (*finish)() = nullptr;
    void *(*map_buffer_range)(GLenum, intptr_t, GLsizeiptr, GLbitfield) = nullptr;
    GLboolean (*unmap_buffer)(GLenum) = nullptr;

    template <typename T> T load(EGL &egl, const char *name)
    {
        void *p = lib ? dlsym(lib, name) : nullptr;
        if (!p)
            p = egl.get_proc(name);
        return reinterpret_cast<T>(p);
    }

    bool open(EGL &egl)
    {
        lib = dlopen("libGLESv2.so.2", RTLD_NOW | RTLD_LOCAL);
#define GL_LOAD(member, name) member = load<decltype(member)>(egl, name)
        GL_LOAD(get_string, "glGetString");
        GL_LOAD(get_integer, "glGetIntegerv");
        GL_LOAD(create_shader, "glCreateShader");
        GL_LOAD(shader_source, "glShaderSource");
        GL_LOAD(compile_shader, "glCompileShader");
        GL_LOAD(get_shader, "glGetShaderiv");
        GL_LOAD(get_shader_log, "glGetShaderInfoLog");
        GL_LOAD(delete_shader, "glDeleteShader");
        GL_LOAD(create_program, "glCreateProgram");
        GL_LOAD(attach_shader, "glAttachShader");
        GL_LOAD(link_program, "glLinkProgram");
        GL_LOAD(get_program, "glGetProgramiv");
        GL_LOAD(get_program_log, "glGetProgramInfoLog");
        GL_LOAD(delete_program, "glDeleteProgram");
        GL_LOAD(use_program, "glUseProgram");
        GL_LOAD(get_uniform, "glGetUniformLocation");
        GL_LOAD(uniform_1ui, "glUniform1ui");
        GL_LOAD(gen_buffers, "glGenBuffers");
        GL_LOAD(delete_buffers, "glDeleteBuffers");
        GL_LOAD(bind_buffer, "glBindBuffer");
        GL_LOAD(buffer_data, "glBufferData");
        GL_LOAD(buffer_sub_data, "glBufferSubData");
        GL_LOAD(bind_buffer_base, "glBindBufferBase");
        GL_LOAD(dispatch_compute, "glDispatchCompute");
        GL_LOAD(memory_barrier, "glMemoryBarrier");
        GL_LOAD(finish, "glFinish");
        GL_LOAD(map_buffer_range, "glMapBufferRange");
        GL_LOAD(unmap_buffer, "glUnmapBuffer");
#undef GL_LOAD
        return get_string && get_integer && create_shader && shader_source && compile_shader && get_shader &&
               get_shader_log && delete_shader && create_program && attach_shader && link_program && get_program &&
               get_program_log && delete_program && use_program && get_uniform && uniform_1ui && gen_buffers &&
               delete_buffers && bind_buffer && buffer_data && buffer_sub_data && bind_buffer_base && dispatch_compute &&
               memory_barrier && finish && map_buffer_range && unmap_buffer;
    }
};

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
    GLuint shader = gl.create_shader(GL_COMPUTE_SHADER);
    gl.shader_source(shader, 1, &shader_text, nullptr);
    gl.compile_shader(shader);
    GLint ok = 0;
    gl.get_shader(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[192]{};
        gl.get_shader_log(shader, sizeof log - 1, nullptr, log);
        line("compute", clean(log).c_str());
        gl.delete_shader(shader);
        return 0;
    }
    GLuint result = gl.create_program();
    gl.attach_shader(result, shader);
    gl.link_program(result);
    gl.delete_shader(shader);
    gl.get_program(result, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[192]{};
        gl.get_program_log(result, sizeof log - 1, nullptr, log);
        line("compute", clean(log).c_str());
        gl.delete_program(result);
        return 0;
    }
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
    if (width < 0 || height < 0) {
        line("rgb", "missing size uniforms");
        gl.delete_program(p);
        return true;
    }
    gl.use_program(p);
    GLuint buffers[2]{};
    gl.gen_buffers(2, buffers);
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
        if (capacity < atlas.size()) {
            capacity = atlas.size();
            for (unsigned i = 0; i < 2; ++i) {
                gl.bind_buffer(GL_SHADER_STORAGE_BUFFER, buffers[i]);
                gl.buffer_data(GL_SHADER_STORAGE_BUFFER, i ? expected.size() : capacity, nullptr, GL_DYNAMIC_DRAW);
                gl.bind_buffer_base(GL_SHADER_STORAGE_BUFFER, i, buffers[i]);
            }
        }
        gl.finish();
        const auto cpu = now_us();
        crk::pack_blocks(atlas.data(), w, h, expected.data(), 3);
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
    gl.delete_buffers(2, buffers);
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
