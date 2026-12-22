// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/**
 * The range in km, from the battery's charge and what the car used lately:
 *
 *   km = charge (%) / (% used a km)
 *
 * What was used weighs less the further back it was driven (WINDOW_KM), the
 * climate and standing in traffic included, and is kept in options.file
 * across starts. One easy drive must not promise too much: an iX3 used 10.6
 * kWh/100 km over 108 km (its log, 2026-12-22), 700 km a charge. The first time it begins as START_KM driven at
 * START_KWH_100KM. The battery's size only matters for that and for the
 * bounds. Worked out again every SHOW_MS, so that one hard acceleration
 * does not move the number. Nothing here throws.
 */
'use strict';

const WINDOW_KM = 100;
const START_KM = 100, START_KWH_100KM = 18;
const MIN_KWH_100KM = 8, MAX_KWH_100KM = 50;
const SHOW_MS = 30000;
const SAVE_MS = 300000;
const STEP_MAX_KM = 5;

const isNum = (x) => typeof x === 'number' && isFinite(x);

class RangeEstimate {
    /* options: file (where it is kept; none: not kept), fs, log */
    constructor(options) {
        const o = options || {};
        this._fs = o.fs || require('fs');
        this._file = o.file || null;
        this._log = o.log || { info() {}, warn() {} };
        this._used = null;      /* % over _km, both weighed */
        this._km = null;
        this._last = null;      /* { used, km } of the trip at the last add */
        this._shown = null;
        this._shownAt = null;
        this._savedAt = null;
        this._savedKm = 0;
        this._load();
    }

    /* pct, kwh: the charge now and what the battery holds full, or null;
     * used, km: this trip's totals (% and km); parked: in P, where what is
     * used is not driving's; now: ms */
    add(pct, kwh, used, km, parked, now) {
        if (!isNum(pct) || !isNum(kwh) || !(kwh > 0)) return;
        if (this._km === null) {
            this._km = START_KM;
            this._used = START_KM * START_KWH_100KM / kwh;
        }
        const last = this._last;
        this._last = { used, km };
        if (last && !parked) {
            const dk = km - last.km, du = used - last.used;
            if (dk >= 0 && dk <= STEP_MAX_KM && isNum(du)) {
                const keep = Math.exp(-dk / WINDOW_KM);
                this._km = this._km * keep + dk;
                this._used = this._used * keep + du;
            }
        }
        if (this._shownAt === null || now < this._shownAt || now - this._shownAt >= SHOW_MS) {
            const rate = Math.min(MAX_KWH_100KM / kwh, Math.max(MIN_KWH_100KM / kwh, this._used / this._km));
            this._shown = { value: Math.round(pct / rate), at: now };
            this._shownAt = now;
            this.kwh100 = rate * kwh;
        }
        if (this._savedAt === null || now < this._savedAt) this._savedAt = now;
        if (now - this._savedAt >= SAVE_MS && km !== this._savedKm) {
            this._savedAt = now;
            this._savedKm = km;
            this._save();
        }
    }

    /* { value: km, at } or null. */
    reading() {
        return this._shown;
    }

    _load() {
        if (!this._file) return;
        try {
            const k = JSON.parse(this._fs.readFileSync(this._file, 'utf8'));
            if (k && isNum(k.used) && isNum(k.km) && k.km > 0 && k.km <= WINDOW_KM * 1.2 && Math.abs(k.used) <= 100) {
                this._used = k.used;
                this._km = k.km;
            }
        } catch (e) {
            /* none yet */
        }
    }

    _save() {
        if (!this._file) return;
        try {
            const tmp = this._file + '.tmp';
            this._fs.writeFileSync(tmp, JSON.stringify({ used: +this._used.toFixed(3), km: +this._km.toFixed(2) }));
            this._fs.renameSync(tmp, this._file);
        } catch (e) {
            if (!this._warned) this._log.warn(`range: not kept: ${e && e.message}`);
            this._warned = true;
        }
    }
}

module.exports = { RangeEstimate, WINDOW_KM, START_KM, START_KWH_100KM, SHOW_MS, SAVE_MS };
