// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/**
 * What the eDrive app (idrive7-apps' apps/edrive) shares with other apps:
 * the battery's power, which only teaches power_fit.js the needle's scale,
 * and the high-voltage battery's charge for a car that does not send it. The
 * range is only for the log, beside this app's own (range_estimate.js).
 *
 * eDrive reads the charge from the battery's own unit (on an iX3, UDS E5CE)
 * and estimates the range from how the car is driven. It shares them in a
 * file anyone may read, SHARED: { t (ms), soc (%), rangeKm, kw, fast, ... }.
 * Started with the car it writes only the charge, every 10 s, while another
 * app asks for it in WANTED: { t, soc: true }, at most 3 s old. Once opened
 * (it keeps running after) it writes at least four times a second, asked or
 * not, but reads the charge, which its range needs, only while its screen is
 * shown or it is asked, every 5 s. Asked for the power too, it reads the
 * battery's current as fast as the unit answers: never asked here.
 *
 * So every EVERY_MS, while ask (the map on the whole cluster, in a car that
 * does not send its charge), the charge is asked for during ASK_FOR_MS and
 * SHARED read once at READ_AT_MS. While learn, and while ask until something
 * was read, SHARED is read every LEARN_MS. With neither, nothing is touched.
 * A value is used for FRESH_MS, over a read that has none. Nothing here
 * throws.
 */
'use strict';

const SHARED = '/tmp/mgu-edrive.json';
const WANTED = '/tmp/mgu-edrive-wanted.json';
const EVERY_MS = 30000;
const ASK_FOR_MS = 6000;
const ASK_MS = 2000;
const READ_AT_MS = 8000;
const LEARN_MS = 2000;
/* eDrive's own: a WANTED older than this is not asked (live.js) */
const WANTED_FRESH_MS = 3000;
/* two rounds may miss */
const FRESH_MS = 100000;
/* a power older than this when read is not a sample */
const KW_FRESH_MS = 1000;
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
        this._roundAt = null;
        this._roundRead = false;
        this._askedAt = -Infinity;
        this._readAt = -Infinity;
        this._soc = null;       /* { value, at } as last shared */
        this._range = null;
        this._sample = null;    /* { kw, t, fast } not yet taken */
        this._sampleAt = null;
        this._any = false;
        this._said = {};        /* what was logged once */
    }

    /* Each tick: ask while ask; learn: the power is wanted for its samples. */
    poll(ask, learn) {
        if (!ask && !learn) {
            return;
        }
        const now = this._now();
        if (this._roundAt === null || now - this._roundAt >= EVERY_MS || now < this._roundAt) {
            if (this._roundAt === null || now < this._roundAt) this._askedAt = this._readAt = -Infinity;
            this._roundAt = now;
            this._roundRead = false;
        }
        const into = now - this._roundAt;
        if (ask && into < ASK_FOR_MS && now - this._askedAt >= ASK_MS) {
            this._askedAt = now;
            this._ask(now);
        }
        const due = ask && into >= READ_AT_MS && !this._roundRead;
        if (due || ((learn || !this._any) && now - this._readAt >= LEARN_MS)) {
            if (due) this._roundRead = true;
            this._readAt = now;
            this._read(now);
        }
    }

    /* The battery's charge (%) and the range (km) as eDrive shares them,
     * each { value, at } or null. */
    soc() {
        return this._fresh(this._soc);
    }

    range() {
        return this._fresh(this._range);
    }

    /* The battery's power as last read, { kw, t, fast }, once; or null. */
    sample() {
        const s = this._sample;
        this._sample = null;
        return s;
    }

    _fresh(r) {
        return r && Math.abs(this._now() - r.at) <= FRESH_MS ? r : null;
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
            const out = Object.assign({}, w, { t: now, soc: true });
            const tmp = `${this._wanted}.${process.pid}.tmp`;
            this._fs.writeFileSync(tmp, JSON.stringify(out), { mode: 0o644 });
            this._fs.chmodSync(tmp, 0o644);
            this._fs.renameSync(tmp, this._wanted);
        } catch (e) {
            this._once('ask', 'warn', `edrive: cannot ask eDrive for the charge: ${e && e.message}`);
        }
    }

    _read(now) {
        let s = null;
        try {
            s = JSON.parse(this._fs.readFileSync(this._shared, 'utf8'));
        } catch (e) {
            if (!this._any) {
                this._once('none', 'info', 'edrive: nothing shared by eDrive yet (not installed, or not reading)');
            }
            return;     /* half written, or none: the last kept until stale */
        }
        if (!s || typeof s !== 'object' || !isNum(s.t)) {
            return;
        }
        this._any = true;
        if (isNum(s.soc) && s.soc >= 0 && s.soc <= 100) {
            this._soc = { value: s.soc, at: s.t };
            this._once('soc', 'info', `edrive: the charge from eDrive: ${s.soc} %`);
        }
        if (isNum(s.rangeKm) && s.rangeKm >= 0 && s.rangeKm <= RANGE_MAX) {
            this._range = { value: s.rangeKm, at: s.t };
            this._once('range', 'info', `edrive: the range from eDrive: ${s.rangeKm} km`);
        }
        if (isNum(s.kw) && Math.abs(s.kw) <= KW_MAX && Math.abs(now - s.t) <= KW_FRESH_MS && s.t !== this._sampleAt) {
            this._sampleAt = s.t;
            this._sample = { kw: s.kw, t: s.t, fast: s.fast === true };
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

module.exports = { EdriveShare, SHARED, WANTED, EVERY_MS, ASK_FOR_MS, ASK_MS, READ_AT_MS, LEARN_MS, FRESH_MS };
