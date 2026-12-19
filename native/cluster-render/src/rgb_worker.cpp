// SPDX-License-Identifier: GPL-3.0-or-later
/* Persistent, display-less GLES worker for the experimental hybrid packer.
 * fd 0 is exactly one shared RgbChannel; fd 1 is a SOCK_SEQPACKET control
 * channel. Picture bytes remain in shared anonymous memory. */
#include "headless_gles.h"
#include "rgb_channel.h"
#include "rgb_compute_shader.h"

#include <errno.h>
#include <signal.h>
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

constexpr unsigned kStartupAlarmSeconds = 45;
constexpr char kStartupAlarmMessage[] = "cluster-rgb-worker: startup timed out\n";

void startup_alarm(int)
{
    // Only async-signal-safe operations are permitted here. This message is
    // captured by the service journal and distinguishes shader warm-up from
    // a protocol or shared-memory failure.
    const ssize_t ignored = write(STDERR_FILENO, kStartupAlarmMessage, sizeof kStartupAlarmMessage - 1);
    (void)ignored;
    _exit(124);
}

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

bool ready_message(int dma_fd)
{
    if (dma_fd < 0)
        return message('R');
    char byte = 'R';
    iovec payload{&byte, 1};
    char control[CMSG_SPACE(sizeof(int))]{};
    msghdr message{};
    message.msg_iov = &payload;
    message.msg_iovlen = 1;
    message.msg_control = control;
    message.msg_controllen = sizeof control;
    cmsghdr *header = CMSG_FIRSTHDR(&message);
    header->cmsg_level = SOL_SOCKET;
    header->cmsg_type = SCM_RIGHTS;
    header->cmsg_len = CMSG_LEN(sizeof(int));
    memcpy(CMSG_DATA(header), &dma_fd, sizeof dma_fd);
    return sendmsg(STDOUT_FILENO, &message, MSG_NOSIGNAL) == 1;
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
    using GLsync = void *;
    using GLuint64 = uint64_t;
    using FenceSync = GLsync (*)(GLenum, GLbitfield);
    using DeleteSync = void (*)(GLsync);
    using ClientWaitSync = GLenum (*)(GLsync, GLbitfield, GLuint64);
    using EGLImage = void *;
    using CreateImage = EGLImage (*)(EGLDisplay, EGLContext, EGLenum, void *, const EGLint *);
    using DestroyImage = EGLBoolean (*)(EGLDisplay, EGLImage);
    using GenQueries = void (*)(GLsizei, GLuint *);
    using DeleteQueries = void (*)(GLsizei, const GLuint *);
    using BeginQuery = void (*)(GLenum, GLuint);
    using EndQuery = void (*)(GLenum);
    using GetQueryObject = void (*)(GLuint, GLenum, GLuint *);
    using GetQueryObject64 = void (*)(GLuint, GLenum, GLuint64 *);
    using GenTextures = void (*)(GLsizei, GLuint *);
    using DeleteTextures = void (*)(GLsizei, const GLuint *);
    using BindTexture = void (*)(GLenum, GLuint);
    using TexParameter = void (*)(GLenum, GLenum, GLint);
    using ImageTexture = void (*)(GLenum, EGLImage);
    using Uniform1i = void (*)(GLint, GLint);
    using TexImage = void (*)(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *);
    using TexSubImage = void (*)(GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const void *);
    using DestroyBo = void (*)(void *);
    using MapBo = void *(*)(void *, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t *, void **);
    using UnmapBo = void (*)(void *, void *);
    static constexpr GLenum sync_gpu_commands_complete = 0x9117;
    static constexpr GLbitfield sync_flush_commands_bit = 0x1;
    static constexpr GLenum already_signaled = 0x911a;
    static constexpr GLenum condition_satisfied = 0x911c;
    static constexpr GLenum time_elapsed = 0x88bf;
    static constexpr GLenum query_result = 0x8866;
    static constexpr GLenum query_result_available = 0x8867;
    static constexpr GLenum gpu_disjoint = 0x8fbb;
    static constexpr GLenum texture_2d = 0x0de1;
    static constexpr GLenum texture_min_filter = 0x2801;
    static constexpr GLenum texture_mag_filter = 0x2800;
    static constexpr GLenum nearest = 0x2600;
    static constexpr unsigned chunk_blocks = 8192;

    EGL egl;
    Display owner;
    EGLDisplay display = EGL_NO_DISPLAY;
    EGLContext context = EGL_NO_CONTEXT;
    EGLSurface surface = EGL_NO_SURFACE;
    GL gl;
    GLuint program = 0;
    GLuint buffers[2][3]{};
    FenceSync fence_sync = nullptr;
    DeleteSync delete_sync = nullptr;
    ClientWaitSync client_wait_sync = nullptr;
    CreateImage create_image = nullptr;
    DestroyImage destroy_image = nullptr;
    GenQueries gen_queries = nullptr;
    DeleteQueries delete_queries = nullptr;
    BeginQuery begin_query = nullptr;
    EndQuery end_query = nullptr;
    GetQueryObject get_query_object = nullptr;
    GetQueryObject64 get_query_object64 = nullptr;
    GenTextures gen_textures = nullptr;
    DeleteTextures delete_textures = nullptr;
    BindTexture bind_texture = nullptr;
    TexParameter tex_parameter = nullptr;
    ImageTexture image_texture = nullptr;
    Uniform1i uniform_1i = nullptr;
    TexImage tex_image = nullptr;
    TexSubImage tex_sub_image = nullptr;
    DestroyBo destroy_bo = nullptr;
    MapBo map_bo = nullptr;
    UnmapBo unmap_bo = nullptr;
    GLuint queries[2]{};
    GLuint dma_texture = 0;
    EGLImage dma_image = nullptr;
    void *dma_bo = nullptr;
    int dma_fd = -1;
    uint32_t dma_stride = 0, dma_size = 0;
    uint32_t capabilities = 0;
    GLint width = -1, height = -1, count = -1, sparse = -1, detect_changes = -1;
    GLint dma_input = -1, dma_atlas = -1;

    // One isolated CPU -> GBM -> EGL -> GLES round trip before warm-up.
    // No map data or production SSBOs are involved. A driver advertising
    // import may still reject linear buffers or expose a different layout.
    bool probe_dma_buf(const char *extensions)
    {
        if (!owner.gbm || !(capabilities & crs::RgbChannel::DmaBufImport) ||
            !has_word(extensions, "GL_OES_EGL_image"))
            return false;
        auto create = symbol<void *(*)(void *, uint32_t, uint32_t, uint32_t, uint32_t)>(owner.gbm_lib, "gbm_bo_create");
        auto destroy = symbol<void (*)(void *)>(owner.gbm_lib, "gbm_bo_destroy");
        auto export_fd = symbol<int (*)(void *)>(owner.gbm_lib, "gbm_bo_get_fd");
        auto pitch = symbol<uint32_t (*)(void *)>(owner.gbm_lib, "gbm_bo_get_stride");
        auto map = symbol<void *(*)(void *, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t *, void **)>(
            owner.gbm_lib, "gbm_bo_map");
        auto unmap = symbol<void (*)(void *, void *)>(owner.gbm_lib, "gbm_bo_unmap");
        using Gen = void (*)(GLsizei, GLuint *);
        using Delete = void (*)(GLsizei, const GLuint *);
        using Bind = void (*)(GLenum, GLuint);
        auto gen_rb = gl.load<Gen>(egl, "glGenRenderbuffers");
        auto bind_rb = gl.load<Bind>(egl, "glBindRenderbuffer");
        auto delete_rb = gl.load<Delete>(egl, "glDeleteRenderbuffers");
        auto gen_fb = gl.load<Gen>(egl, "glGenFramebuffers");
        auto bind_fb = gl.load<Bind>(egl, "glBindFramebuffer");
        auto delete_fb = gl.load<Delete>(egl, "glDeleteFramebuffers");
        auto target = gl.load<void (*)(GLenum, EGLImage)>(egl, "glEGLImageTargetRenderbufferStorageOES");
        auto attach = gl.load<void (*)(GLenum, GLenum, GLenum, GLuint)>(egl, "glFramebufferRenderbuffer");
        auto read = gl.load<void (*)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void *)>(egl, "glReadPixels");
        if (!create || !destroy || !export_fd || !pitch || !map || !unmap || !gen_rb || !bind_rb ||
            !delete_rb || !gen_fb || !bind_fb || !delete_fb || !target || !attach || !read)
            return false;
        constexpr EGLint abgr8888 = 0x34324241; // DRM_FORMAT_ABGR8888
        constexpr unsigned side = 16;
        void *bo = create(owner.gbm, side, side, abgr8888, (1u << 2) | (1u << 4)); // rendering, linear
        if (!bo)
            return false;
        uint8_t pattern[side][side*4];
        uint32_t stride = 0;
        void *token = nullptr;
        auto *dst = static_cast<uint8_t *>(map(bo, 0, 0, side, side, 2, &stride, &token)); // write
        if (!dst || dst == MAP_FAILED) {
            destroy(bo);
            return false;
        }
        for (unsigned y = 0; y < side; ++y) {
            for (unsigned x = 0; x < side*4; ++x)
                pattern[y][x] = uint8_t(17*y + x);
            memcpy(dst + y*stride, pattern[y], side*4);
        }
        unmap(bo, token);
        const int fd = export_fd(bo);
        const EGLint attrs[] = {EGL_WIDTH, side, EGL_HEIGHT, side, 0x3271, abgr8888,
                                0x3272, fd, 0x3273, 0, 0x3274, EGLint(pitch(bo)), EGL_NONE};
        EGLImage image = fd < 0 ? nullptr : create_image(display, EGL_NO_CONTEXT, 0x3270, nullptr, attrs);
        if (fd >= 0)
            close(fd);
        destroy(bo);
        if (!image)
            return false;
        constexpr GLenum rb = 0x8d41, fb = 0x8d40, color = 0x8ce0;
        GLuint r = 0, f = 0;
        gen_rb(1, &r);
        bind_rb(rb, r);
        target(rb, image);
        gen_fb(1, &f);
        bind_fb(fb, f);
        attach(fb, color, rb, r);
        uint8_t pixels[sizeof pattern]{};
        read(0, 0, side, side, 0x1908, 0x1401, pixels); // RGBA, unsigned byte
        bind_fb(fb, 0);
        bind_rb(rb, 0);
        delete_fb(1, &f);
        delete_rb(1, &r);
        destroy_image(display, image);
        return no_error(gl, "DMA-BUF probe") && !memcmp(pattern, pixels, sizeof pixels);
    }

    bool setup_dma_input(const char *extensions)
    {
        if (!(capabilities & crs::RgbChannel::DmaBufVerified) ||
            !has_word(extensions, "GL_OES_EGL_image"))
            return false;
        auto create = symbol<void *(*)(void *, uint32_t, uint32_t, uint32_t, uint32_t)>(owner.gbm_lib, "gbm_bo_create");
        auto export_fd = symbol<int (*)(void *)>(owner.gbm_lib, "gbm_bo_get_fd");
        auto pitch = symbol<uint32_t (*)(void *)>(owner.gbm_lib, "gbm_bo_get_stride");
        map_bo = symbol<MapBo>(owner.gbm_lib, "gbm_bo_map");
        unmap_bo = symbol<UnmapBo>(owner.gbm_lib, "gbm_bo_unmap");
        destroy_bo = symbol<DestroyBo>(owner.gbm_lib, "gbm_bo_destroy");
        gen_textures = gl.load<GenTextures>(egl, "glGenTextures");
        delete_textures = gl.load<DeleteTextures>(egl, "glDeleteTextures");
        bind_texture = gl.load<BindTexture>(egl, "glBindTexture");
        tex_parameter = gl.load<TexParameter>(egl, "glTexParameteri");
        image_texture = gl.load<ImageTexture>(egl, "glEGLImageTargetTexture2DOES");
        if (!create || !export_fd || !pitch || !destroy_bo || !gen_textures || !delete_textures ||
            !bind_texture || !tex_parameter || !image_texture)
            return false;
        constexpr EGLint abgr8888 = 0x34324241; // four atlas bytes per texel
        constexpr uint32_t texture_width = 1920 / 4, texture_height = 720 * 3 / 2;
        dma_bo = create(owner.gbm, texture_width, texture_height, abgr8888, (1u << 2) | (1u << 4));
        if (!dma_bo)
            return false;
        dma_stride = pitch(dma_bo);
        dma_size = dma_stride * texture_height;
        dma_fd = export_fd(dma_bo);
        bool worker_mappable = false;
        if (map_bo && unmap_bo) {
            uint32_t mapped_stride = 0;
            void *token = nullptr;
            void *mapped = map_bo(dma_bo, 0, 0, texture_width, texture_height, 2,
                                  &mapped_stride, &token); // write
            if (mapped && mapped != MAP_FAILED && mapped_stride >= crs::RgbRows::width) {
                worker_mappable = true;
                unmap_bo(dma_bo, token);
            } else if (mapped && mapped != MAP_FAILED) {
                unmap_bo(dma_bo, token);
            }
        }
        const EGLint attrs[] = {EGL_WIDTH, EGLint(texture_width), EGL_HEIGHT, EGLint(texture_height),
                                0x3271, abgr8888, 0x3272, dma_fd, 0x3273, 0,
                                0x3274, EGLint(dma_stride), EGL_NONE};
        dma_image = dma_fd < 0 ? nullptr : create_image(display, EGL_NO_CONTEXT, 0x3270, nullptr, attrs);
        if (!dma_image)
            return false;
        gen_textures(1, &dma_texture);
        bind_texture(texture_2d, dma_texture);
        tex_parameter(texture_2d, texture_min_filter, nearest);
        tex_parameter(texture_2d, texture_mag_filter, nearest);
        image_texture(texture_2d, dma_image);
        bind_texture(texture_2d, 0);
        if (!no_error(gl, "DMA-BUF texture"))
            return false;
        capabilities |= crs::RgbChannel::DmaBufInput;
        if (worker_mappable)
            capabilities |= crs::RgbChannel::DmaBufWorkerMap;
        return true;
    }

#ifdef RGB_WORKER_TEST
    bool setup_test_texture()
    {
        gen_textures = gl.load<GenTextures>(egl, "glGenTextures");
        delete_textures = gl.load<DeleteTextures>(egl, "glDeleteTextures");
        bind_texture = gl.load<BindTexture>(egl, "glBindTexture");
        tex_parameter = gl.load<TexParameter>(egl, "glTexParameteri");
        tex_image = gl.load<TexImage>(egl, "glTexImage2D");
        tex_sub_image = gl.load<TexSubImage>(egl, "glTexSubImage2D");
        if (!gen_textures || !delete_textures || !bind_texture || !tex_parameter || !tex_image || !tex_sub_image)
            return false;
        gen_textures(1, &dma_texture);
        bind_texture(texture_2d, dma_texture);
        tex_parameter(texture_2d, texture_min_filter, nearest);
        tex_parameter(texture_2d, texture_mag_filter, nearest);
        tex_image(texture_2d, 0, 0x8058, 480, 1080, 0, 0x1908, 0x1401, nullptr);
        bind_texture(texture_2d, 0);
        return no_error(gl, "test atlas texture");
    }
#endif

    ~Context()
    {
        if (dma_texture && delete_textures)
            delete_textures(1, &dma_texture);
        if (dma_image && destroy_image)
            destroy_image(display, dma_image);
        if (dma_fd >= 0)
            close(dma_fd);
        if (dma_bo && destroy_bo)
            destroy_bo(dma_bo);
        if (program)
            gl.delete_program(program);
        for (auto &slot : buffers)
            if (slot[0])
                gl.delete_buffers(3, slot);
        if (queries[0] && delete_queries)
            delete_queries(2, queries);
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
        // Import support is first proved with a tiny round trip, then the
        // production atlas gets its own exported texture when allocation works.
        create_image = reinterpret_cast<CreateImage>(egl.get_proc("eglCreateImageKHR"));
        destroy_image = reinterpret_cast<DestroyImage>(egl.get_proc("eglDestroyImageKHR"));
        if (create_image && destroy_image && has_word(extensions, "EGL_EXT_image_dma_buf_import")) {
            capabilities |= crs::RgbChannel::DmaBufImport;
            if (has_word(extensions, "EGL_EXT_image_dma_buf_import_modifiers"))
                capabilities |= crs::RgbChannel::DmaBufModifiers;
        }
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
        fence_sync = gl.load<FenceSync>(egl, "glFenceSync");
        delete_sync = gl.load<DeleteSync>(egl, "glDeleteSync");
        client_wait_sync = gl.load<ClientWaitSync>(egl, "glClientWaitSync");
        if (fence_sync && delete_sync && client_wait_sync)
            capabilities |= crs::RgbChannel::AsyncPipeline;
        const char *gl_extensions = reinterpret_cast<const char *>(gl.get_string(0x1f03));
        gen_queries = gl.load<GenQueries>(egl, "glGenQueriesEXT");
        delete_queries = gl.load<DeleteQueries>(egl, "glDeleteQueriesEXT");
        begin_query = gl.load<BeginQuery>(egl, "glBeginQueryEXT");
        end_query = gl.load<EndQuery>(egl, "glEndQueryEXT");
        get_query_object = gl.load<GetQueryObject>(egl, "glGetQueryObjectuivEXT");
        get_query_object64 = gl.load<GetQueryObject64>(egl, "glGetQueryObjectui64vEXT");
        if (has_word(gl_extensions, "GL_EXT_disjoint_timer_query") && gen_queries && delete_queries &&
            begin_query && end_query && get_query_object && get_query_object64) {
            capabilities |= crs::RgbChannel::GpuTimer;
            gen_queries(2, queries);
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
        if (probe_dma_buf(gl_extensions))
            capabilities |= crs::RgbChannel::DmaBufVerified;
#ifdef RGB_WORKER_TEST
        const bool dma_ready = setup_dma_input(gl_extensions);
        if (!dma_ready)
            setup_test_texture();
#else
        setup_dma_input(gl_extensions);
#endif
        program = compile(gl, crk::kRgbShader, why);
        if (!program)
            return false;
        gl.use_program(program);
        width = gl.get_uniform(program, "width");
        height = gl.get_uniform(program, "height");
        count = gl.get_uniform(program, "count");
        sparse = gl.get_uniform(program, "sparse");
        detect_changes = gl.get_uniform(program, "detectChanges");
        dma_input = gl.get_uniform(program, "dmaInput");
        dma_atlas = gl.get_uniform(program, "dmaAtlas");
        uniform_1i = gl.load<Uniform1i>(egl, "glUniform1i");
        if (width < 0 || height < 0 || count < 0 || sparse < 0 || detect_changes < 0 || dma_input < 0 ||
            dma_atlas < 0 || !uniform_1i) {
            *why = "shader uniforms unavailable";
            return false;
        }
        gl.uniform_1ui(width, 1920);
        gl.uniform_1ui(height, 720);
        gl.uniform_1ui(sparse, 1);
        uniform_1i(dma_atlas, 0);
        capabilities |= crs::RgbChannel::FusedDetection;
        const size_t sizes[] = {
            sizeof(crs::RgbChannel::atlas) + sizeof(crs::RgbChannel::reference),
            sizeof(crs::RgbChannel::output), sizeof(crs::RgbChannel::ids)};
        for (unsigned slot = 0; slot < 2; ++slot) {
            gl.gen_buffers(3, buffers[slot]);
            for (unsigned i = 0; i < 3; ++i) {
                gl.bind_buffer(GL_SHADER_STORAGE_BUFFER, buffers[slot][i]);
                gl.buffer_data(GL_SHADER_STORAGE_BUFFER, sizes[i], nullptr, GL_DYNAMIC_DRAW);
            }
        }
        if (!no_error(gl, "initialization")) {
            *why = "buffer initialization failed";
            return false;
        }
        return true;
    }

    bool run(crs::RgbChannel *channel, unsigned n)
    {
        const uint64_t start = now_us();
        uint64_t upload_us = 0, dispatch_us = 0, sync_us = 0, copy_us = 0, gpu_ns = 0;
        const bool measure_gpu = channel->measure_gpu && queries[0];
        bool dma = channel->dma_active && (capabilities & crs::RgbChannel::DmaBufInput);
#ifdef RGB_WORKER_TEST
        const bool synthetic_dma = channel->dma_active == 2 && dma_texture && tex_sub_image;
        dma = dma || synthetic_dma;
#endif
        bool gpu_timer_valid = measure_gpu;
        const bool pipelined = capabilities & crs::RgbChannel::AsyncPipeline;
        const unsigned chunk_size = pipelined ? chunk_blocks : n;
        const unsigned chunks = (n + chunk_size - 1) / chunk_size;
        GLsync fences[2]{};
        unsigned offsets[2]{}, counts[2]{};

        // A DMA-BUF export may be usable by EGL while its file descriptor
        // rejects mmap() in the parent. GBM still owns the allocation and
        // can provide a coherent CPU mapping here. Copy the same bounded
        // rows staged through the shared channel, then unmap before GLES
        // samples the image.
        if (channel->dma_active == crs::RgbChannel::DmaWorkerMap) {
            if (!(capabilities & crs::RgbChannel::DmaBufWorkerMap) || !map_bo || !unmap_bo) {
                channel->dma_active = crs::RgbChannel::DmaDisabled;
                dma = false;
            }
            const crs::RgbRows rows(channel->ids[0], channel->ids[n-1]);
            uint32_t stride = 0;
            void *token = nullptr;
            const uint64_t copy_start = now_us();
            const bool attempted = dma;
            auto *mapping = dma ? static_cast<uint8_t *>(map_bo(dma_bo, 0, 0, 480, 1080, 2,
                                                                 &stride, &token)) // write
                                : nullptr;
            const bool source_bounds = rows.y_offset + rows.y_bytes <= sizeof channel->atlas &&
                                       rows.uv_offset + rows.uv_bytes <= sizeof channel->atlas;
            const bool destination_bounds = stride >= crs::RgbRows::width &&
                                            size_t(stride) * 1080 <= dma_size;
            if (!mapping || mapping == MAP_FAILED || !source_bounds || !destination_bounds) {
                const int error = errno;
                if (mapping && mapping != MAP_FAILED)
                    unmap_bo(dma_bo, token);
                fprintf(stderr, "cluster-rgb-worker: DMA-BUF worker mapping disabled: %s stride=%u size=%u\n",
                        !attempted ? "capability unavailable" :
                        (!mapping || mapping == MAP_FAILED ? strerror(error) : "invalid bounds"),
                        stride, dma_size);
                capabilities &= ~uint32_t(crs::RgbChannel::DmaBufWorkerMap);
                channel->dma_active = crs::RgbChannel::DmaDisabled;
                dma = false;
            } else {
                const auto copy = [&](size_t offset, size_t bytes) {
                    const size_t first = offset / crs::RgbRows::width;
                    const size_t rows_count = bytes / crs::RgbRows::width;
                    for (size_t row = 0; row < rows_count; ++row)
                        memcpy(mapping + (first + row) * stride,
                               channel->atlas + offset + row * crs::RgbRows::width,
                               crs::RgbRows::width);
                };
                copy(rows.y_offset, rows.y_bytes);
                copy(rows.uv_offset, rows.uv_bytes);
                unmap_bo(dma_bo, token);
                upload_us += now_us() - copy_start;
            }
        }

        const auto collect = [&](unsigned slot) {
            const uint64_t sync_start = now_us();
            if (fences[slot]) {
                const GLenum status = client_wait_sync(fences[slot], sync_flush_commands_bit, 100000000);
                delete_sync(fences[slot]);
                fences[slot] = nullptr;
                if (status != already_signaled && status != condition_satisfied)
                    return false;
            }
            const uint64_t synced = now_us();
            if (!read_output(gl, buffers[slot][1], channel->output + offsets[slot]*8, counts[slot]*8))
                return false;
            if (channel->detect_changes) {
                if (!read_output(gl, buffers[slot][2],
                                 reinterpret_cast<uint8_t *>(channel->changed + offsets[slot]),
                                 counts[slot]*sizeof(uint32_t)))
                    return false;
                for (unsigned j = 0; j < counts[slot]; ++j)
                    channel->changed[offsets[slot]+j] >>= 31;
            }
            const uint64_t copied = now_us();
            sync_us += synced-sync_start;
            copy_us += copied-synced;
            // Availability is queried after the fence, without asking the
            // timer API itself to wait. A partial or disjoint sample is
            // reported as zero rather than a misleading truncated total.
            if (measure_gpu) {
                GLuint available = 0;
                get_query_object(queries[slot], query_result_available, &available);
                GLint disjoint = 0;
                gl.get_integer(gpu_disjoint, &disjoint);
                if (available && !disjoint) {
                    GLuint64 elapsed = 0;
                    get_query_object64(queries[slot], query_result, &elapsed);
                    gpu_ns += elapsed;
                } else
                    gpu_timer_valid = false;
            }
            return true;
        };

        // Alternate complete SSBO sets. This lets the driver work on the
        // newly submitted chunk while the CPU collects the preceding one.
        for (unsigned chunk = 0; chunk < chunks; ++chunk) {
            const unsigned slot = chunk & 1;
            if (chunk >= 2 && !collect(slot))
                return false;
            const unsigned offset = chunk * chunk_size;
            const unsigned amount = std::min(chunk_size, n-offset);
            offsets[slot] = offset;
            counts[slot] = amount;
            const crs::RgbRows rows(channel->ids[offset], channel->ids[offset+amount-1]);
            const uint64_t upload_start = now_us();
#ifdef RGB_WORKER_TEST
            if (synthetic_dma && chunk == 0) {
                bind_texture(texture_2d, dma_texture);
                tex_sub_image(texture_2d, 0, 0, 0, 480, 1080, 0x1908, 0x1401, channel->atlas);
            }
#endif
            gl.bind_buffer(GL_SHADER_STORAGE_BUFFER, buffers[slot][0]);
            if (!dma) {
                gl.buffer_sub_data(GL_SHADER_STORAGE_BUFFER, rows.y_offset, rows.y_bytes,
                                   channel->atlas + rows.y_offset);
                gl.buffer_sub_data(GL_SHADER_STORAGE_BUFFER, rows.uv_offset, rows.uv_bytes,
                                   channel->atlas + rows.uv_offset);
            }
            if (channel->detect_changes) {
                const size_t reference = sizeof(channel->atlas);
                gl.buffer_sub_data(GL_SHADER_STORAGE_BUFFER, reference + rows.y_offset, rows.y_bytes,
                                   channel->reference + rows.y_offset);
                gl.buffer_sub_data(GL_SHADER_STORAGE_BUFFER, reference + rows.uv_offset, rows.uv_bytes,
                                   channel->reference + rows.uv_offset);
            }
            gl.bind_buffer(GL_SHADER_STORAGE_BUFFER, buffers[slot][2]);
            gl.buffer_sub_data(GL_SHADER_STORAGE_BUFFER, 0, amount*sizeof(uint32_t), channel->ids+offset);
            const uint64_t uploaded = now_us();
            upload_us += uploaded-upload_start;
            if (!no_error(gl, "upload"))
                return false;
            for (unsigned binding = 0; binding < 3; ++binding)
                gl.bind_buffer_base(GL_SHADER_STORAGE_BUFFER, binding, buffers[slot][binding]);
            gl.uniform_1ui(count, amount);
            gl.uniform_1ui(detect_changes, channel->detect_changes != 0);
            gl.uniform_1ui(dma_input, dma);
            if (dma)
                bind_texture(texture_2d, dma_texture);
            const uint64_t dispatch_start = now_us();
            if (measure_gpu)
                begin_query(time_elapsed, queries[slot]);
            gl.dispatch_compute((amount+63)/64, 1, 1);
            if (measure_gpu)
                end_query(time_elapsed);
            gl.memory_barrier(GL_BUFFER_UPDATE_BARRIER_BIT);
            if (pipelined)
                fences[slot] = fence_sync(sync_gpu_commands_complete, 0);
            const uint64_t dispatched = now_us();
            dispatch_us += dispatched-dispatch_start;
            if (!no_error(gl, "dispatch") || (pipelined && !fences[slot]))
                return false;
        }
        const unsigned pending = std::min(chunks, 2u);
        for (unsigned i = pending; i; --i) {
            const unsigned chunk = chunks-i;
            if (!collect(chunk & 1))
                return false;
        }
        const uint64_t done = now_us();
        if (!no_error(gl, "readback"))
            return false;
        channel->upload_us = upload_us;
        channel->compute_us = dispatch_us;
        channel->sync_us = sync_us;
        channel->copy_us = copy_us;
        channel->read_us = sync_us + copy_us;
        channel->worker_us = done-start;
        channel->capabilities = capabilities;
        channel->chunks = chunks;
        channel->dma_used = dma ? channel->dma_active : crs::RgbChannel::DmaDisabled;
        channel->gpu_ns = gpu_timer_valid ? gpu_ns : 0;
        channel->changed_count = 0;
        if (channel->detect_changes)
            for (unsigned i = 0; i < n; ++i)
                channel->changed_count += channel->changed[i] != 0;
        return true;
    }
};

} // namespace

int main()
{
    struct sigaction alarm_action{};
    alarm_action.sa_handler = startup_alarm;
    sigemptyset(&alarm_action.sa_mask);
    sigaction(SIGALRM, &alarm_action, nullptr);
    alarm(kStartupAlarmSeconds);
    struct stat status{};
    if (fstat(STDIN_FILENO, &status) != 0 || status.st_size != (off_t)sizeof(crs::RgbChannel))
        return fail("invalid shared memory");
    void *mapping = mmap(nullptr, sizeof(crs::RgbChannel), PROT_READ | PROT_WRITE, MAP_SHARED, STDIN_FILENO, 0);
    if (mapping == MAP_FAILED)
        return fail("shared memory mapping failed");
    auto *channel = static_cast<crs::RgbChannel *>(mapping);

    fprintf(stderr, "cluster-rgb-worker: startup context\n");
    Context context;
    std::string why;
    if (!context.start(&why)) {
        munmap(mapping, sizeof *channel);
        return fail(why.c_str());
    }
    fprintf(stderr, "cluster-rgb-worker: startup warm-up\n");
    channel->capabilities = context.capabilities;
    channel->dma_stride = context.capabilities & crs::RgbChannel::DmaBufInput ? context.dma_stride : 0;
    channel->dma_size = context.capabilities & crs::RgbChannel::DmaBufInput ? context.dma_size : 0;
    fprintf(stderr, "cluster-rgb-worker: dma_buf_import=%d modifiers=%d async_pipeline=%d gpu_timer=%d "
                    "fused_detection=%d dma_buf_input=%d worker_map=%d source=%s\n",
            !!(context.capabilities & crs::RgbChannel::DmaBufImport),
            !!(context.capabilities & crs::RgbChannel::DmaBufModifiers),
            !!(context.capabilities & crs::RgbChannel::AsyncPipeline),
            !!(context.capabilities & crs::RgbChannel::GpuTimer),
            !!(context.capabilities & crs::RgbChannel::FusedDetection),
            !!(context.capabilities & crs::RgbChannel::DmaBufInput),
            !!(context.capabilities & crs::RgbChannel::DmaBufWorkerMap),
            context.capabilities & crs::RgbChannel::DmaBufInput ? "dma-buf" : "memfd");
    // Compile lazily inside drivers and prove one sparse block before ready.
    memset(channel->atlas, 128, sizeof channel->atlas);
    channel->detect_changes = 0;
    channel->ids[0] = 0;
    if (!context.run(channel, 1)) {
        munmap(mapping, sizeof *channel);
        return fail("warm-up failed");
    }
    alarm(0);
    fprintf(stderr, "cluster-rgb-worker: startup ready\n");
    if (!ready_message(context.capabilities & crs::RgbChannel::DmaBufInput ? context.dma_fd : -1)) {
        munmap(mapping, sizeof *channel);
        return 0;
    }
    if (context.dma_fd >= 0) {
        close(context.dma_fd);
        context.dma_fd = -1;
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
