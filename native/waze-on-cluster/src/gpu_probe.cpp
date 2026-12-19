// SPDX-License-Identifier: GPL-3.0-or-later
// Standalone MGU diagnostics. Never opens the map stream or joins RAMSES.
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <cstdlib>
#include <unistd.h>

void probe_egl(bool allow_software);
void probe_cl();

int main(int argc, char **argv)
{
    if (argc != 2 || (std::strcmp(argv[1], "--egl") && std::strcmp(argv[1], "--cl")))
        return 2;
    // Keep the capture service ahead of this helper under pressure.
    const int adj = open("/proc/self/oom_score_adj", O_WRONLY | O_CLOEXEC);
    if (adj >= 0) {
        (void)!write(adj, "1000", 4);
        close(adj);
    }
    (void)!nice(19);
    alarm(7);
    // A process-wide file limit would also truncate driver cache files.
    setenv("MESA_SHADER_CACHE_DISABLE", "true", 1);
    setenv("MESA_GLSL_CACHE_DISABLE", "true", 1);
    setvbuf(stdout, nullptr, _IOLBF, 0);
    std::printf("mgu-gpu %s start v%s diagnostic only\n", argv[1], WOC_VERSION);
    if (!std::strcmp(argv[1], "--cl"))
        probe_cl();
    else
        probe_egl(false);
    std::printf("mgu-gpu %s done\n", argv[1]);
    return 0;
}
