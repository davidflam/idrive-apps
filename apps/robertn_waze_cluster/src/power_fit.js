// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/**
 * The power at the wheels in kW, from the car's own eDRIVE needle:
 *
 *   kW = a x drive share - b x recuperation share
 *
 * The needle (vehicle_data.js powerOf) comes from the car as it changes. a
 * and b (kW a unit of the needle) are learned from the battery's power that
 * the eDrive app shares (edrive_share.js sample()), by recursive least
 * squares as eDrive's fastkw.js does it (idrive7-apps, MIT License,
 * Copyright (c) 2026 cauliflowermossgrape). The battery's power also has
 * what the car itself draws (the climate, the heater, the 12 V): that is the
 * fit's third term, c, learned with the others and left out of now(), which
 * is the traction alone.
 *
 * A sample counts only where the needle held still around it, since eDrive
 * works on its own clock and a reading of the battery comes late. a and b
 * are kept in options.file across starts, with how many samples they are from: from LEARNED on
 * eDrive is not read again.
 * Nothing here throws.
 */
'use strict';

const KEEP_MS = 10000;       /* the needle's history */
const SETTLE_MS = 600;       /* a sample waits this long for the needle after it */
/* how far the needle may move around a sample: one eDrive has from the
 * needle itself (fast), and one of the battery's last reading */
const FAST = { before: 500, after: 300, move: 5 };
const READ = { before: 3500, after: 0, move: 3 };
const START = [1, 0.6, 0.8];
const P_START = 4, P_MAX = 50, FORGET = 0.995;
/* samples before the fit is used: driving, and recuperating, at MIN_SHARE
 * of the needle or more */
const MIN_SHARE = 5, MIN_DRIVE = 10, MIN_REGEN = 5;
/* then eDrive is read no more, nor at the next starts */
const LEARNED = 150;
const A_MIN = 0.1, A_MAX = 6, KW_MAX = 500;
const SAVE_MS = 300000;

const isNum = (x) => typeof x === 'number' && isFinite(x);
const plausible = (a, b) => isNum(a) && isNum(b) && a >= A_MIN && a <= A_MAX && b >= A_MIN && b <= A_MAX;

class PowerFit {
    /* options: file (where a and b are kept; none: not kept), fs, log */
    constructor(options) {
        const o = options || {};
        this._fs = o.fs || require('fs');
        this._file = o.file || null;
        this._log = o.log || { info() {}, warn() {} };
        this._hist = [];        /* { t, x: the signed share } */
        this._waiting = null;   /* the sample waiting for SETTLE_MS */
        this._reset();
        this._savedAt = -Infinity;
        this._load();
    }

    _reset() {
        this._theta = START.slice();
        this._p = [[P_START, 0, 0], [0, P_START, 0], [0, 0, P_START]];
        this.n = 0;
        this._drive = 0;
        this._regen = 0;
        this.err = null;
        this._kept = null;      /* { a, b, n } as last saved, now or at an earlier start */
    }

    /* The needle, as it came at t. */
    needle(x, t) {
        if (!isNum(x) || !isNum(t)) return;
        const last = this._hist[this._hist.length - 1];
        if (last && t < last.t) this._hist = [];       /* the clock set back */
        this._hist.push({ t, x });
        while (this._hist.length > 1 && t - this._hist[1].t > KEEP_MS) this._hist.shift();
    }

    /* What eDrive shared: { kw, t, fast }. */
    sample(s) {
        if (s && isNum(s.kw) && isNum(s.t) && Math.abs(s.kw) <= KW_MAX) this._waiting = s;
    }

    /* The needle at t where it moved at most w.move around it, or null. */
    _still(t, w) {
        let at = null, min = Infinity, max = -Infinity;
        for (let i = 0; i < this._hist.length; i++) {
            const h = this._hist[i], next = this._hist[i + 1];
            if (h.t > t + w.after || (next && next.t <= t - w.before)) continue;
            min = Math.min(min, h.x);
            max = Math.max(max, h.x);
            if (h.t <= t) at = h.x;
        }
        return at !== null && this._hist[0].t <= t - w.before && max - min <= w.move ? at : null;
    }

    /* Learns from the sample waiting, once the needle after it is known. */
    poll(now) {
        const s = this._waiting;
        if (!s || now - s.t < SETTLE_MS) return;
        this._waiting = null;
        if (!this._hist.length) return;
        const x = this._still(s.t, s.fast ? FAST : READ);
        if (x === null) return;
        this._learn(Math.max(0, x), Math.max(0, -x), s.kw);
        const better = this.learned && (!this._kept || this.n >= this._kept.n);
        if (better && (now - this._savedAt >= SAVE_MS || (this.n >= LEARNED && !(this._kept && this._kept.n >= LEARNED)))) this._save(now);
    }

    _learn(d, r, kw) {
        const x = [d, -r, 1], dot = (v) => v[0] * x[0] + v[1] * x[1] + v[2] * x[2];
        const px = this._p.map(dot), den = FORGET + dot(px), k = px.map((v) => v / den);
        const e = kw - dot(this._theta);
        this._theta = this._theta.map((v, i) => v + k[i] * e);
        this._p = this._p.map((row, i) => row.map((v, j) => (v - k[i] * px[j]) / FORGET));
        const big = Math.max(this._p[0][0], this._p[1][1], this._p[2][2]);
        if (big > P_MAX) this._p = this._p.map((row) => row.map((v) => v * P_MAX / big));
        if (!this._theta.every(isNum)) {
            const kept = this._kept;
            this._reset();
            this._kept = kept;
            return;
        }
        this.n++;
        if (d >= MIN_SHARE) this._drive++;
        if (r >= MIN_SHARE) this._regen++;
        this.err = this.err === null ? Math.abs(e) : this.err * 0.9 + Math.abs(e) * 0.1;
    }

    get learned() {
        return this._drive >= MIN_DRIVE && this._regen >= MIN_REGEN && plausible(this._theta[0], this._theta[1]);
    }

    /* Learned well enough, now or at an earlier start: no more samples
     * needed. */
    get settled() {
        return (this.learned && this.n >= LEARNED) || (!!this._kept && this._kept.n >= LEARNED);
    }

    /* { a, b } in use, or null. */
    get scale() {
        return this.learned && !(this._kept && this._kept.n > this.n) ? { a: this._theta[0], b: this._theta[1] } : this._kept;
    }

    /* The traction's kW for the needle's signed share, or null before a and
     * b are known. */
    kw(x) {
        const s = this.scale;
        return s && isNum(x) ? x * (x < 0 ? s.b : s.a) : null;
    }

    toString() {
        const s = this.scale, f = (v) => v.toFixed(2);
        return (s ? `${f(s.a)}/${f(s.b)} kW a unit` : 'not learned') +
            `, ${this.n} samples` + (this.err === null ? '' : `, rest ${this._theta[2].toFixed(1)} kW, off by ${this.err.toFixed(1)} kW`);
    }

    _load() {
        if (!this._file) return;
        try {
            const k = JSON.parse(this._fs.readFileSync(this._file, 'utf8'));
            if (k && plausible(k.a, k.b)) this._kept = { a: k.a, b: k.b, n: isNum(k.n) ? k.n : 0 };
        } catch (e) {
            /* none yet */
        }
    }

    _save(now) {
        this._savedAt = now;
        const s = { a: this._theta[0], b: this._theta[1] };
        this._kept = { a: s.a, b: s.b, n: this.n };
        if (!this._file) return;
        try {
            const tmp = this._file + '.tmp';
            this._fs.writeFileSync(tmp, JSON.stringify({ a: +s.a.toFixed(3), b: +s.b.toFixed(3), n: this.n }));
            this._fs.renameSync(tmp, this._file);
        } catch (e) {
            if (!this._warned) this._log.warn(`power: the needle's scale not kept: ${e && e.message}`);
            this._warned = true;
        }
    }
}

module.exports = { PowerFit, SETTLE_MS, MIN_DRIVE, MIN_REGEN, LEARNED, SAVE_MS };
