// SPDX-License-Identifier: GPL-3.0-or-later
'use strict';

/* The iDrive 7 diagnostic stream. A source is a particular field AND
 * instance. Keep the most recent records while the render reconnects.
 * Sequence numbers are assigned before queuing so a gap stays visible. */
const SOURCES = {
    accGuidance: 'guidance', assistMode: 'mode', assistSpeed: 'xad',
    assistLongitudinal: 'longitudinal', desired1: 'desired1', desired2: 'desired2'
};
const PENDING = 128;
const MAX_BYTES = 1800; // even escaped once more, fits control.cpp's 4096

// The native reader accepts printable ASCII. Escape Unicode inside the
// JSON string before LineSocket wraps it in the flat command.
function encode(item) {
    return JSON.stringify(item).replace(/[^ -~]/g, (c) =>
        '\\u' + ('000' + c.charCodeAt(0).toString(16)).slice(-4));
}

function hexValues(value, out, path) {
    if (Number.isSafeInteger(value)) {
        out[path || 'value'] = (value < 0 ? '-0x' : '0x') + Math.abs(value).toString(16);
    } else if (value && typeof value === 'object') {
        Object.keys(value).forEach((k) => hexValues(value[k], out, path ? path + '.' + k : k));
    }
}

class AccTrace {
    constructor(send, now, elapsed, speedFreshMs) {
        this.send = send;
        this.speedFreshMs = speedFreshMs;
        this.now = now;
        this.elapsed = elapsed;
        this.session = now() + '-' + process.pid;
        this.seq = 0;
        this.queue = [];
        this.last = {};
    }

    /* Samples and subscription outcomes never depend on the app-note
     * throttles. The only periodic input is a speed reference from poll. */
    record(reading, raw, speed, speedAt, event) {
        const source = reading === 'speed' ? reading : SOURCES[reading];
        if (!source) return;
        try {
            const mono = Math.floor(this.elapsed());
            const age = speedAt === null ? null : mono - Math.floor(speedAt);
            const item = { v: 1, session: this.session, t: this.now(), mono, source, age,
                speed: speed && age !== null && age >= 0 && age <= this.speedFreshMs ? speed.value : null };
            if (event) {
                item.event = event;
                delete this.last[source];
            } else if (source === 'speed') {
                const last = this.last.speed;
                if (last && mono >= last.at && mono - last.at < 500) return;
                this.last.speed = { at: mono };
                item.raw = item.speed;
            } else {
                // Compare before formatting hex. Counter-only changes need
                // one snapshot a second. Keep every change of valueRequestSpeed.
                const key = JSON.stringify(raw, (k, v) => /^(cRC|aliv|cHL)/.test(k) ? undefined : v);
                const last = this.last[source];
                if (last && key === last.key && mono >= last.at && mono - last.at < 1000) return;
                item.raw = raw;
                if (key === undefined) item.event = 'invalid';
                else if (key.length <= MAX_BYTES) {
                    this.last[source] = { key, at: mono };
                    item.hex = Object.create(null);
                    hexValues(raw, item.hex, '');
                }
            }
            item.seq = ++this.seq;
            let text = encode(item);
            if (text.length > MAX_BYTES) {
                // The integer representation is lossless even if its hex
                // duplicate won't fit. Never write a partial JSON object.
                delete item.hex;
                text = encode(item);
                if (text.length > MAX_BYTES) {
                    const g = raw && (raw.value || raw);
                    item.bytes = text.length;
                    item.event = 'oversize';
                    item.raw = g && Number.isSafeInteger(g.valueRequestSpeed) ?
                        { valueRequestSpeed: g.valueRequestSpeed } : null;
                    text = encode(item);
                }
            }
            if (this.queue.length === PENDING) this.queue.shift();
            this.queue.push(text);
            this.flush();
        } catch (e) {
            // Diagnostic failures must not stop vehicle readings.
        }
    }

    flush() {
        try {
            for (let i = 0; i < 8 && this.queue.length; i++) {
                if (!this.send(this.queue[0])) break;
                this.queue.shift();
            }
        } catch (e) {
            // The next poll retries a disconnected socket.
        }
    }
}

module.exports = { AccTrace };
