// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/* AppNotes: the app's notes made safe for one log line, and at most a burst
 * and then kPerMinute a minute. */
#include "app_note.h"
#include "dash_stats.h"

#include <cstdio>
#include <string>

using woc::AppNotes;
using woc::DashStats;

static int failed = 0;
static void ok(const char *name, bool cond)
{
    std::printf("%s %s\n", cond ? "ok  " : "FAIL", name);
    if (!cond)
        failed++;
}

int main()
{
    ok("printable ASCII kept", AppNotes::clean("power raw d=12 r=0 {\"a\":1}") == "power raw d=12 r=0 {\"a\":1}");
    ok("a newline, a tab, an escape and UTF-8 each a '?'",
       AppNotes::clean("a\nb\tc\x1b" "d\xc3\xa9") == "a?b?c?d??");
    ok("cut to kMaxChars", AppNotes::clean(std::string(1000, 'x')).size() == AppNotes::kMaxChars);
    ok("empty stays empty", AppNotes::clean("").empty());

    AppNotes n;
    int64_t t = 1000;
    unsigned taken = 0;
    for (unsigned i = 0; i < 100; i++)
        taken += n.take(t) ? 1 : 0;
    ok("a burst: kBurst taken at once", taken == AppNotes::kBurst);
    ok("the rest counted", n.take_dropped() == 100 - AppNotes::kBurst);
    ok("counted again from 0", n.take_dropped() == 0);
    t += 2000;
    ok("one every 2 s after (30 a minute)", n.take(t) && !n.take(t));
    t += 60000;
    taken = 0;
    for (unsigned i = 0; i < 100; i++)
        taken += n.take(t) ? 1 : 0;
    ok("a quiet minute gives no more than the burst back", taken == AppNotes::kBurst);
    AppNotes m;
    taken = 0;
    for (int64_t s = 0; s < 10 * 60000; s += 100)
        taken += m.take(s) ? 1 : 0;
    ok("ten minutes of 10 a second: the burst and 30 a minute", taken <= AppNotes::kBurst + 10 * AppNotes::kPerMinute + 1);
    AppNotes back;
    back.take(5000);
    ok("a clock going back takes nothing extra", back.take(1000) && back.take(1000));

    DashStats dash;
    int64_t maximum = -1;
    dash.live(1000);
    ok("the first dashboard timing report has no invented interval",
       dash.report(1000, &maximum) && maximum == 0);
    dash.live(1500);
    dash.live(10999);  // includes a delay longer than the fail-safe
    ok("dashboard timing is limited independently to one report per 10 s",
       !dash.report(10999, &maximum));
    dash.live(11000);
    ok("a delayed interval survives the rate limit and timeout",
       dash.report(11000, &maximum) && maximum == 9499);
    dash.live(11500);
    dash.reset();
    dash.live(20000);
    dash.live(20500);
    ok("live 0 or disconnect starts a new interval window", !dash.report(20999, &maximum));
    dash.live(21000);
    ok("the reset window contains only new live heartbeats",
       dash.report(21000, &maximum) && maximum == 500);
    std::printf("%s\n", failed ? "FAILED" : "all ok");
    return failed ? 1 : 0;
}
