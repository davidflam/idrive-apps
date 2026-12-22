// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/**
 * The power at the wheels in kW, from the car's own eDRIVE needle:
 *
 *   kW = a x drive share - b x recuperation share
 *
 * The needle (vehicle_data.js powerOf) comes from the car as it changes. a
 * and b (kW a unit of the needle) are learned from the energy the car says
 * is in its battery (vehicle_data.js hvEnergyOf, in steps of about 6 Wh,
 * rising while it recuperates): over each WINDOW_MS or so of driving, what
 * the battery lost is the needle's mean times a and b, and what the car
 * itself draws (the climate, the heater, the 12 V). That is the fit's third
 * term, c, learned with the others and left out of kw(), which is the
 * traction alone. By recursive least squares (as the needle is scaled in
 * idrive7-apps' fastkw.js, MIT License, Copyright (c) 2026
 * cauliflowermossgrape), from the iX3's most as the first guess.
 *
 * A window begins and ends as the energy changes, so that its steps do not
 * matter, and none spans P, where a cable may charge. a and b are kept in
 * options.file across starts. Nothing here throws.
 */
'use strict';

const WINDOW_MS = 30000, WINDOW_MAX_MS = 60000;
/* the first guess, kW a unit: 210 kW driving, 134 recuperating (dashboard.js
 * POWER_DRIVE_KW), and 1 kW drawn; how far off each may be */
const START = [2.1, 1.34, 1];
const SPREAD = [0.7, 0.5, 2], SPREAD_KEPT = [0.2, 0.2, 2];
/* how far off a window is (kW), and how fast the old ones fade */
const NOISE_KW = 2, FORGET = 0.995, SPREAD_MAX = 3;
/* windows before the fit is used: driving, and recuperating, this much of
 * the needle in the mean */
const DRIVE_SHARE = 3, REGEN_SHARE = 1, MIN_DRIVE = 10, MIN_REGEN = 5;
const A_MIN = 0.3, A_MAX = 6, KW_MAX = 400;
const SAVE_MS = 300000;

const isNum = (x) => typeof x === 'number' && isFinite(x);
const plausible = (a, b) => isNum(a) && isNum(b) && a >= A_MIN && a <= A_MAX && b >= A_MIN && b <= A_MAX;
const diagonal = (s) => s.map((v, i) => s.map((_, j) => (i === j ? v * v : 0)));

class PowerFit {
    /* options: file (where a and b are kept; none: not kept), fs, log */
    constructor(options) {
        const o = options || {};
        this._fs = o.fs || require('fs');
        this._file = o.file || null;
        this._log = o.log || { info() {}, warn() {} };
        this._theta = START.slice();
        this._p = diagonal(SPREAD);
        this.n = 0;
        this._drive = 0;
        this._regen = 0;
        this.err = null;
        this._kept = null;      /* { a, b } of an earlier start, until these are learned */
        this._x = null;         /* the needle now, and since when it is summed */
        this._at = null;
        this._from = null;      /* the window: { kwh, t, d, r }, the needle's sums (share x ms) */
        this._kwh = null;
        this._savedAt = null;
        this._load();
    }

    /* The window's sums up to t. */
    _sum(t) {
        const w = this._from;
        if (w && this._x !== null) {
            const dt = t - this._at;
            if (dt < 0) this._from = null;       /* the clock set back */
            else if (this._x >= 0) w.d += this._x * dt;
            else w.r -= this._x * dt;
        }
        this._at = t;
    }

    /* The needle's signed share, as it came at t; null: no reading. */
    needle(x, t) {
        if (!isNum(t)) return;
        this._sum(t);
        this._x = isNum(x) ? x : null;
        if (this._x === null) this._from = null;
    }

    /* In P: no window. */
    parked() {
        this._from = null;
    }

    /* The energy in the battery, kWh, as it came at t. */
    energy(kwh, t) {
        if (!isNum(kwh) || !isNum(t) || kwh === this._kwh) return;
        this._kwh = kwh;
        this._sum(t);
        const w = this._from;
        if (w && t - w.t < WINDOW_MS) return;
        this._from = this._x === null ? null : { kwh, t, d: 0, r: 0 };
        if (!w || t - w.t > WINDOW_MAX_MS) return;
        const ms = t - w.t, kw = (w.kwh - kwh) * 3600000 / ms;
        if (Math.abs(kw) > KW_MAX) return;
        this._learn(w.d / ms, w.r / ms, kw);
        if (this._savedAt === null || t < this._savedAt) this._savedAt = t;
        if (this.learned && t - this._savedAt >= SAVE_MS) this._save(t);
    }

    _learn(d, r, kw) {
        const x = [d, -r, 1], dot = (v) => v[0] * x[0] + v[1] * x[1] + v[2] * x[2];
        const px = this._p.map(dot), den = FORGET * NOISE_KW * NOISE_KW + dot(px), k = px.map((v) => v / den);
        const e = kw - dot(this._theta);
        this._theta = this._theta.map((v, i) => v + k[i] * e);
        this._p = this._p.map((row, i) => row.map((v, j) => (v - k[i] * px[j]) / FORGET));
        const big = Math.max(this._p[0][0], this._p[1][1], this._p[2][2]), max = SPREAD_MAX * SPREAD_MAX;
        if (big > max) this._p = this._p.map((row) => row.map((v) => v * max / big));
        this.n++;
        if (d >= DRIVE_SHARE) this._drive++;
        if (r >= REGEN_SHARE) this._regen++;
        this.err = this.err === null ? Math.abs(e) : this.err * 0.9 + Math.abs(e) * 0.1;
    }

    get learned() {
        return this._drive >= MIN_DRIVE && this._regen >= MIN_REGEN && plausible(this._theta[0], this._theta[1]);
    }

    /* { a, b } in use, or null. */
    get scale() {
        return this.learned ? { a: this._theta[0], b: this._theta[1] } : this._kept;
    }

    /* The traction's kW for the needle's signed share, or null before a and
     * b are known. */
    kw(x) {
        const s = this.scale;
        return s && isNum(x) ? x * (x < 0 ? s.b : s.a) : null;
    }

    toString() {
        const t = this._theta.map((v) => v.toFixed(2));
        return `${t[0]}/${t[1]} kW a unit${this.learned ? '' : this._kept ? ' (kept)' : ' (not used yet)'}, ${t[2]} kW besides, ` +
            `${this.n} windows` + (this.err === null ? '' : `, off by ${this.err.toFixed(1)} kW`);
    }

    _load() {
        if (!this._file) return;
        try {
            const k = JSON.parse(this._fs.readFileSync(this._file, 'utf8'));
            if (k && plausible(k.a, k.b)) {
                this._kept = { a: k.a, b: k.b };
                this._theta = [k.a, k.b, START[2]];
                this._p = diagonal(SPREAD_KEPT);
            }
        } catch (e) {
            /* none yet */
        }
    }

    _save(now) {
        this._savedAt = now;
        if (!this._file) return;
        try {
            const tmp = this._file + '.tmp';
            this._fs.writeFileSync(tmp, JSON.stringify({ a: +this._theta[0].toFixed(3), b: +this._theta[1].toFixed(3) }));
            this._fs.renameSync(tmp, this._file);
        } catch (e) {
            if (!this._warned) this._log.warn(`power: the needle's scale not kept: ${e && e.message}`);
            this._warned = true;
        }
    }
}

module.exports = { PowerFit, WINDOW_MS, WINDOW_MAX_MS, MIN_DRIVE, MIN_REGEN, SAVE_MS };
