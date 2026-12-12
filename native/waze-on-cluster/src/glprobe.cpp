// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/* woc-glprobe: which shaders the head unit's RAMSES 19 accepts (the app's
 * Diagnostics page, step 1; README.md "GL probe").
 *
 * The KOMBI draws what the head unit's RAMSES client sends it, and the client
 * takes only the shaders its glslang accepts (RamsesClient::createEffect):
 * what it refuses never reaches the cluster, whatever the cluster's GPU
 * could do. This asks the library for one effect per case (a GLSL ES
 * version, or a feature in one) and writes whether it made it, and if not
 * the library's reason.
 *
 * Nothing leaves the process: the framework is never connected, no scene is
 * made or published, nothing is drawn. The effects are destroyed as they
 * are made. Run by waze-on-cluster (glprobe_run.h) on the app's word.
 *
 *     woc-glprobe <out file>
 *
 * The out file, written whole and renamed into place at the end: a line
 * "ramses\t<library version>", then one line per case,
 * "<id>\t<1|0>\t<reason, or empty>". Exit 0 once written. */
#include <errno.h>
#include <fcntl.h>
#include <link.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "ramses19/ramses.h"

namespace {

struct Case {
    const char *id;
    const char *vs;
    const char *fs;
};

/* The vertex shaders the cases share */
#define VS100 "#version 100\nattribute vec2 a_p;\nvoid main() { gl_Position = vec4(a_p, 0.0, 1.0); }\n"
#define VS300 "#version 300 es\nin vec2 a_p;\nvoid main() { gl_Position = vec4(a_p, 0.0, 1.0); }\n"
#define VS310 "#version 310 es\nin vec2 a_p;\nvoid main() { gl_Position = vec4(a_p, 0.0, 1.0); }\n"
#define VS320 "#version 320 es\nin vec2 a_p;\nvoid main() { gl_Position = vec4(a_p, 0.0, 1.0); }\n"
#define FS300(body) "#version 300 es\nprecision mediump float;\nout vec4 o;\n" body
#define FS310(body) "#version 310 es\nprecision mediump float;\nout vec4 o;\n" body

const Case kCases[] = {
    /* the versions */
    {"es100", VS100, "#version 100\nprecision mediump float;\nvoid main() { gl_FragColor = vec4(0.0, 1.0, 0.0, 1.0); }\n"},
    {"es300", VS300, FS300("void main() { o = vec4(0.0, 1.0, 0.0, 1.0); }\n")},
    {"es310", VS310, FS310("void main() { o = vec4(0.0, 1.0, 0.0, 1.0); }\n")},
    {"es320", VS320, "#version 320 es\nprecision mediump float;\nout vec4 o;\nvoid main() { o = vec4(0.0, 1.0, 0.0, 1.0); }\n"},
    /* GLSL ES 1.00 */
    {"highp", VS100,
     "#version 100\nprecision highp float;\nuniform float u_x;\n"
     "void main() { gl_FragColor = vec4(fract(u_x * 1.0e5), 1.0, 0.0, 1.0); }\n"},
    {"derivatives100", VS100,
     "#version 100\n#extension GL_OES_standard_derivatives : require\nprecision mediump float;\nvarying vec2 v;\n"
     "void main() { gl_FragColor = vec4(dFdx(v.x), fwidth(v.y), 0.0, 1.0); }\n"},
    {"texlod100", VS100,
     "#version 100\n#extension GL_EXT_shader_texture_lod : require\nprecision mediump float;\nuniform sampler2D u_s;\n"
     "void main() { gl_FragColor = texture2DLodEXT(u_s, vec2(0.5), 1.0); }\n"},
    {"fragdepth100", VS100,
     "#version 100\n#extension GL_EXT_frag_depth : require\nprecision mediump float;\n"
     "void main() { gl_FragDepthEXT = 0.5; gl_FragColor = vec4(1.0); }\n"},
    {"external100", VS100,
     "#version 100\n#extension GL_OES_EGL_image_external : require\nprecision mediump float;\n"
     "uniform samplerExternalOES u_s;\nvoid main() { gl_FragColor = texture2D(u_s, vec2(0.5)); }\n"},
    {"cube100", VS100,
     "#version 100\nprecision mediump float;\nuniform samplerCube u_s;\n"
     "void main() { gl_FragColor = textureCube(u_s, vec3(1.0, 0.0, 0.0)); }\n"},
    /* GLSL ES 3.00 */
    {"texelfetch", VS300,
     FS300("uniform sampler2D u_s;\n"
           "void main() { o = texelFetch(u_s, ivec2(0), 0) + textureLod(u_s, vec2(0.5), 1.0) + "
           "vec4(vec2(textureSize(u_s, 0)), 0.0, 0.0); }\n")},
    {"intbits", VS300,
     FS300("uniform highp int u_i;\n"
           "void main() { highp uint u = uint(u_i) << 3u; u = (u ^ 0x5u) & 0xffu; o = vec4(float(u) / 255.0, 1.0, 0.0, 1.0); }\n")},
    {"instancing",
     "#version 300 es\nin vec2 a_p;\nflat out int v_i;\n"
     "void main() { v_i = gl_InstanceID; gl_Position = vec4(a_p + vec2(float(gl_InstanceID) * 0.1, 0.0), 0.0, 1.0); }\n",
     FS300("flat in int v_i;\nvoid main() { o = vec4(float(v_i) / 8.0, 1.0, 0.0, 1.0); }\n")},
    {"derivatives300", VS300, FS300("void main() { o = vec4(dFdx(gl_FragCoord.x), fwidth(gl_FragCoord.y), 0.0, 1.0); }\n")},
    {"fragdepth300", VS300, FS300("void main() { gl_FragDepth = 0.5; o = vec4(1.0); }\n")},
    {"mrt", VS300,
     "#version 300 es\nprecision mediump float;\nlayout(location = 0) out vec4 o0;\nlayout(location = 1) out vec4 o1;\n"
     "void main() { o0 = vec4(1.0); o1 = vec4(0.0, 1.0, 0.0, 1.0); }\n"},
    {"tex3d", VS300, FS300("uniform mediump sampler3D u_s;\nvoid main() { o = texture(u_s, vec3(0.5)); }\n")},
    {"texarray", VS300, FS300("uniform mediump sampler2DArray u_s;\nvoid main() { o = texture(u_s, vec3(0.5, 0.5, 0.0)); }\n")},
    {"shadow", VS300, FS300("uniform mediump sampler2DShadow u_s;\nvoid main() { o = vec4(texture(u_s, vec3(0.5, 0.5, 0.5))); }\n")},
    {"intsampler", VS300, FS300("uniform highp usampler2D u_s;\nvoid main() { o = vec4(texelFetch(u_s, ivec2(0), 0)) / 255.0; }\n")},
    {"ubo", VS300, FS300("uniform Block { vec4 c; };\nvoid main() { o = c; }\n")},
    {"mat2x3", VS300, FS300("uniform mat2x3 u_m;\nvoid main() { o = vec4(u_m * vec2(1.0), 1.0); }\n")},
    {"uarray", VS300, FS300("uniform vec4 u_a[64];\nuniform int u_n;\nvoid main() { o = u_a[u_n & 63]; }\n")},
    {"loops", VS300,
     FS300("uniform int u_n;\nvoid main() { float s = 0.0; for (int i = 0; i < u_n; i++) { if (i > 100) break; s += 0.01; } "
           "o = vec4(s, 1.0, 0.0, 1.0); }\n")},
    {"external300", VS300,
     "#version 300 es\n#extension GL_OES_EGL_image_external_essl3 : require\nprecision mediump float;\n"
     "uniform samplerExternalOES u_s;\nout vec4 o;\nvoid main() { o = texture(u_s, vec2(0.5)); }\n"},
    /* GLSL ES 3.10 only */
    {"gather310", VS310, FS310("uniform mediump sampler2D u_s;\nvoid main() { o = textureGather(u_s, vec2(0.5)); }\n")},
    {"bitfield310", VS310,
     FS310("uniform highp int u_i;\nvoid main() { o = vec4(float(bitCount(u_i)), float(findMSB(u_i)), 0.0, 1.0); }\n")},
};

/* The library's version: the file name of the libramses this process
 * loaded, followed through its links (".so.19.0" -> ".so.19.0.14"). */
int find_ramses(struct dl_phdr_info *info, size_t, void *data)
{
    if (info->dlpi_name && strstr(info->dlpi_name, "libramses")) {
        *static_cast<std::string *>(data) = info->dlpi_name;
        return 1;
    }
    return 0;
}

std::string ramses_version()
{
    std::string path;
    dl_iterate_phdr(find_ramses, &path);
    if (path.empty())
        return "?";
    char real[PATH_MAX];
    if (realpath(path.c_str(), real))
        path = real;
    const std::string::size_type so = path.rfind(".so.");
    return so == std::string::npos ? path : path.substr(so + 4);
}

/* What RAMSES logged to its console: stdout is a pipe a thread of this
 * process empties as it fills (so the library never blocks on it), keeping
 * the last 64 KiB; console_take hands over what came since the last take,
 * once the console has been quiet a moment (the library logs a refusal
 * as it refuses). */
std::mutex console_mutex;
std::string console_text;

void console_reader(int fd)
{
    char buf[4096];
    for (;;) {
        const ssize_t n = read(fd, buf, sizeof buf);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return;
        std::lock_guard<std::mutex> lock(console_mutex);
        console_text.append(buf, (size_t)n);
        if (console_text.size() > 65536)
            console_text.erase(0, console_text.size() - 65536);
    }
}

std::string console_take()
{
    size_t seen = (size_t)-1;
    for (int i = 0; i < 20; i++) {
        size_t now;
        {
            std::lock_guard<std::mutex> lock(console_mutex);
            now = console_text.size();
        }
        if (now == seen)
            break;
        seen = now;
        usleep(5000);
    }
    std::lock_guard<std::mutex> lock(console_mutex);
    std::string out;
    out.swap(console_text);
    return out;
}

/* The reason for a refusal: the library's error and warning lines, each
 * with the lines that go on from it (a message's later lines carry no
 * "| " context column: glslang's log under "Failed to create effect
 * resource"), one line, at most 300 characters, tabs and control
 * characters made spaces. */
std::string reason_of(const std::string &console, const char *fallback)
{
    std::string why;
    size_t at = 0;
    bool in_message = false;
    while (at < console.size() && why.size() < 300) {
        size_t nl = console.find('\n', at);
        if (nl == std::string::npos)
            nl = console.size();
        const std::string line = console.substr(at, nl - at);
        at = nl + 1;
        const std::string::size_type bar = line.find("| ");
        if (bar == std::string::npos) {
            /* a line going on from the one before */
            if (in_message && line.find_first_not_of(" \t\r") != std::string::npos)
                why += " " + line.substr(line.find_first_not_of(" \t\r"));
            continue;
        }
        in_message = line.find("Error") != std::string::npos || line.find("Warn") != std::string::npos ||
                     line.find("ERROR") != std::string::npos;
        if (in_message)
            why += (why.empty() ? "" : " / ") + line.substr(bar + 2);
    }
    if (why.empty())
        why = fallback;
    for (char &c : why)
        if ((unsigned char)c < 0x20)
            c = ' ';
    return why.size() > 300 ? why.substr(0, 300) : why;
}

}  // namespace

int main(int argc, char **argv)
{
    if (argc != 2) {
        fprintf(stderr, "usage: woc-glprobe <out file>\n");
        return 2;
    }
    const std::string out_path = argv[1], tmp_path = out_path + ".tmp";
    /* the first process to go if memory runs short (it shares the service's
     * memory limit), at the lowest priority */
    const int adj = open("/proc/self/oom_score_adj", O_WRONLY | O_CLOEXEC);
    if (adj >= 0) {
        (void)!write(adj, "1000", 4);
        close(adj);
    }
    (void)!nice(19);
    /* RAMSES's console into a pipe this process drains */
    int p[2];
    if (pipe2(p, O_CLOEXEC) != 0 || dup2(p[1], STDOUT_FILENO) < 0) {
        fprintf(stderr, "woc-glprobe: console pipe: %s\n", strerror(errno));
        return 1;
    }
    close(p[1]);
    std::thread(console_reader, p[0]).detach();
    setvbuf(stdout, nullptr, _IONBF, 0);

    const char *args[] = {"woc-glprobe", "--log-level-console", "warn"};
    ramses::RamsesFrameworkConfig fwc(3, args);
    fwc.setDLTApplicationID("WOCP");
    fwc.setDLTApplicationDescription("waze-on-cluster GL probe");
    fwc.setPeriodicLogsEnabled(false);
    ramses::RamsesFramework framework(fwc);
    /* never connected: nothing leaves this process */
    ramses::RamsesClient client("woc-glprobe", framework);
    console_take();

    std::string out = "ramses\t" + ramses_version() + "\n";
    for (const Case &c : kCases) {
        ramses::EffectDescription d;
        const bool set = d.setVertexShader(c.vs) == ramses::StatusOK && d.setFragmentShader(c.fs) == ramses::StatusOK;
        ramses::Effect *fx = set ? client.createEffect(d, ramses::ResourceCacheFlag_DoNotCache, c.id) : nullptr;
        const std::string console = console_take();
        out += std::string(c.id) + "\t" + (fx ? "1" : "0") + "\t" +
               (fx ? std::string() : reason_of(console, set ? "refused, no reason logged" : "shader text refused")) + "\n";
        if (fx)
            client.destroy(*fx);
    }

    const int fd = open(tmp_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0)
        return 1;
    const bool whole = write(fd, out.data(), out.size()) == (ssize_t)out.size();
    close(fd);
    if (!whole || rename(tmp_path.c_str(), out_path.c_str()) != 0) {
        unlink(tmp_path.c_str());
        return 1;
    }
    return 0;
}
