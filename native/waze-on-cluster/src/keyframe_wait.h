// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/* Whether the decoder joined the phone's stream after it started.
 *
 * The phone sends SPS, PPS and an IDR only when a stream starts (PATCH.md
 * "Keyframe cadence"), so a decoder that missed the start, or gave up its
 * sequence (decoder_msdk.h), must wait for another keyframe. On CarPlay
 * KeyframeAsk can request one through the phone link. Sampled about once a second: while
 * the stream keeps arriving with no frame decoded and no SPS or IDR, the wait
 * grows from the first such sample. It is 0 once a frame decodes or the
 * stream stops arriving, and from a keyframe that arrives after the last
 * decoded frame (or before any) until a frame decodes: the stream carried a
 * keyframe and the decoder did not start or decode from it, which is not a
 * missed start.
 *
 * The stall is the same wait with pauses in the stream counted in: it runs
 * from the first sample with something arrived after the last decoded frame
 * (or before any) and ends only at a decoded frame or a keyframe, so it
 * also sees a missed start on a stream whose frames come seconds apart (a
 * map that does not move). */
#ifndef WOC_KEYFRAME_WAIT_H
#define WOC_KEYFRAME_WAIT_H

#include <stdint.h>

#include <string>

namespace woc {

class KeyframeWait {
public:
    /* arrived: the stream's datagrams or bytes so far; decoded: frames
     * decoded so far; keyframes: SPS and IDR units seen so far. */
    void sample(int64_t now_ms, uint64_t arrived, uint64_t decoded, uint64_t keyframes)
    {
        const bool arriving = arrived != arrived_, progressed = decoded != decoded_;
        arrived_ = arrived;
        decoded_ = decoded;
        if (progressed) {
            since_ms_ = stall_ms_ = -1;
            fault_ = false;
            keyframes_ = keyframes;
            return;
        }
        if (keyframes != keyframes_)
            fault_ = true;
        if (!arriving) {
            since_ms_ = -1;
            return;
        }
        if (since_ms_ < 0)
            since_ms_ = now_ms;
        if (stall_ms_ < 0)
            stall_ms_ = now_ms;
    }
    int64_t wait_ms(int64_t now_ms) const { return since_ms_ < 0 || fault_ ? 0 : now_ms - since_ms_; }
    int64_t stall_ms(int64_t now_ms) const { return stall_ms_ < 0 || fault_ ? 0 : now_ms - stall_ms_; }

private:
    uint64_t arrived_ = 0, decoded_ = 0, keyframes_ = 0;   /* keyframes_: as of the last decoded frame */
    int64_t since_ms_ = -1, stall_ms_ = -1;
    bool fault_ = false;
};

/* Track late joins for the log and probe while the receiver stays joined.
 * KeyframeAsk runs independently of these measurements. Main thread only. */
class KeyframeRecovery {
public:
    enum Event { None, Waiting, Recovered, KeyframeSeen, StreamStopped };
    struct Update {
        Event event = None;
        int64_t wait_ms = 0;
    };

    /* wait_ms: KeyframeWait::wait_ms(now_ms); lost_ms: the threshold at
     * which this is a lost stream. The monotonically increasing counters are
     * the same ones passed to KeyframeWait. */
    Update sample(int64_t now_ms, int64_t wait_ms, int64_t lost_ms,
                  uint64_t arrived, uint64_t decoded, uint64_t keyframes)
    {
        Update u;
        if (!waiting_) {
            /* This recovery is specifically for a process that has not
             * decoded anything yet. A later decoder stall already has its
             * own StreamHealth::waiting path and must not be called a late
             * join. */
            if (wait_ms < lost_ms || decoded != 0)
                return u;
            waiting_ = true;
            saw_header_ = false;
            since_ms_ = now_ms - wait_ms;
            arrived_ = arrived;
            decoded_ = decoded;
            keyframes_ = keyframes;
            episodes_++;
            u.event = Waiting;
            u.wait_ms = wait_ms;
            return u;
        }

        u.wait_ms = now_ms - since_ms_;
        if (decoded != decoded_) {
            waiting_ = false;
            recovered_++;
            last_wait_ms_ = u.wait_ms;
            u.event = Recovered;
        } else if (!saw_header_ && keyframes != keyframes_) {
            // SPS or IDR and decoder output may straddle a sample.
            saw_header_ = true;
            u.event = KeyframeSeen;
        } else if (arrived == arrived_) {
            waiting_ = false;
            last_wait_ms_ = u.wait_ms;
            u.event = StreamStopped;
        }
        arrived_ = arrived;
        decoded_ = decoded;
        keyframes_ = keyframes;
        return u;
    }

    bool waiting() const { return waiting_; }
    std::string report(int64_t now_ms) const
    {
        std::string r = "late joins=" + std::to_string(episodes_) +
                        " recovered=" + std::to_string(recovered_);
        if (waiting_)
            r += std::string(saw_header_ ? "; SPS/IDR seen, waiting for decoded output, total wait " :
                                         "; receiver kept joined for the source's next SPS/IDR for ") +
                 std::to_string((now_ms - since_ms_) / 1000) + " s";
        else if (last_wait_ms_ > 0)
            r += "; last wait " + std::to_string(last_wait_ms_ / 1000) + " s";
        return r;
    }

private:
    bool waiting_ = false, saw_header_ = false;
    int64_t since_ms_ = 0, last_wait_ms_ = 0;
    uint64_t arrived_ = 0, decoded_ = 0, keyframes_ = 0;
    unsigned episodes_ = 0, recovered_ = 0;
};

}  // namespace woc

#endif
