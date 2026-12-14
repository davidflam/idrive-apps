// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef CRK_HEADLESS_GLES_H
#define CRK_HEADLESS_GLES_H

#include <dlfcn.h>
#include <fcntl.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>

#include <string>

namespace crk {
namespace gpu {

using EGLBoolean = unsigned int;
using EGLenum = unsigned int;
using EGLint = int;
using EGLDisplay = void *;
using EGLConfig = void *;
using EGLContext = void *;
using EGLSurface = void *;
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
constexpr EGLenum EGL_OPENGL_ES_API = 0x30a0;
constexpr EGLenum EGL_PLATFORM_GBM_KHR = 0x31d7;
constexpr EGLenum EGL_PLATFORM_SURFACELESS_MESA = 0x31dd;
constexpr EGLint EGL_NONE = 0x3038;
constexpr EGLint EGL_EXTENSIONS = 0x3055;
constexpr EGLint EGL_VENDOR = 0x3053;
constexpr EGLint EGL_VERSION = 0x3054;
constexpr EGLint EGL_SURFACE_TYPE = 0x3033;
constexpr EGLint EGL_PBUFFER_BIT = 1;
constexpr EGLint EGL_RENDERABLE_TYPE = 0x3040;
constexpr EGLint EGL_OPENGL_ES3_BIT = 0x40;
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
constexpr GLenum GL_MAP_READ_BIT = 1;
constexpr GLbitfield GL_BUFFER_UPDATE_BARRIER_BIT = 0x200;
constexpr GLenum GL_MAX_COMPUTE_WORK_GROUP_INVOCATIONS = 0x90eb;
constexpr GLenum GL_MAX_COMPUTE_SHADER_STORAGE_BLOCKS = 0x90db;
constexpr GLenum GL_MAX_COMPUTE_ATOMIC_COUNTERS = 0x8265;
constexpr GLenum GL_NO_ERROR = 0;

inline bool has_word(const char *words, const char *word)
{
    if (!words || !word || !*word)
        return false;
    const size_t n = strlen(word);
    for (const char *p = words; (p = strstr(p, word)); p += n)
        if ((p == words || p[-1] == ' ') && (!p[n] || p[n] == ' '))
            return true;
    return false;
}

template <typename T> inline T symbol(void *lib, const char *name)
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
#define CRK_EGL_LOAD(member, name) member = symbol<decltype(member)>(lib, name)
        CRK_EGL_LOAD(initialize, "eglInitialize");
        CRK_EGL_LOAD(terminate, "eglTerminate");
        CRK_EGL_LOAD(bind_api, "eglBindAPI");
        CRK_EGL_LOAD(choose_config, "eglChooseConfig");
        CRK_EGL_LOAD(create_context, "eglCreateContext");
        CRK_EGL_LOAD(destroy_context, "eglDestroyContext");
        CRK_EGL_LOAD(create_pbuffer, "eglCreatePbufferSurface");
        CRK_EGL_LOAD(destroy_surface, "eglDestroySurface");
        CRK_EGL_LOAD(make_current, "eglMakeCurrent");
        CRK_EGL_LOAD(query_string, "eglQueryString");
        CRK_EGL_LOAD(get_proc, "eglGetProcAddress");
#undef CRK_EGL_LOAD
        if (!initialize || !terminate || !bind_api || !choose_config || !create_context || !destroy_context ||
            !create_pbuffer || !destroy_surface || !make_current || !query_string || !get_proc)
            return false;
        get_platform_display = symbol<decltype(get_platform_display)>(lib, "eglGetPlatformDisplay");
        if (!get_platform_display)
            get_platform_display = reinterpret_cast<decltype(get_platform_display)>(get_proc("eglGetPlatformDisplayEXT"));
        return true;
    }
};

struct Display {
    EGLDisplay display = EGL_NO_DISPLAY;
    void *gbm_lib = nullptr, *gbm = nullptr;
    int fd = -1;
    void (*gbm_destroy)(void *) = nullptr;
    Display() = default;
    Display(const Display &) = delete;
    Display &operator=(const Display &) = delete;
    ~Display()
    {
        if (gbm_destroy && gbm) gbm_destroy(gbm);
        if (gbm_lib) dlclose(gbm_lib);
        if (fd >= 0) close(fd);
    }
};

inline void make_display(EGL &egl, std::string *method, Display *d)
{
    const char *extensions = egl.query_string(EGL_NO_DISPLAY, EGL_EXTENSIONS);
    if (egl.get_platform_display &&
        (has_word(extensions, "EGL_KHR_platform_gbm") || has_word(extensions, "EGL_MESA_platform_gbm"))) {
        d->fd = open("/dev/dri/renderD128", O_RDWR | O_CLOEXEC);
        d->gbm_lib = dlopen("libgbm.so.1", RTLD_NOW | RTLD_LOCAL);
        auto create = d->gbm_lib ? symbol<void *(*)(int)>(d->gbm_lib, "gbm_create_device") : nullptr;
        d->gbm_destroy = d->gbm_lib ? symbol<void (*)(void *)>(d->gbm_lib, "gbm_device_destroy") : nullptr;
        if (d->fd >= 0 && create && d->gbm_destroy && (d->gbm = create(d->fd))) {
            d->display = egl.get_platform_display(EGL_PLATFORM_GBM_KHR, d->gbm, nullptr);
            if (d->display != EGL_NO_DISPLAY) {
                *method = "gbm renderD128";
                return;
            }
        }
    }
    if (egl.get_platform_display && has_word(extensions, "EGL_MESA_platform_surfaceless")) {
        d->display = egl.get_platform_display(EGL_PLATFORM_SURFACELESS_MESA, nullptr, nullptr);
        if (d->display != EGL_NO_DISPLAY) *method = "surfaceless";
    }
}

struct GL {
    void *lib = nullptr;
    const unsigned char *(*get_string)(GLenum) = nullptr;
    void (*get_integer)(GLenum, GLint *) = nullptr;
    GLenum (*get_error)() = nullptr;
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
    template <typename T> T load(EGL &egl, const char *name) {
        void *p = lib ? dlsym(lib, name) : nullptr;
        if (!p) p = egl.get_proc(name);
        return reinterpret_cast<T>(p);
    }
    bool open(EGL &egl)
    {
        lib = dlopen("libGLESv2.so.2", RTLD_NOW | RTLD_LOCAL);
#define CRK_GL_LOAD(member, name) member = load<decltype(member)>(egl, name)
        CRK_GL_LOAD(get_string, "glGetString"); CRK_GL_LOAD(get_integer, "glGetIntegerv");
        CRK_GL_LOAD(get_error, "glGetError"); CRK_GL_LOAD(create_shader, "glCreateShader");
        CRK_GL_LOAD(shader_source, "glShaderSource"); CRK_GL_LOAD(compile_shader, "glCompileShader");
        CRK_GL_LOAD(get_shader, "glGetShaderiv"); CRK_GL_LOAD(get_shader_log, "glGetShaderInfoLog");
        CRK_GL_LOAD(delete_shader, "glDeleteShader"); CRK_GL_LOAD(create_program, "glCreateProgram");
        CRK_GL_LOAD(attach_shader, "glAttachShader"); CRK_GL_LOAD(link_program, "glLinkProgram");
        CRK_GL_LOAD(get_program, "glGetProgramiv"); CRK_GL_LOAD(get_program_log, "glGetProgramInfoLog");
        CRK_GL_LOAD(delete_program, "glDeleteProgram"); CRK_GL_LOAD(use_program, "glUseProgram");
        CRK_GL_LOAD(get_uniform, "glGetUniformLocation"); CRK_GL_LOAD(uniform_1ui, "glUniform1ui");
        CRK_GL_LOAD(gen_buffers, "glGenBuffers"); CRK_GL_LOAD(delete_buffers, "glDeleteBuffers");
        CRK_GL_LOAD(bind_buffer, "glBindBuffer"); CRK_GL_LOAD(buffer_data, "glBufferData");
        CRK_GL_LOAD(buffer_sub_data, "glBufferSubData"); CRK_GL_LOAD(bind_buffer_base, "glBindBufferBase");
        CRK_GL_LOAD(dispatch_compute, "glDispatchCompute"); CRK_GL_LOAD(memory_barrier, "glMemoryBarrier");
        CRK_GL_LOAD(finish, "glFinish"); CRK_GL_LOAD(map_buffer_range, "glMapBufferRange");
        CRK_GL_LOAD(unmap_buffer, "glUnmapBuffer");
#undef CRK_GL_LOAD
        return get_string && get_integer && get_error && create_shader && shader_source && compile_shader &&
               get_shader && get_shader_log && delete_shader && create_program && attach_shader && link_program &&
               get_program && get_program_log && delete_program && use_program && get_uniform && uniform_1ui &&
               gen_buffers && delete_buffers && bind_buffer && buffer_data && buffer_sub_data && bind_buffer_base &&
               dispatch_compute && memory_barrier && finish && map_buffer_range && unmap_buffer;
    }
};

inline GLuint compile(GL &gl, const char *source, std::string *error)
{
    GLuint shader = gl.create_shader(GL_COMPUTE_SHADER);
    gl.shader_source(shader, 1, &source, nullptr);
    gl.compile_shader(shader);
    GLint ok = 0;
    gl.get_shader(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[512]{};
        gl.get_shader_log(shader, sizeof log - 1, nullptr, log);
        *error = log;
        gl.delete_shader(shader);
        return 0;
    }
    GLuint result = gl.create_program();
    gl.attach_shader(result, shader);
    gl.link_program(result);
    gl.delete_shader(shader);
    gl.get_program(result, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[512]{};
        gl.get_program_log(result, sizeof log - 1, nullptr, log);
        *error = log;
        gl.delete_program(result);
        return 0;
    }
    return result;
}

} // namespace gpu
} // namespace crk
#endif
