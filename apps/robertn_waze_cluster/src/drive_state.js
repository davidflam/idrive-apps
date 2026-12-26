// SPDX-License-Identifier: GPL-3.0-or-later
'use strict';

/* One write budget for all instruments. Only the slow dashboard tick checks
 * it. No logging per sample, timer, synchronous write or shutdown flush.
 * Elapsed time for wear limits, wall time only for recognising a restart. */
const path = require('path');
const VERSION = 1, MIN_KM = 0.001;
const MIN_MS = 5 * 60000, PERIOD_MS = 10 * 60000, PARK_MS = 2000;
const RESUME_MS = 15 * 60000, SIGNAL_WAIT_MS = 5000;
const between = (n, max) => Number.isFinite(n) && n >= 0 && n <= max;

class DriveState {
    constructor(dir, log, fs = require('fs')) {
        this._fs = fs;
        this._file = path.join(dir, 'drive_state.json');
        this._log = log;
        this._last = null;
        this._parkSince = null;
        this._km = 0;
        this._busy = false;
        this._disabled = false;
        this._warned = false;
        this.saved = this._read(this._file);
        if (!this.saved) {
            /* Leave the old files for a downgrade. Migration costs no write. */
            this.saved = { range: this._read(path.join(dir, 'range.json')), fit: this._read(path.join(dir, 'power_fit.json')) };
        } else if (this.saved.version !== VERSION) {
            /* A newer app may own this format. Never overwrite its file. */
            this._disabled = true;
            this.saved = {};
        }
        this.pending = this.saved.parked === false;
        this._waitingSince = null;
    }

    _read(file) {
        try {
            return JSON.parse(this._fs.readFileSync(file, 'utf8'));
        } catch (e) {
            if (e.code !== 'ENOENT' && !(e instanceof SyntaxError)) {
                this._disabled = true;
                this._warn(e);
            }
            return null;
        }
    }

    _warn(e) {
        if (!this._warned) this._log.warn(`drive state: not kept: ${e && e.message}`);
        this._warned = true;
    }

    /* Decide once, as the first signals arrive. Never import a speed, a
     * power sample or integration timestamps from a different process. */
    resume(now, elapsed, gear, speed) {
        if (this._waitingSince === null) this._waitingSince = elapsed;
        const s = this.saved, t = s.trip;
        const recent = Number.isFinite(s.at) && between(now - s.at, RESUME_MS) &&
            between(elapsed - this._waitingSince, SIGNAL_WAIT_MS);
        if (recent && gear !== 'P' && (!gear || speed === null)) return null;
        this.pending = false;
        if (!recent || !gear || gear === 'P' || speed === null ||
            !t || !between(t.km, 100000) || !between(t.batteryKm, t.km) || !Number.isFinite(t.used) ||
            Math.abs(t.used) > 10000 || !(t.back === null || between(t.back, 10000))) return null;
        this._km = t.km;
        return t;
    }

    /* At least five minutes after start or any attempt, including failures.
     * A stable P can bring the next save forward, never add another save. */
    due(elapsed, parked, km) {
        if (this._disabled || this._busy) return false;
        if (this._last === null || elapsed < this._last) this._last = elapsed;
        if (!parked) this._parkSince = null;
        else if (this._parkSince === null) this._parkSince = elapsed;
        const interval = elapsed - this._last;
        if (interval < MIN_MS || km - this._km < MIN_KM) return false;
        return parked ? elapsed - this._parkSince >= PARK_MS : interval >= PERIOD_MS;
    }

    save(elapsed, data) {
        this._last = elapsed;
        this._busy = true;
        const tmp = this._file + '.tmp';
        const done = (error) => {
            this._busy = false;
            if (error) this._warn(error);
            else this._km = data.trip.km;
        };
        try {
            this._fs.writeFile(tmp, JSON.stringify(data), { mode: 0o600 }, (error) => {
                if (error) return done(error);
                try {
                    this._fs.rename(tmp, this._file, done);
                } catch (e) {
                    done(e);
                }
            });
        } catch (e) {
            done(e);
        }
    }
}

module.exports = { DriveState, VERSION, RESUME_MS };
