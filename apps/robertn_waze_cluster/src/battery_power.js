// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/**
 * The power of the high-voltage battery, for an electric car whose eDRIVE
 * needle sends no value (an iX3's stays at 15 and 15 however it is driven,
 * 2026-12-22): the current the battery unit measures, asked for over the
 * head unit's own diagnostic link, times the voltage the car sends.
 *
 * It only reads. The one request it can make is UDS 22
 * (ReadDataByIdentifier) for a CURRENT identifier, to the battery unit: no
 * session, no write, no routine. About once a second, one at a time, and
 * only while poll() is told to (the map on the whole cluster, driving), so
 * a parked car can sleep.
 *
 * kw() is the traction alone: what the battery gives less what the car
 * draws standing in traffic (the climate, the 12 V), learned at each stop.
 *
 * The link, the identifiers and their scale are as idrive7-apps' diag.js,
 * signals.js and eDrive have them (MIT License, Copyright (c) 2026
 * cauliflowermossgrape). Nothing here throws.
 */
'use strict';

const path = require('path');

const TASU = 'com.harman.infotainment.systemfunctions.tasu.tasu.InternalTasu';
const TASU_INSTANCE = 'SystemFunctionsInternalTasuInst1';
const TESTER = 0xF2, BATTERY_UNIT = 0x07, READ = 0x22;
/* the battery's current: 4 bytes, signed, 0.01 A, negative while it gives
 * power. E561: the iX3 and iX; DD69: older ones */
const CURRENT = Object.freeze([0xE561, 0xDD69]);
const AMPS_MAX = 800, KW_MAX = 400;
/* between two requests' starts, how long one may take, and how long after
 * so many without an answer in a row */
const EVERY_MS = 1000, ANSWER_MS = 900, CALL_MS = 2000, MISSES = 6, PAUSE_MS = 30000;
/* a power this old is none; a voltage this old is not used */
const FRESH_MS = 3500, VOLTS_FRESH_MS = 600000;
/* without it: an iX3's, empty and full (as eDrive has them) */
const VOLTS_EMPTY = 330, VOLTS_FULL = 395;
/* what the car draws besides, kW: until learned, and within; each reading
 * standing still counts this much, once stopped for SETTLE_MS */
const DRAW_START = 1, DRAW_MAX = 8, DRAW_K = 0.2, SETTLE_MS = 2000;

const isNum = (x) => typeof x === 'number' && isFinite(x);

function bytesOf(b) {
    if (!b) return [];
    if (Buffer.isBuffer(b) || Array.isArray(b) || b instanceof Uint8Array) return Array.prototype.slice.call(b);
    if (b.data) return bytesOf(b.data);
    return isNum(b.length) ? Array.prototype.slice.call(b) : [];
}

/* A TASU response -> the battery unit's UDS answer, or null: a 9-byte
 * header, the unit's address at 6. */
function answerOf(v) {
    const err = v && v.errorCode;
    if (err !== undefined && err !== 'NO_ERROR' && err !== 0) return null;
    const b = bytesOf(v && (v.udsResponse !== undefined ? v.udsResponse : v));
    return b.length >= 12 && b[2] !== 0x7F && b[6] === BATTERY_UNIT ? b.slice(9) : null;
}

/* A positive answer for did -> A, + driving, or null. */
function ampsOf(uds, did) {
    if (!uds || uds.length < 7 || uds[0] !== READ + 0x40 || (uds[1] << 8 | uds[2]) !== did) return null;
    const a = -Buffer.from(uds.slice(3, 7)).readInt32BE(0) / 100;
    return Math.abs(a) <= AMPS_MAX ? a || 0 : null;
}

/* The head unit's native SOME/IP module, as the SDK itself loads it: not
 * one of the modules the linker knows, so asked for by a variable. */
function nativeSomeip() {
    const name = 'someip', load = require;
    return load(name);
}
/* The interface's description the installer writes for the app:
 * oap_<uid>/someipInterfaces, the app in oap_<uid>/source/javascript. */
function interfaceConfig() {
    const file = TASU.replace(/\./g, '_') + '.json', fs = require('fs');
    const up = [path.join(__dirname, '..', '..'), path.join(process.cwd(), '..')];
    let error = null;
    for (const dir of up) {
        try {
            return JSON.parse(fs.readFileSync(path.join(dir, 'someipInterfaces', file), 'utf8'));
        } catch (e) {
            error = error || e;
        }
    }
    throw error;
}

class BatteryPower {
    /* options: connect (() => Promise<proxy>; the native one), note (a line
     * for the render's log), now, setTimeout, clearTimeout */
    constructor(options) {
        const o = options || {};
        this._connect = o.connect || BatteryPower.connect;
        this._note = o.note || (() => {});
        this._now = o.now || (() => process.uptime() * 1000);
        this._setTimeout = o.setTimeout || setTimeout;
        this._clearTimeout = o.clearTimeout || clearTimeout;
        this._link = null;      /* the proxy, once set up */
        this._linking = false;
        this._wait = 0;         /* nothing is asked before this */
        this._asked = null;     /* { did, at, timer }: the request out */
        this._did = 0;          /* CURRENT's index: the one that answers */
        this._known = false;
        this._misses = 0;
        this._volts = null;     /* { v, at } */
        this._charge = null;
        this._still = null;     /* since when the car stands */
        this._total = null;     /* { kw, at } the battery's */
        this.draw = DRAW_START;
        this._learnedDraw = false;
        this.stats = { asked: 0, answered: 0, ms: 0, why: '' };
    }

    /* The proxy, each native call from a tick of its own: made inside a
     * promise's chain beside the SDK's own calls they can lock up. */
    static connect(onAnswer) {
        const tick = (fn) => new Promise((resolve, reject) => setImmediate(() => {
            try { Promise.resolve(fn()).then(resolve, reject); } catch (e) { reject(e); }
        }));
        let p;
        return tick(() => nativeSomeip().buildProxy(interfaceConfig(), TASU_INSTANCE))
            .then((x) => { p = x; return tick(() => p.init()); })
            .then(() => tick(() => p.subscribe({ name: 'sendTasuResponse', onReceive: onAnswer })))
            .then(() => ({ send: (request) => tick(() => p.callMethod('sendTasuRequest', request, CALL_MS)) }));
    }

    /* the battery's voltage, as the car sends it (0.1 V) */
    volts(raw) {
        const v = raw / 10;
        if (isNum(v) && v >= 150 && v <= 1000) this._volts = { v, at: this._now() };
    }

    /* the voltage now: the car's, else from the charge (%, some 5 % off) */
    _voltage(now) {
        if (this._volts && now - this._volts.at <= VOLTS_FRESH_MS) return this._volts.v;
        return isNum(this._charge) ? VOLTS_EMPTY + (VOLTS_FULL - VOLTS_EMPTY) * Math.max(0, Math.min(100, this._charge)) / 100 : null;
    }

    charge(pct) {
        this._charge = pct;
    }

    /* ask: the power is wanted (its link is set up); driving: it may be
     * asked for; kmh: the speed. */
    poll(ask, driving, kmh) {
        const now = this._now();
        if (kmh === 0) {
            if (this._still === null) this._still = now;
        } else {
            this._still = null;
        }
        if (!ask || now < this._wait) return;
        if (!this._link) {
            this._setUp();
            return;
        }
        if (!driving || this._asked || this._voltage(now) === null) return;
        this._wait = now + EVERY_MS;
        this._ask(now);
    }

    _setUp() {
        if (this._linking) return;
        this._linking = true;
        this._note('battery power: the needle sends no value, setting up the link');
        Promise.resolve()
            .then(() => this._connect((v) => this._answer(v)))
            .then((link) => {
                this._link = link;
                this._linking = false;
                this._note('battery power: link ready');
            })
            .catch((e) => {
                this._linking = false;
                this._pause(`no link: ${e && e.message || e}`);
            });
    }

    _pause(why) {
        this._wait = this._now() + PAUSE_MS;
        if (why !== this.stats.why) this._note(`battery power: ${why}`);
        this.stats.why = why;
    }

    _ask(now) {
        const did = CURRENT[this._did];
        const asked = this._asked = { did, at: now, timer: null };
        this.stats.asked++;
        asked.timer = this._setTimeout(() => this._missed(asked, 'no answer'), CALL_MS + ANSWER_MS);
        Promise.resolve()
            .then(() => this._link.send({ sourceAddress: TESTER, targetAddress: BATTERY_UNIT, serviceID: READ, subroutineID: 0,
                udsDataLength: 2, udsData: Buffer.from([did >> 8, did & 0xFF]), deadlockTime: 0 }))
            .then((r) => {
                if (this._asked !== asked) return;
                const verdict = r && typeof r === 'object' ? Object.keys(r).map((k) => r[k]).find((x) => typeof x === 'string') : r;
                if (typeof verdict === 'string' && verdict !== 'NO_ERROR' && verdict !== 'REQUEST_PENDING') {
                    this._missed(asked, verdict);
                    return;
                }
                this._clearTimeout(asked.timer);
                asked.timer = this._setTimeout(() => this._missed(asked, 'no answer'), ANSWER_MS);
            })
            .catch((e) => this._missed(asked, String(e && e.message || e)));
    }

    _missed(asked, why) {
        if (this._asked !== asked) return;
        this._clearTimeout(asked.timer);
        this._asked = null;
        /* the other identifier, until one is known to answer */
        if (!this._known) this._did = (this._did + 1) % CURRENT.length;
        if (++this._misses >= MISSES) {
            this._misses = 0;
            this._pause(`${asked.did.toString(16).toUpperCase()}: ${why.slice(0, 120)}`);
        }
    }

    /* Every app gets every unit's answers: only the battery's to what was
     * asked, or its refusal of a read, is ours. */
    _answer(v) {
        try {
            const asked = this._asked, uds = asked && answerOf(v);
            if (!uds) return;
            if (uds[0] === 0x7F) {
                if (uds[1] === READ && uds[2] !== 0x78) this._missed(asked, `refused ${uds[2].toString(16)}`);
                return;
            }
            const a = ampsOf(uds, asked.did);
            if (a === null) return;
            const now = this._now(), volts = this._voltage(now);
            this._clearTimeout(asked.timer);
            this._asked = null;
            this._misses = 0;
            this.stats.answered++;
            this.stats.ms += now - asked.at;
            if (!this._known) {
                this._known = true;
                this._note(`battery power: ${asked.did.toString(16).toUpperCase()} answers, ${a.toFixed(1)} A at ${volts.toFixed(0)} V`);
            }
            const kw = volts * a / 1000;
            if (volts === null || Math.abs(kw) > KW_MAX) return;
            this._total = { kw, at: now };
            if (this._still !== null && now - this._still >= SETTLE_MS && kw >= 0) {
                this._learnedDraw = true;
                this.draw += DRAW_K * (Math.min(kw, DRAW_MAX) - this.draw);
            }
        } catch (e) {
            /* the next answer */
        }
    }

    /* A starting estimate only. Leave the current, timing and link behind. */
    restoreDraw(kw) {
        if (isNum(kw) && kw >= 0 && kw <= DRAW_MAX) {
            this.draw = kw;
            this._learnedDraw = true;
        }
    }

    savedDraw() {
        return this._learnedDraw ? +this.draw.toFixed(3) : null;
    }

    /* The traction's kW: + driving, - recuperating, 0 standing; null
     * without a fresh reading. */
    kw() {
        const t = this._total;
        if (!t || this._now() - t.at > FRESH_MS) return null;
        return this._still !== null ? 0 : t.kw - this.draw;
    }

    toString() {
        const s = this.stats, t = this._total;
        return `battery ${t ? t.kw.toFixed(1) : '--'} kW, ${this.draw.toFixed(2)} kW besides, ${s.answered}/${s.asked} read` +
            (s.answered ? `, ${Math.round(s.ms / s.answered)} ms` : '');
    }
}

module.exports = { BatteryPower, answerOf, ampsOf, CURRENT, TASU, EVERY_MS, FRESH_MS, MISSES, PAUSE_MS, DRAW_START };
