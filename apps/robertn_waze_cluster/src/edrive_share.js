// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/**
 * The high-voltage battery's charge and the range as the eDrive app
 * (idrive7-apps' apps/edrive) shares them with other apps, for the readouts
 * (dashboard.js, vehicle_data.js reading('battery'), reading('range')).
 *
 * eDrive reads the charge from the battery's own unit (on an iX3, UDS E5CE)
 * and estimates the range from how the car is driven. It shares them in a
 * file anyone may read, SHARED: { t (ms), soc (%), rangeKm, kw, ... }, while
 * another app asks for them in WANTED: { t, soc: true, power: true },
 * written again within 3 s. Started with the car it writes the charge every
 * 10 s, with no range or power; once opened (it keeps running after), the
 * charge, the range and the battery's power (kW: + it gives power, - it
 * takes it, recuperating or charging) four times a second and on new
 * power samples in eDrive 2.11.7 (at least 80 ms between publications).
 *
 * Here: while ask (the map on the whole cluster), WANTED every ASK_MS, its
 * other askers' flags kept; SHARED checked every 100 ms on the live panel,
 * every IDLE_READ_MS elsewhere. A value is used while
 * SHARED is at most FRESH_MS old; without eDrive, or with it stopped, none.
 * Nothing here throws.
 */
'use strict';

const SHARED = '/tmp/mgu-edrive.json';
const WANTED = '/tmp/mgu-edrive-wanted.json';
const ASK_MS = 1000;
/* Match eDrive's minimum publication interval. A slightly early
 * dashboard tick (e.g. 99 ms) can still pick up a new sample. */
const READ_MS = 80;
const IDLE_READ_MS = 1000;
/* eDrive's own: a WANTED older than this is not asked (live.js) */
const WANTED_FRESH_MS = 3000;
/* started with the car it writes every 10 s: two missed, and none */
const FRESH_MS = 25000;
/* the power: written four times a second, so a few missed */
const KW_FRESH_MS = 3000;
const KW_MAX = 1000;
const RANGE_MAX = 2000;

function isNum(x) {
    return typeof x === 'number' && isFinite(x);
}

class EdriveShare {
    /* options: fs (node's, for the tests), now (() => ms), log ({info,
     * warn}), shared, wanted (the files' paths). */
    constructor(options) {
        const o = options || {};
        this._fs = o.fs || require('fs');
        this._now = o.now || Date.now;
        this._log = o.log || { info() {}, warn() {} };
        this._shared = o.shared || SHARED;
        this._wanted = o.wanted || WANTED;
        this._askedAt = -Infinity;
        this._readAt = -Infinity;
        this._last = null;      /* SHARED as last read */
        this._said = {};        /* what was logged once */
    }

    /* Each tick: ask while ask, and read what eDrive shares. */
    poll(ask, live = ask) {
        const now = this._now();
        if (ask && now - this._askedAt >= ASK_MS) {
            this._askedAt = now;
            this._ask(now);
        }
        if (now - this._readAt >= (live ? READ_MS : IDLE_READ_MS)) {
            this._readAt = now;
            this._read();
        }
    }

    /* The battery's charge (%) and the range (km) as eDrive shares them,
     * each { value, at } or null. */
    soc() {
        return this._value('soc', (x) => x >= 0 && x <= 100);
    }

    range() {
        return this._value('rangeKm', (x) => x >= 0 && x <= RANGE_MAX);
    }

    /* The battery's power now, kW (+ driving, - recuperating), { value, at }
     * or null. */
    power() {
        return this._value('kw', (x) => Math.abs(x) <= KW_MAX, KW_FRESH_MS);
    }

    _value(key, ok, freshMs) {
        const s = this._last;
        const fresh = freshMs || FRESH_MS;
        if (!s || !isNum(s.t) || this._now() - s.t > fresh || s.t - this._now() > fresh) {
            return null;
        }
        const x = s[key];
        return isNum(x) && ok(x) ? { value: x, at: s.t } : null;
    }

    _ask(now) {
        try {
            let w = {};
            try {
                const before = JSON.parse(this._fs.readFileSync(this._wanted, 'utf8'));
                /* another app's ask (Cluster functions' power), still fresh: kept */
                /* (one from the future, a clock set back since, is not fresh) */
                if (before && typeof before === 'object' && isNum(before.t) && now - before.t < WANTED_FRESH_MS &&
                    before.t - now < WANTED_FRESH_MS) {
                    w = before;
                }
            } catch (e) {
                /* none yet */
            }
            const out = Object.assign({}, w, { t: now, soc: true, power: true });
            const tmp = `${this._wanted}.${process.pid}.tmp`;
            this._fs.writeFileSync(tmp, JSON.stringify(out), { mode: 0o644 });
            this._fs.chmodSync(tmp, 0o644);
            this._fs.renameSync(tmp, this._wanted);
        } catch (e) {
            this._once('ask', 'warn', `edrive: cannot ask eDrive for the charge: ${e && e.message}`);
        }
    }

    _read() {
        let s = null;
        try {
            s = JSON.parse(this._fs.readFileSync(this._shared, 'utf8'));
        } catch (e) {
            if (!this._last) {
                this._once('none', 'info', 'edrive: nothing shared by eDrive yet (not installed, or not reading)');
            }
            return;     /* half written, or none: the last kept until stale */
        }
        if (!s || typeof s !== 'object') {
            return;
        }
        this._last = s;
        if (this.soc()) {
            this._once('soc', 'info', `edrive: the charge from eDrive: ${s.soc} %` +
                (isNum(s.rangeKm) ? `, range ${s.rangeKm} km` : ' (its range while it is open)'));
        }
        if (this.range()) {
            this._once('range', 'info', `edrive: the range from eDrive: ${s.rangeKm} km`);
        }
        if (this.power()) {
            this._once('kw', 'info', `edrive: the power from eDrive: ${s.kw} kW`);
        }
    }

    _once(key, level, line) {
        if (this._said[key]) {
            return;
        }
        this._said[key] = true;
        try {
            this._log[level](line);
        } catch (e) {
            /* a log line is never worth an error */
        }
    }
}

module.exports = { EdriveShare, SHARED, WANTED, ASK_MS, READ_MS, FRESH_MS, KW_FRESH_MS };
