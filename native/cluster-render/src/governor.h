/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 Robert Nisipeanu */
/* The upload governor: the one byte budget every client's writes share
 * (upload_pacer.h), steered by what the link to the display shows
 * (README.md "Upload budget").
 *
 * The cap starts at the ceiling (upload_kb_per_s, 5500 KB/s). Evidence of
 * the link falling behind the writes scores points in a sliding window, but
 * only while writes go (within kActiveMs of activity(), which the
 * compositor reports from 64 KB a second written); at other times it is
 * logged, not counted:
 *
 *   a shown scene removed by the display, not by the stock HMI    6
 *   heartbeat replies silent (the link stalled)                    3
 *   a flush or a setData refused                                   2
 *   a flush that took longer than slow_flush_ms                    1
 *   the link lost (below), counted when it is known                6
 *   a second of the link slow (link_slow(), link_trace.h)          3
 *
 * A slot request refused or not answered is arbitration, not bandwidth: the
 * slot manager retries it and the cap does not move.
 *
 * When the window (30 s) holds kThreshold points the cap steps down by
 * one step (500 KB/s), not below the floor (2000 KB/s), and the window
 * starts empty. A removal reaches the threshold alone: on the car the
 * KOMBI dropped a shown scene, with healthy heartbeats and no lock, after
 * the busiest minute of upload. No other single event does, so one
 * transient error never lowers the cap; a heartbeat silence with the link
 * slow beside it (two kinds of evidence) does. After a step down, kCooldownMs pass
 * before the next one. The cap steps back up one step at a time, each after
 * recover_ms of healthy upload (nothing in the window while writes go;
 * idle time neither counts nor resets). A step down within kProbationMs
 * of a step up doubles recover_ms (to at most kRecoverMaxMs), so a level
 * that failed is tried less often; kSettledMs with no step down sets it
 * back to kRecoverMs. A removal that steps the cap down, or that comes at
 * the floor, holds the cap there for kRemovalHoldMs: on the car the KOMBI
 * dropped the map again within a minute of the cap going back up. A removal
 * that steps the cap down from above kBarAboveBps (4000 KB/s) also bars
 * that level for the run: the run's ceiling (ceiling()) becomes the
 * lowered cap, and steps up stop there. On the car the KOMBI dropped the
 * map within 10 min of each return to 5500 KB/s and never while the cap
 * sat at 5000. At or below kBarAboveBps nothing is barred in the run.
 * Down is quick and up is slow, so the cap does not oscillate.
 *
 * A link loss counts as a removal: the display service gone with a target
 * shown (display_gone()) within kLostStallMs of a counted heartbeat silence
 * (writes going), and not back (display_back()) within kLostMs of the
 * head unit awake. On the car the KOMBI then stopped answering the head
 * unit altogether, with the map's writes at the cap up to that second, and
 * came back only with the next drive. A switch-off is not one: its
 * heartbeat silence comes with no writes going, and a head unit that
 * sleeps (slept()) ends the wait. A KOMBI that restarts is back within
 * kLostMs. The loss counts at the cap before a step down taken in the
 * kWindowMs before it with no removal: the link slowing as the KOMBI
 * stops is the same loss, and steps the cap down once in all.
 *
 * A run may start below upload_kb_per_s (GovernorConfig::start_bps): the
 * ceiling remembered from earlier runs (ceiling_memory.h).
 * removal_level() is the lowest cap a removal stepped down from, or held
 * at the floor, in this run, for that memory. */
#ifndef CRS_GOVERNOR_H
#define CRS_GOVERNOR_H

#include <stdint.h>
#include <deque>
#include <string>

#include "log.h"

namespace crs {

enum class Evidence { Removal, LinkStall, FlushFailure, WriteRefused, SlowFlush, LinkLost, LinkSlow };
const char *evidence_name(Evidence e);

struct GovernorConfig {
    uint64_t max_bps = 5500 * 1024;
    uint64_t floor_bps = 2000 * 1024;
    uint64_t step_bps = 500 * 1024;
    /* The run's ceiling at start, within floor_bps and max_bps; 0: max_bps. */
    uint64_t start_bps = 0;
};

class Governor {
public:
    static const int64_t kWindowMs = 30000;
    static const int kThreshold = 6;
    static const int64_t kCooldownMs = 15000;
    static const int64_t kRecoverMs = 60000;
    static const int64_t kRecoverMaxMs = 600000;
    static const int64_t kProbationMs = 60000;
    static const int64_t kSettledMs = 600000;
    static const int64_t kRemovalHoldMs = 600000;
    /* A removal stepping the cap down from above this bars the level. */
    static const uint64_t kBarAboveBps = 4000 * 1024;
    /* Writes within this long count as the link being used. */
    static const int64_t kActiveMs = 1000;
    /* A link loss: the display service gone within kLostStallMs of a
     * counted heartbeat silence, and away kLostMs. */
    static const int64_t kLostStallMs = 5000;
    static const int64_t kLostMs = 120000;

    explicit Governor(const GovernorConfig &cfg);

    void evidence(Evidence e, int64_t now_ms, const std::string &detail = "");
    /* Bytes went to the display at now_ms. */
    void activity(int64_t now_ms);
    /* Writes went within kActiveMs of now_ms. */
    bool active(int64_t now_ms) const { return last_active_ms_ >= 0 && now_ms - last_active_ms_ <= kActiveMs; }
    /* The display service went away with a target shown. */
    void display_gone(int64_t now_ms);
    /* The display service is back. */
    void display_back(int64_t now_ms);
    /* The head unit slept since the last call. */
    void slept();
    /* Applies the rules; true when the cap changed. */
    bool tick(int64_t now_ms);

    uint64_t cap() const { return cap_; }
    /* upload_kb_per_s */
    uint64_t max() const { return cfg_.max_bps; }
    /* The highest the cap goes in this run: max() less the levels barred. */
    uint64_t ceiling() const { return ceiling_; }
    uint64_t floor() const { return cfg_.floor_bps; }
    /* Why the cap is what it is. */
    const std::string &reason() const { return reason_; }
    int score(int64_t now_ms);
    int64_t recover_ms() const { return recover_ms_; }
    /* The lowest cap a removal stepped down from or held at the floor in
     * this run; 0: none. */
    uint64_t removal_level() const { return removal_level_; }
    /* The cap a link loss waiting to be counted came at; 0: none. */
    uint64_t lost_level() const { return lost_ms_ >= 0 ? lost_cap_ : 0; }
    uint64_t generation() const { return gen_; }

private:
    /* Evidence of one kind but removals is logged at most once every
     * kEvidenceLogMs: a flush that keeps failing would otherwise log every
     * frame. */
    static const int64_t kEvidenceLogMs = 10000;
    cld::LogEvery logged_[7];
    struct Event {
        int64_t at;
        Evidence kind;
        std::string detail;
    };
    void prune(int64_t now_ms);
    std::string summary() const;
    bool removal() const;
    std::string hold(int64_t now_ms);

    GovernorConfig cfg_;
    uint64_t cap_;
    uint64_t ceiling_;
    std::string reason_;
    std::deque<Event> events_;
    int64_t cooldown_until_ms_ = 0;
    int64_t last_up_ms_ = -1, last_down_ms_ = -1;
    int64_t last_active_ms_ = -1, last_tick_ms_ = -1;
    int64_t healthy_ms_ = 0;
    int64_t recover_ms_ = kRecoverMs;
    int64_t hold_until_ms_ = -1;   /* no step up before this: the last removal's hold */
    int64_t stall_ms_ = -1;        /* the last heartbeat silence counted; -1: none */
    int64_t lost_ms_ = -1;         /* a possible link loss since; -1: none */
    uint64_t lost_cap_ = 0;        /* the cap it came at */
    uint64_t lost_from_ = 0;       /* lost_cap_ of a LinkLost in the window; 0: none */
    uint64_t down_from_ = 0;       /* the cap the last step down came from */
    bool down_removal_ = false;    /* that step had a removal in its window */
    uint64_t removal_level_ = 0;
    uint64_t gen_ = 0;
    void note_removal(uint64_t level);
};

}  // namespace crs

#endif
