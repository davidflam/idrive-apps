// SPDX-License-Identifier: GPL-3.0-or-later
/* Persistent, display-less GLES worker for the experimental hybrid packer.
 * fd 0 is exactly one shared RgbChannel; fd 1 is a SOCK_SEQPACKET control
 * channel. Picture bytes remain in shared anonymous memory. */
#include "headless_gles.h"
#include "rgb_channel.h"
#include "rgb_compute_shader.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <string>

namespace {

using namespace crk::gpu;

uint64_t now_us()
{
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return uint64_t(ts.tv_sec)*1000000 + uint64_t(ts.tv_nsec)/1000;
}

bool message(char byte)
{
    return send(STDOUT_FILENO, &byte, 1, MSG_NOSIGNAL) == 1;
}

int fail(const char *why)
{
    fprintf(stderr, "cluster-rgb-worker: %s\n", why);
    message('E');
    return 1;
}

#ifndef RGB_WORKER_TEST
std::string lower(const unsigned char *value)
{
    std::string text = value ? reinterpret_cast<const char *>(value) : "";
    std::transform(text.begin(), text.end(), text.begin(), [](char c) {
        return c >= 'A' && c <= 'Z' ? char(c-'A'+'a') : c;
    });
    return text;
}

bool software(const GL &gl)
{
    const std::string identity = lower(gl.get_string(GL_VENDOR)) + " " + lower(gl.get_string(GL_RENDERER));
    return identity.find("llvmpipe") != std::string::npos ||
           identity.find("softpipe") != std::string::npos ||
           identity.find("swiftshader") != std::string::npos;
}
#endif

bool no_error(GL &gl, const char *stage)
{
    const GLenum error = gl.get_error();
    if (error == GL_NO_ERROR)
        return true;
    fprintf(stderr, "cluster-rgb-worker: GL error 0x%x after %s\n", error, stage);
    return false;
}

bool read_output(GL &gl, GLuint buffer, uint8_t *out, size_t bytes)
{
    gl.bind_buffer(GL_SHADER_STORAGE_BUFFER, buffer);
    const void *data = gl.map_buffer_range(GL_SHADER_STORAGE_BUFFER, 0, bytes, GL_MAP_READ_BIT);
    if (!data)
        return false;
    memcpy(out, data, bytes);
    return gl.unmap_buffer(GL_SHADER_STORAGE_BUFFER) != 0;
}

struct Context {
    EGL egl;
    Display owner;
    EGLDisplay display = EGL_NO_DISPLAY;
    EGLContext context = EGL_NO_CONTEXT;
    EGLSurface surface = EGL_NO_SURFACE;
    GL gl;
    GLuint program = 0;
    GLuint buffers[3]{};
    GLint width = -1, height = -1, count = -1, sparse = -1;

    ~Context()
    {
        if (program)
            gl.delete_program(program);
        if (buffers[0])
            gl.delete_buffers(3, buffers);
        if (display != EGL_NO_DISPLAY) {
            egl.make_current(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
            if (surface != EGL_NO_SURFACE)
                egl.destroy_surface(display, surface);
            if (context != EGL_NO_CONTEXT)
                egl.destroy_context(display, context);
            egl.terminate(display);
        }
    }

    bool start(std::string *why)
    {
        if (!egl.open()) {
            *why = "libEGL unavailable";
            return false;
        }
        std::string method;
        make_display(egl, &method, &owner);
        display = owner.display;
        EGLint major = 0, minor = 0;
        if (display == EGL_NO_DISPLAY || !egl.initialize(display, &major, &minor)) {
            *why = "headless EGL display unavailable";
            return false;
        }
        const char *extensions = egl.query_string(display, EGL_EXTENSIONS);
        const bool surfaceless = has_word(extensions, "EGL_KHR_surfaceless_context");
        const EGLint config_attributes[] = {
            EGL_SURFACE_TYPE, surfaceless ? 0 : EGL_PBUFFER_BIT,
            EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
            EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_NONE};
        EGLConfig config = nullptr;
        EGLint configs = 0;
        if (!egl.bind_api(EGL_OPENGL_ES_API) ||
            !egl.choose_config(display, config_attributes, &config, 1, &configs) || !configs) {
            *why = "ES 3 EGL configuration unavailable";
            return false;
        }
        const EGLint context_attributes[] = {
            EGL_CONTEXT_MAJOR_VERSION_KHR, 3, EGL_CONTEXT_MINOR_VERSION_KHR, 1, EGL_NONE};
        context = egl.create_context(display, config, EGL_NO_CONTEXT, context_attributes);
        const EGLint surface_attributes[] = {EGL_WIDTH, 1, EGL_HEIGHT, 1, EGL_NONE};
        if (context != EGL_NO_CONTEXT && !surfaceless)
            surface = egl.create_pbuffer(display, config, surface_attributes);
        if (context == EGL_NO_CONTEXT || (!surfaceless && surface == EGL_NO_SURFACE) ||
            !egl.make_current(display, surface, surface, context)) {
            *why = "ES 3.1 context unavailable";
            return false;
        }
        if (!gl.open(egl)) {
            *why = "ES 3.1 entry points unavailable";
            return false;
        }
#ifndef RGB_WORKER_TEST
        if (software(gl)) {
            *why = "software renderer refused";
            return false;
        }
#endif
        GLint major_gl = 0, minor_gl = 0, invocations = 0, storage = 0;
        gl.get_integer(0x821b, &major_gl);
        gl.get_integer(0x821c, &minor_gl);
        gl.get_integer(GL_MAX_COMPUTE_WORK_GROUP_INVOCATIONS, &invocations);
        gl.get_integer(GL_MAX_COMPUTE_SHADER_STORAGE_BLOCKS, &storage);
        if (major_gl < 3 || (major_gl == 3 && minor_gl < 1) || invocations < 64 || storage < 3) {
            *why = "compute limits insufficient";
            return false;
        }
        program = compile(gl, crk::kRgbShader, why);
        if (!program)
            return false;
        gl.use_program(program);
        width = gl.get_uniform(program, "width");
        height = gl.get_uniform(program, "height");
        count = gl.get_uniform(program, "count");
        sparse = gl.get_uniform(program, "sparse");
        if (width < 0 || height < 0 || count < 0 || sparse < 0) {
            *why = "shader uniforms unavailable";
            return false;
        }
        gl.uniform_1ui(width, 1920);
        gl.uniform_1ui(height, 720);
        gl.uniform_1ui(sparse, 1);
        gl.gen_buffers(3, buffers);
        const size_t sizes[] = {
            sizeof(crs::RgbChannel::atlas), sizeof(crs::RgbChannel::output), sizeof(crs::RgbChannel::ids)};
        for (unsigned i = 0; i < 3; ++i) {
            gl.bind_buffer(GL_SHADER_STORAGE_BUFFER, buffers[i]);
            gl.buffer_data(GL_SHADER_STORAGE_BUFFER, sizes[i], nullptr, GL_DYNAMIC_DRAW);
            gl.bind_buffer_base(GL_SHADER_STORAGE_BUFFER, i, buffers[i]);
        }
        if (!no_error(gl, "initialization")) {
            *why = "buffer initialization failed";
            return false;
        }
        return true;
    }

    bool run(crs::RgbChannel *channel, unsigned n)
    {
        gl.uniform_1ui(count, n);
        const uint64_t start = now_us();
        const crs::RgbRows rows(channel->ids[0], channel->ids[n-1]);
        gl.bind_buffer(GL_SHADER_STORAGE_BUFFER, buffers[0]);
        gl.buffer_sub_data(GL_SHADER_STORAGE_BUFFER, rows.y_offset, rows.y_bytes,
                           channel->atlas + rows.y_offset);
        gl.buffer_sub_data(GL_SHADER_STORAGE_BUFFER, rows.uv_offset, rows.uv_bytes,
                           channel->atlas + rows.uv_offset);
        gl.bind_buffer(GL_SHADER_STORAGE_BUFFER, buffers[2]);
        gl.buffer_sub_data(GL_SHADER_STORAGE_BUFFER, 0, n*sizeof(uint32_t), channel->ids);
        const uint64_t uploaded = now_us();
        if (!no_error(gl, "upload"))
            return false;
        gl.dispatch_compute((n+63)/64, 1, 1);
        gl.memory_barrier(GL_BUFFER_UPDATE_BARRIER_BIT);
        const uint64_t computed = now_us();
        if (!no_error(gl, "dispatch"))
            return false;
        // map_buffer_range is the synchronization point. upload_us measures
        // the three buffer submissions, compute_us the dispatch submission,
        // and read_us includes the GPU wait plus copying and unmapping.
        if (!read_output(gl, buffers[1], channel->output, n*8))
            return false;
        const uint64_t done = now_us();
        if (!no_error(gl, "readback"))
            return false;
        channel->upload_us = uploaded-start;
        channel->compute_us = computed-uploaded;
        channel->read_us = done-computed;
        channel->worker_us = done-start;
        return true;
    }
};

} // namespace

int main()
{
    alarm(18);
    struct stat status{};
    if (fstat(STDIN_FILENO, &status) != 0 || status.st_size != (off_t)sizeof(crs::RgbChannel))
        return fail("invalid shared memory");
    void *mapping = mmap(nullptr, sizeof(crs::RgbChannel), PROT_READ | PROT_WRITE, MAP_SHARED, STDIN_FILENO, 0);
    if (mapping == MAP_FAILED)
        return fail("shared memory mapping failed");
    auto *channel = static_cast<crs::RgbChannel *>(mapping);

    Context context;
    std::string why;
    if (!context.start(&why)) {
        munmap(mapping, sizeof *channel);
        return fail(why.c_str());
    }
    // Compile lazily inside drivers and prove one sparse block before ready.
    memset(channel->atlas, 128, sizeof channel->atlas);
    channel->ids[0] = 0;
    if (!context.run(channel, 1)) {
        munmap(mapping, sizeof *channel);
        return fail("warm-up failed");
    }
    alarm(0);
    if (!message('R')) {
        munmap(mapping, sizeof *channel);
        return 0;
    }
    for (;;) {
        char command = 0;
        const ssize_t bytes = recv(STDOUT_FILENO, &command, 1, 0);
        if (bytes == 0)
            break;
        if (bytes < 0) {
            if (errno == EINTR)
                continue;
            break;
        }
        const unsigned count = channel->count;
        if (command != 'P' || !count || count > crs::RgbChannel::blocks)
            return fail("invalid request");
        for (unsigned i = 0; i < count; ++i) {
            if (channel->ids[i] >= crs::RgbChannel::blocks)
                return fail("invalid block id");
            if (i && channel->ids[i] <= channel->ids[i-1])
                return fail("block ids not strictly increasing");
        }
        if (!context.run(channel, count))
            return fail("GPU work failed");
        if (!message('D'))
            break;
    }
    munmap(mapping, sizeof *channel);
    return 0;
}
