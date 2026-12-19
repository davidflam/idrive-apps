// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/* Host test for the source-to-main-loop timing counters. */
#include <cstdio>
#include <string>

#include "../src/frame_timing.h"

using namespace woc;

static int failures;
static void ok(const char *name, bool cond)
{
    std::printf("%-4s %s\n", cond ? "ok" : "FAIL", name);
    if (!cond) failures++;
}

int main()
{
    FrameTiming timing;
    timing.access_unit(false, 1000, 11000);
    timing.frame(0);
    timing.taken(2500);
    timing.taken(7500);
    timing.superseded();

    const FrameTiming::Minute minute = timing.take_minute();
    ok("ready delay is counted", minute.ready_us.n == 2 && minute.ready_us.sum == 10000 &&
                                     minute.ready_us.max == 7500);
    ok("superseded pictures are counted", minute.superseded == 1);
    const std::string text = FrameTiming::describe(minute);
    ok("description includes source-to-main delay", text.find("pictures waited 5.0 ms") != std::string::npos &&
                                                    text.find("7.5 ms at most") != std::string::npos);
    ok("description includes replacement count", text.find("1 replaced before") != std::string::npos);

    FrameTiming full;
    full.access_unit(false, 1000, 11000);
    full.frame(2);
    full.taken(7500);
    full.superseded();
    ok("the full description keeps the replacement count",
       FrameTiming::describe(full.take_minute()).find("1 replaced before") != std::string::npos);

    const FrameTiming::Minute empty = timing.take_minute();
    ok("minute counters reset", empty.ready_us.n == 0 && empty.superseded == 0);
    ok("total counters remain", timing.total().ready_us.n == 2 && timing.total().superseded == 1);
    return failures ? 1 : 0;
}
