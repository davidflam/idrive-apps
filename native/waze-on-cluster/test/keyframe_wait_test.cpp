// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/* Host test for the keyframe wait (keyframe_wait.h): it grows while the
 * stream arrives with nothing decoded and no keyframe, and is 0 for a normal
 * stream start, once frames decode, when the stream stops, and from a
 * keyframe that decodes nothing until a frame decodes, whenever it came. */
#include <cstdio>

#include "../src/keyframe_wait.h"

using namespace woc;

static int failures;
static void ok(const char *name, bool cond)
{
    std::printf("%-4s %s\n", cond ? "ok" : "FAIL", name);
    if (!cond) failures++;
}

int main()
{
    /* Joined mid-stream: datagrams every second, no keyframe, nothing decoded. */
    KeyframeWait k;
    uint64_t arrived = 0;
    for (int64_t t = 1000; t <= 20000; t += 1000)
        k.sample(t, arrived += 60, 0, 0);
    ok("joined mid-stream: the wait grows from the first sample (19 s)", k.wait_ms(20000) == 19000);
    k.sample(21000, arrived += 60, 1, 2);
    ok("a decoded frame ends it", k.wait_ms(21000) == 0);
    k.sample(22000, arrived += 60, 1, 2);
    ok("and it starts again when decoding stops", k.wait_ms(30000) == 8000);
    k.sample(23000, arrived, 1, 2);
    ok("the stream stopping ends it", k.wait_ms(23000) == 0);

    /* A normal start: the first datagrams carry SPS and IDR, frames follow. */
    KeyframeWait s;
    s.sample(1000, 30, 0, 2);
    s.sample(2000, 90, 12, 4);
    s.sample(3000, 150, 27, 4);
    ok("a stream start with keyframes: no wait", s.wait_ms(3000) == 0);

    /* A keyframe arrives during the wait and still nothing decodes: not a
     * missing keyframe. */
    KeyframeWait f;
    f.sample(1000, 60, 0, 0);
    f.sample(2000, 120, 0, 0);
    ok("before the keyframe: waiting", f.wait_ms(2000) == 1000);
    f.sample(3000, 180, 0, 2);
    for (int64_t t = 4000; t <= 60000; t += 1000)
        f.sample(t, 180 + (uint64_t)t / 10, 0, 2);
    ok("a keyframe that decodes nothing holds it at 0", f.wait_ms(60000) == 0);
    f.sample(61000, 7000, 1, 2);
    ok("a decoded frame clears it", f.wait_ms(61000) == 0);
    f.sample(62000, 7100, 1, 2);
    f.sample(63000, 7200, 1, 2);
    ok("a later wait counts again (from 62 s)", f.wait_ms(70000) == 8000);

    /* The stream's keyframes arrived before the first sample and nothing
     * decodes (the decoder cannot start): held at 0, through a pause too. */
    KeyframeWait d;
    for (int64_t t = 1000; t <= 20000; t += 1000)
        d.sample(t, (uint64_t)t / 10, 0, 4);
    ok("keyframes before the first sample, nothing decoded: no wait", d.wait_ms(20000) == 0);
    d.sample(21000, 2000, 0, 4);
    for (int64_t t = 22000; t <= 40000; t += 1000)
        d.sample(t, (uint64_t)t / 10, 0, 4);
    ok("and still none after the stream pauses and resumes", d.wait_ms(40000) == 0);

    /* A map that does not move, joined mid-stream: a frame every 10 s. */
    KeyframeWait m;
    uint64_t got = 0;
    for (int64_t t = 1000; t <= 40000; t += 1000)
        m.sample(t, got += (t % 10000 == 0 ? 3000 : 0), 0, 0);
    ok("frames 10 s apart: no wait (it ends at each pause)", m.wait_ms(40000) == 0);
    ok("but the stall runs from the first one (10 s)", m.stall_ms(40000) == 30000);
    m.sample(41000, got += 3000, 1, 0);
    ok("a decoded frame ends the stall", m.stall_ms(41000) == 0);
    m.sample(42000, got, 1, 0);
    ok("and a pause starts none", m.stall_ms(50000) == 0);
    m.sample(43000, got += 3000, 1, 2);
    m.sample(44000, got += 3000, 1, 2);
    ok("a keyframe that decodes nothing holds the stall at 0 too", m.stall_ms(50000) == 0);
    ok("a normal start: no stall", s.stall_ms(3000) == 0);
    ok("keyframes before the first sample: no stall", d.stall_ms(40000) == 0);

    /* Nothing arrives (no stream, or the phone paused it). */
    KeyframeWait q;
    for (int64_t t = 1000; t <= 30000; t += 1000)
        q.sample(t, 0, 0, 0);
    ok("no stream: no wait", q.wait_ms(30000) == 0 && q.stall_ms(30000) == 0);

    /* Safe late-join handling: it announces only after the stream-health
     * threshold, keeps waiting while packets arrive, and distinguishes the
     * arrival of a header from decoded output without restarting a receiver. */
    KeyframeRecovery r;
    KeyframeRecovery::Update u = r.sample(1000, 0, 2000, 60, 0, 0);
    ok("recovery: below the lost threshold is quiet", u.event == KeyframeRecovery::None);
    u = r.sample(3000, 2000, 2000, 180, 1, 0);
    ok("recovery: a later decoder stall is not a late join", u.event == KeyframeRecovery::None);
    u = r.sample(3000, 2000, 2000, 180, 0, 0);
    ok("recovery: a late join is announced at the threshold", u.event == KeyframeRecovery::Waiting && u.wait_ms == 2000);
    u = r.sample(5000, 4000, 2000, 300, 0, 0);
    ok("recovery: arriving P frames keep the receiver joined", u.event == KeyframeRecovery::None && r.waiting());
    u = r.sample(7000, 0, 2000, 420, 1, 2);
    ok("recovery: a source keyframe and decoded frame recover it", u.event == KeyframeRecovery::Recovered && u.wait_ms == 6000 && !r.waiting());
    ok("recovery: the probe counts and times it", r.report(7000) == "late joins=1 recovered=1; last wait 6 s");

    KeyframeRecovery bad;
    bad.sample(3000, 2000, 2000, 180, 0, 0);
    u = bad.sample(5000, 0, 2000, 300, 0, 2);
    ok("recovery: seeing an SPS alone is not a decoded frame",
       u.event == KeyframeRecovery::KeyframeSeen && u.wait_ms == 4000 && bad.waiting());
    u = bad.sample(6000, 0, 2000, 350, 0, 3);
    ok("recovery: another header does not repeat the diagnostic", u.event == KeyframeRecovery::None);
    u = bad.sample(7000, 0, 2000, 380, 1, 3);
    ok("recovery: decode may follow the header in a later sample",
       u.event == KeyframeRecovery::Recovered && u.wait_ms == 6000 && !bad.waiting());

    KeyframeRecovery stopped;
    stopped.sample(3000, 2000, 2000, 180, 0, 0);
    u = stopped.sample(5000, 0, 2000, 180, 0, 0);
    ok("recovery: a stopped source ends the episode", u.event == KeyframeRecovery::StreamStopped && u.wait_ms == 4000);

    if (failures) {
        std::printf("%d FAILED\n", failures);
        return 1;
    }
    std::printf("all ok\n");
    return 0;
}
