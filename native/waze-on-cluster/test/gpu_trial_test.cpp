// SPDX-License-Identifier: GPL-3.0-or-later
/* GpuTrial (gpu_trial.h): the marker written before VPP is first asked for
 * a size and removed at its first picture; a marker left at start is a run
 * stopped while trying; a refusal while asked turns gpu off. */
#include "gpu_trial.h"

#include <unistd.h>

#include <cstdio>
#include <string>

using woc::GpuTrial;
using woc::OutputPart;

static int failures = 0;
static void ok(const char *what, bool cond)
{
    std::printf("%s %s\n", cond ? "ok  " : "FAIL", what);
    if (!cond)
        failures++;
}

static bool exists(const std::string &p) { return access(p.c_str(), F_OK) == 0; }

int main()
{
    const std::string marker = "/tmp/woc-gpu-trial-" + std::to_string(getpid());
    unlink(marker.c_str());
    const OutputPart p150{0, 0, 1920, 720, 1280, 480}, p125{0, 0, 1920, 720, 1536, 576};
    {
        GpuTrial t(marker);
        ok("no marker at start: not interrupted", !t.interrupted());
        ok("nothing asked: nothing", t.step(OutputPart(), false, 0) == GpuTrial::None && !exists(marker));
        ok("asked: started, the marker written", t.step(p150, false, 0) == GpuTrial::Started && exists(marker));
        ok("still waiting: nothing, the marker kept", t.step(p150, false, 0) == GpuTrial::None && exists(marker));
        ok("its first picture: confirmed, the marker gone", t.step(p150, true, 0) == GpuTrial::Confirmed && !exists(marker));
        ok("the same size again: no new trial", t.step(p150, true, 0) == GpuTrial::None && !exists(marker));
        ok("another size: a new trial", t.step(p125, false, 0) == GpuTrial::Started && exists(marker));
        ok("refused: refused, the marker gone", t.step(p125, false, 1) == GpuTrial::Refused && !exists(marker));
        ok("a refusal while nothing is asked (a host's part): nothing", t.step(OutputPart(), false, 2) == GpuTrial::None);
        ok("asked again", t.step(p125, false, 2) == GpuTrial::Started && exists(marker));
        ok("no longer asked before a picture: the marker gone, nothing said",
           t.step(OutputPart(), false, 2) == GpuTrial::None && !exists(marker));
        ok("a trial left running", t.step(p125, false, 2) == GpuTrial::Started && exists(marker));
    }
    {
        GpuTrial t(marker);
        ok("a marker left by the last run: interrupted, removed", t.interrupted() && !exists(marker));
        ok("and only once", !t.interrupted());
    }
    {
        GpuTrial t("");
        ok("no marker path: the trial runs all the same",
           !t.interrupted() && t.step(p150, false, 0) == GpuTrial::Started && t.step(p150, true, 0) == GpuTrial::Confirmed);
    }
    unlink(marker.c_str());
    return failures ? 1 : 0;
}
