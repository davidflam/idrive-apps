// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/**
 * The range in km, from the battery's charge and what the car used lately:
 *
 *   km = charge (%) / (% used a km)
 *
 * What was used weighs less the further back it was driven (WINDOW_KM), the
 * climate and standing in traffic included, and is kept in drive_state.json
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
const STEP_MAX_KM = 5;

const isNum = (x) => typeof x === 'number' && isFinite(x);

class RangeEstimate {
    constructor(saved) {
        this._used = null;      /* % over _km, both weighed */
        this._km = null;
        this._last = null;      /* { used, km } of the trip at the last add */
        this._shown = null;
        this._shownAt = null;
        if (saved && isNum(saved.used) && isNum(saved.km) && saved.km > 0 &&
            saved.km <= WINDOW_KM * 1.2 && Math.abs(saved.used) <= 100) {
            this._used = saved.used;
            this._km = saved.km;
        }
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
    }

    /* { value: km, at } or null. */
    reading() {
        return this._shown;
    }

    snapshot() {
        return this._km === null ? null : { used: +this._used.toFixed(3), km: +this._km.toFixed(2) };
    }
}

module.exports = { RangeEstimate, WINDOW_KM, START_KM, START_KWH_100KM, SHOW_MS };
