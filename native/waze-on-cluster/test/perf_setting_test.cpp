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
        ok("defaults", p.perf() == FeedConfig::Perf());
        bool bad = false;
        ok("stats enabled", p.set({{"stats", "1"}}, &bad) && !bad && p.perf().stats);
        ok("no change", !p.set({{"stats", "1"}}, &bad) && !bad);
        ok("reject invalid stats", !p.set({{"stats", "yes"}}, &bad) && bad && p.perf().stats);
        ok("scale: 100 by default, then 150", p.perf().scale == 100 &&
                                                  p.set({{"cmd", "perf"}, {"scale", "150"}}, &bad) && !bad &&
                                                  p.perf().scale == 150);
        ok("scale: another value refused, said, left as it was",
           !p.set({{"cmd", "perf"}, {"scale", "176"}}, &bad) && bad && p.perf().scale == 150);
        for (const char *scale : {"175", "200", "100", "110", "125", "150"})
            ok("accept every adaptive level as a fixed size",
               p.set({{"scale", scale}}, &bad) && !bad && std::to_string(p.perf().scale) == scale);
        ok("existing settings keep the default rate", p.perf().fixed_fps == 30);
        for (const char *fps : {"20", "24", "25", "30", "20"})
            ok("set independent fixed fps", p.set({{"fixed_fps", fps}}, &bad) && !bad &&
               std::to_string(p.perf().fixed_fps) == fps && PerfSetting(path).perf().fixed_fps == p.perf().fixed_fps);
        ok("reject unsupported rate", !p.set({{"fixed_fps", "21"}}, &bad) && bad && p.perf().fixed_fps == 20);
        ok("adaptive and performance, preserving the manual scale",
           p.set({{"adaptive", "1"}, {"profile", "2"}}, &bad) && !bad && p.perf().scale == 150);
        ok("invalid profile refused", !p.set({{"profile", "3"}}, &bad) && bad && p.perf().profile == 2);
    }
    {
        PerfSetting p(path);
        ok("automatic profile kept across a restart", p.perf().adaptive && p.perf().profile == 2);
        bool bad = false;
        ok("back to manual", p.set({{"adaptive", "0"}}, &bad) && !bad && !p.perf().adaptive &&
                                 p.perf().scale == 150 && p.perf().profile == 2 && p.perf().fixed_fps == 20);
        ok("kept across a restart", p.perf().stats && p.perf().scale == 150);
    }
    {
        /* gpu: off by default; turned off by the service, gpu_failed kept
         * across a restart until the app asks for gpu again */
        PerfSetting p(path);
        bool bad = false;
        ok("gpu: off by default, then on", !p.perf().gpu && !p.gpu_has_failed() &&
                                               p.set({{"cmd", "perf"}, {"gpu", "1"}}, &bad) && !bad && p.perf().gpu);
        p.gpu_failed();
        ok("gpu failed: off, said", !p.perf().gpu && p.gpu_has_failed());
    }
    {
        PerfSetting p(path);
        bool bad = false;
        ok("gpu failed: kept across a restart, the rest as it was", !p.perf().gpu && p.gpu_has_failed() &&
                                                                        p.perf().scale == 150);
        ok("gpu asked for again: on, the failure forgotten",
           p.set({{"gpu", "1"}}, &bad) && p.perf().gpu && !p.gpu_has_failed());
    }
    {
        PerfSetting p(path);
        ok("gpu on across a restart, no failure", p.perf().gpu && !p.gpu_has_failed());
    }
    {
        std::ofstream(path) << "blocks = 0\nscroll = 1\nfovea = 1\nsmooth = 1\nscale = 3\nstats = 1\n";
        PerfSetting p(path);
        FeedConfig::Perf expected;
        expected.stats = true;
        ok("old palette settings ignored, stats preserved", p.perf() == expected);
    }
    unlink(path.c_str());
    {
        PerfSetting p("/nonexistent-dir/perf.conf");
        bool bad = false;
        ok("a state file that cannot be written: the choice in effect",
           p.set({{"cmd", "perf"}, {"stats", "1"}}, &bad) && p.perf().stats);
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
        const unsigned limit = a.scale();
        ok("no oscillation on a busy map", !a.sample(3000, fps, fps, 2100 * 1024, 1000, 0));
        bool changed = false;
        for (int j = 0; j < 120; ++j)
            changed = a.sample(3000, fps, 0, 0, 1000, 0) || changed;
        ok("a still map never brings the detail back", !changed && a.scale() == limit);
        /* moving and light (load 0.2): the wait since the last change is
         * long over; the busy second above fades first, then 5 s light */
        int s = 0;
        while (!a.sample(3000, fps, fps, 600 * 1024, 1000, 0) && s < 60)
            s++;
        ok("moving and light: a step back once the peak fades", a.scale() < limit && s >= 5 && s < 15);
        /* and the next step only after the wait */
        s = 0;
        while (!a.sample(3000, fps, fps, 600 * 1024, 1000, 0) && s < 400)
            s++;
        ok("the next step back: after the wait", s >= 29 && s < 40);
    }
    {
        /* the car's pattern: at 100% the moving map goes over the budget,
         * at 110% it is light; a step back up within a minute of a step
         * down doubles the wait */
        AdaptiveResolution a;
        a.reset(1);
        int changes = 0;
        uint64_t t = 0, last_down = 0, first_wait = a.wait_ms();
        for (; t < 600000; t += 1000) {
            const bool full = a.scale() == 100;
            if (a.sample(5500, 25, 25, (full ? 5400 : 2500) * 1024ULL, 1000, 0)) {
                changes++;
                if (a.scale() == 100)
                    last_down = t;
            }
        }
        ok("the car's pattern: at most a few changes in 10 minutes", changes <= 10);
        ok("each bounce doubles the wait", a.wait_ms() > first_wait && last_down > 0);
        /* quiet for five minutes at 110%: the wait back to 30 s */
        AdaptiveResolution b;
        b.reset(1);
        b.sample(5500, 25, 25, 5400 * 1024ULL, 1000, 0);
        b.sample(5500, 25, 25, 5400 * 1024ULL, 1000, 0);
        ok("over budget: 110%", b.scale() == 110);
        for (int j = 0; j < 310; ++j)
            b.sample(5500, 25, 25, 4000 * 1024ULL, 1000, 0);
        ok("five calm minutes: the wait back to its start", b.wait_ms() == AdaptiveResolution::kStepDownMs);
    }
    {
        /* the whole frame right after a change is not load */
        AdaptiveResolution a;
        a.reset(1);
        ok("over budget: a step", a.sample(5500, 25, 25, 5400 * 1024ULL, 1000, 0) && a.scale() == 110);
        ok("a whole frame just after a change: no step", !a.sample(5500, 25, 25, 5400 * 1024ULL, 1000, 0) &&
                                                             !a.sample(5500, 25, 25, 5400 * 1024ULL, 1000, 0));
        ok("held behind the target just after a change: a step all the same",
           !a.sample(5500, 25, 5, 100, 500, 3) && a.sample(5500, 25, 5, 100, 500, 3) && a.scale() == 125);
    }
    AdaptiveResolution a;
    a.reset(2);
    for (int i = 0; i < 5; ++i)
        a.sample(5500, 30, 30, 5000 * 1024, 1000, 0);
    a.reset(0);
    ok("switching to quality clamps the reduction immediately", a.scale() == 125);
    ok("a single hold at the target rate does not lower quality", !a.sample(5500, 20, 20, 100, 1000, 1));
    {
        AdaptiveResolution a;
        a.reset(0);
        a.sample(5500, 20, 11, 5100 * 1024, 1000, 0);
        for (int i = 0; i < 60; ++i)
            a.sample(5500, 20, 12, 1200 * 1024, 1000, 0);
        ok("late frames with spare bandwidth stay reduced", a.scale() == 110);
        for (int i = 0; i < 5; ++i)
            a.sample(5500, 20, 19, 1200 * 1024, 1000, 0);
        ok("five timely samples recover after the wait", a.scale() == 100);
    }
    {
        AdaptiveResolution a;
        a.reset(0);
        auto sample = [&](unsigned frames, unsigned us) {
            return a.sample(5500, 20, frames, 1600000, 1000, 0, frames * us);
        };
        bool kept = true;
        for (int i = 0; i < 8; ++i)
            kept &= !sample(4, 50000) && !sample(14, 12000);
        ok("slow source and cheap frames do not lower quality", kept);
        ok("sustained rendering pressure with bandwidth to spare",
           !sample(14, 40000) && !sample(14, 40000) && sample(14, 40000) && a.scale() == 110);
        for (int i = 0; i < 16; ++i)
            sample(14, 40000);
        ok("work pressure respects the quality ceiling", a.scale() == 125);
        for (int i = 0; i < 35; ++i)
            sample(20, 36000);
        ok("expensive frames prevent a premature recovery", a.scale() == 125);
        for (int i = 0; i < 5; ++i)
            sample(20, 10000);
        ok("five timely cheap intervals restore detail", a.scale() == 110);
    }
    return failures ? 1 : 0;
}
