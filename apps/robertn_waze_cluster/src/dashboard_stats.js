// SPDX-License-Identifier: GPL-3.0-or-later
'use strict';

// Aggregate locally. No per-reading log messages, vehicle values or song metadata.
const WINDOW_MS = 15000;

class Indicator {
    constructor() {
        this.stamp = null;
        this.reset();
    }

    reset() {
        this.samples = this.writes = this.age = this.work = this.submit = 0;
    }

    record(reading, wall, workMs, changed) {
        const stamp = reading && reading.at;
        const age = Number.isFinite(stamp) && wall >= stamp ? wall - stamp : null;
        if (Number.isFinite(stamp) && stamp !== this.stamp) {
            ++this.samples;
            this.age = Math.max(this.age, age || 0);
        }
        this.stamp = stamp;
        this.work = Math.max(this.work, workMs);
        if (changed) {
            ++this.writes;
            if (age !== null) this.submit = Math.max(this.submit, age + workMs);
        }
    }

    summary() {
        return [this.samples, this.writes, Math.round(this.age), Math.round(this.work * 1000),
            Math.round(this.submit)].join('/');
    }
}

class DashboardStats {
    constructor(now) {
        this.speed = new Indicator();
        this.power = new Indicator();
        this.lastTick = now;
        this.lastSend = null;
        this.reset(now);
    }

    reset(now) {
        this.start = now;
        this.ticks = this.lag = this.late = this.gap = this.fast = this.full = this.poll = 0;
        this.speed.reset();
        this.power.reset();
    }

    tick(now, interval) {
        const lag = now - this.lastTick - interval;
        this.lastTick = now;
        ++this.ticks;
        this.lag = Math.max(this.lag, lag);
        if (lag >= 50) ++this.late;
    }

    // Piggyback on a valid heartbeat, separately from rate-limited media notes.
    heartbeat(now) {
        if (this.lastSend !== null) this.gap = Math.max(this.gap, now - this.lastSend);
        this.lastSend = now;
        if (now - this.start < WINDOW_MS) return undefined;
        const line = 'ms=' + Math.round(now - this.start) + ' ticks=' + this.ticks +
            ' lag_max=' + Math.round(this.lag) + ' late50=' + this.late + ' tx_max=' + Math.round(this.gap) +
            ' poll_max=' + Math.round(this.poll) + ' fast_max=' + Math.round(this.fast) +
            ' full_max=' + Math.round(this.full) + ' speed=' + this.speed.summary() + ' kw=' + this.power.summary();
        this.reset(now);
        return line;
    }
}

module.exports = { DashboardStats };
