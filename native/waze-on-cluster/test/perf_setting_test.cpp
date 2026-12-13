// SPDX-License-Identifier: GPL-3.0-or-later
/* Host test of the map's performance techniques (perf_setting.h): all off
 * by default; the app's choice, any of the four at a time, kept across a
 * restart; a value other than 0 or 1 left as it was and said; nothing
 * changed: nothing written; a state file of other values reads as off; one
 * that cannot be written leaves the choice in effect. */
#include <unistd.h>

#include <cstdio>
#include <fstream>
#include <string>

#include "perf_setting.h"

using namespace woc;

static int failures;

static void ok(const char *name, bool cond)
{
    std::printf("%-4s %s\n", cond ? "ok" : "FAIL", name);
    if (!cond) failures++;
}

int main()
{
    const std::string path = "/tmp/woc-perf-test-" + std::to_string(getpid()) + ".conf";
    unlink(path.c_str());
    {
        PerfSetting p(path);
        ok("adaptive off and balanced by default", !p.perf().adaptive && p.perf().profile == 1);
        ok("default: all off", p.perf() == FeedConfig::Perf());
        bool bad = true;
        ok("the app's scroll and stats: on, the others off",
           p.set({{"cmd", "perf"}, {"scroll", "1"}, {"stats", "1"}}, &bad) && !bad && p.perf().scroll &&
               p.perf().stats && !p.perf().smooth && !p.perf().fovea);
        ok("the same again: nothing changed", !p.set({{"cmd", "perf"}, {"scroll", "1"}}, &bad) && !bad);
        ok("a value other than 0 or 1: left as it was, said; the others taken",
           p.set({{"cmd", "perf"}, {"scroll", "yes"}, {"fovea", "1"}}, &bad) && bad && p.perf().scroll &&
               p.perf().fovea);
        ok("scale: 100 by default, then 150", p.perf().scale == 100 &&
                                                  p.set({{"cmd", "perf"}, {"scale", "150"}}, &bad) && !bad &&
                                                  p.perf().scale == 150);
        ok("scale: another value refused, said, left as it was",
           !p.set({{"cmd", "perf"}, {"scale", "175"}}, &bad) && bad && p.perf().scale == 150);
        ok("adaptive and performance, preserving the manual scale",
           p.set({{"adaptive", "1"}, {"profile", "2"}}, &bad) && !bad && p.perf().scale == 150);
        ok("invalid profile refused", !p.set({{"profile", "3"}}, &bad) && bad && p.perf().profile == 2);
        ok("blocks: off by default, then on", !p.perf().blocks &&
                                                  p.set({{"cmd", "perf"}, {"blocks", "1"}}, &bad) && !bad &&
                                                  p.perf().blocks);
    }
    {
        PerfSetting p(path);
        ok("automatic profile kept across a restart", p.perf().adaptive && p.perf().profile == 2);
        bool bad = false;
        ok("back to manual", p.set({{"adaptive", "0"}}, &bad) && !bad && !p.perf().adaptive &&
                                 p.perf().scale == 150 && p.perf().profile == 2);
        ok("kept across a restart", p.perf().scroll && p.perf().stats && p.perf().fovea && !p.perf().smooth &&
                                        p.perf().blocks && p.perf().scale == 150);
    }
    {
        std::ofstream(path) << "scroll = 2\nsmooth = 1\nother = 1\nscale = 3\n";
        PerfSetting p(path);
        ok("a state file's other values: off, scale 100; its 1s on",
           !p.perf().scroll && p.perf().smooth && !p.perf().stats && p.perf().scale == 100);
    }
    unlink(path.c_str());
    {
        PerfSetting p("/nonexistent-dir/perf.conf");
        bool bad = false;
        ok("a state file that cannot be written: the choice in effect",
           p.set({{"cmd", "perf"}, {"smooth", "1"}}, &bad) && p.perf().smooth);
    }
    for (unsigned i = 0; i < 3; ++i) {
        woc::AdaptiveResolution a;
        a.reset(i);
        const unsigned fps = a.fps(i);
        ok("profile target", fps == 20 + i * 5);
        ok("no budget or stale sample, no change", !a.sample(0, fps, 0, 0, 1000, 1) &&
                                                      !a.sample(5500, fps, 0, 0, 4000, 1));
        ok("a short burst is not enough", !a.sample(5500, fps, 10, 2600 * 1024, 500, 0));
        ok("one second over budget", a.sample(5500, fps, 10, 2600 * 1024, 500, 0) && a.scale() == 110);
        ok("a lower cap on an active map", a.sample(3000, fps, 6, 50000, 500, 0) && a.scale() == 125);
        for (int j = 0; j < 8; ++j)
            a.sample(3000, fps, 3, 100, 1000, 5);
        ok("holds under target stop at the profile limit", a.scale() == (i == 0 ? 125u : i == 1 ? 150u : 200u));
        ok("no oscillation on a busy map", !a.sample(3000, fps, fps, 2100 * 1024, 1000, 0));
        for (int j = 0; j < 4; ++j)
            ok("wait five seconds", !a.sample(3000, fps, 0, 0, 1000, 0));
        ok("recover a step", a.sample(3000, fps, 0, 0, 1000, 0));
        for (int j = 0; j < 30; ++j)
            a.sample(3000, fps, 0, 0, 1000, 0);
        ok("recover native size", a.scale() == 100);
    }
    AdaptiveResolution a;
    a.reset(2);
    for (int i = 0; i < 5; ++i)
        a.sample(5500, 30, 30, 5000 * 1024, 1000, 0);
    a.reset(0);
    ok("switching to quality clamps the reduction immediately", a.scale() == 125);
    ok("a single hold at the target rate does not lower quality", !a.sample(5500, 20, 20, 100, 1000, 1));
    return failures ? 1 : 0;
}
