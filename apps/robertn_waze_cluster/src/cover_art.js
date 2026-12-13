// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/**
 * The album's cover beside the song over the whole-cluster map: the JPEG
 * the head unit writes for the phone's player (CarPlay's MediaPlayer
 * currentItemMetadata COVER_FILE, such as
 * /tmp/mediaramdisk_hu/covers/cover_MGU_MediaEngineWifi_18.jpg on an iX3,
 * 2026-12-11), read and decoded (jpeg_decoder.js) into a SIZE x SIZE RGBA
 * picture, its middle square, corners rounded.
 *
 *   const cover = new CoverArt({ note });
 *   cover.want(path, key);   // each tick: the file and the song it is for
 *   cover.current();         // { rgba, version } or null
 *
 * The same file name is written again for another song: a new key (the
 * song) reads it again, and while the song stays it is looked at again
 * every CHECK_MS, read when its time or size changed; the previous song's
 * file as it was (not written again yet) is not shown for the next song
 * for STALE_MS. Only files under COVER_DIR ending in .jpg or .jpeg, at
 * most MAX_BYTES, at most MAX_MP megapixels. Decoded at an eighth of its
 * size (jpeg_decoder.js eighth: a 600 x 600 cover in about half the time),
 * whole only when that is smaller than the square. Everything is
 * asynchronous, and nothing throws: the file is opened once and at most
 * MAX_BYTES read from it, whatever it grows to; the decoding goes a slice
 * at a time (jpeg_decoder.js steps), at most SLICE_MS before the readouts
 * get their turn (on an iX3 a cover took 0.3 to 2.4 s to decode at once,
 * 2026-12-13's logs, the readouts still meanwhile), and stops when the song
 * changes. What fails is noted once a file and reason (note(); the last
 * NOTED_MAX remembered), the cover then none, and each cover shown with its
 * size, the time its decoding took and in how many slices.
 */
'use strict';

const COVER_DIR = '/tmp/mediaramdisk_hu/covers/';
const SIZE = 68;
const RADIUS = 10;
const CHECK_MS = 500;
const STALE_MS = 3000;
const MAX_BYTES = 4 * 1024 * 1024;
const MAX_MP = 4;
const SLICE_MS = 8;
const NOTED_MAX = 128;

/* The path if it is one of the head unit's covers, else null. */
function coverPath(p) {
    return typeof p === 'string' && p.indexOf(COVER_DIR) === 0 && /^[\w.-]+\.jpe?g$/i.test(p.slice(COVER_DIR.length)) ? p : null;
}

/* An image (width x height RGBA) -> its middle square, size x size, each
 * pixel the mean of what it covers, the corners rounded (radius, alpha
 * smoothed). */
function squareOf(image, size, radius) {
    const w = image.width, h = image.height, src = image.data;
    const side = Math.min(w, h), x0 = Math.floor((w - side) / 2), y0 = Math.floor((h - side) / 2);
    const out = Buffer.alloc(size * size * 4);
    for (let y = 0; y < size; y++) {
        const sy0 = y0 + Math.floor(y * side / size), sy1 = Math.max(sy0 + 1, y0 + Math.floor((y + 1) * side / size));
        for (let x = 0; x < size; x++) {
            const sx0 = x0 + Math.floor(x * side / size), sx1 = Math.max(sx0 + 1, x0 + Math.floor((x + 1) * side / size));
            let r = 0, g = 0, b = 0, n = 0;
            for (let sy = sy0; sy < sy1; sy++) {
                for (let sx = sx0; sx < sx1; sx++) {
                    const i = (sy * w + sx) * 4;
                    r += src[i];
                    g += src[i + 1];
                    b += src[i + 2];
                    n++;
                }
            }
            /* the distance outside the rounded square, for its edge */
            const qx = Math.max(Math.abs(x + 0.5 - size / 2) - (size / 2 - radius), 0);
            const qy = Math.max(Math.abs(y + 0.5 - size / 2) - (size / 2 - radius), 0);
            const a = radius > 0 ? Math.min(1, Math.max(0, radius - Math.sqrt(qx * qx + qy * qy) + 0.5)) : 1;
            const o = (y * size + x) * 4;
            out[o] = Math.round(r / n);
            out[o + 1] = Math.round(g / n);
            out[o + 2] = Math.round(b / n);
            out[o + 3] = Math.round(a * 255);
        }
    }
    return out;
}

class CoverArt {
    /* options: fs, steps ((bytes, opts) => a generator returning
     * { width, height, data }) or decode (the same at once), note ((line)
     * => ...), now, clock (ms, for the slices), setImmediate, size,
     * radius. */
    constructor(options) {
        const o = options || {};
        this._fs = o.fs || require('fs');
        this._steps = o.steps || (o.decode ? function* (bytes, opts) { return o.decode(bytes, opts); }
            : (bytes, opts) => require('./jpeg_decoder.js').steps(bytes, opts));
        this._clock = o.clock || Date.now;
        this._setImmediate = o.setImmediate || setImmediate;
        this._note = typeof o.note === 'function' ? o.note : () => {};
        this._now = o.now || Date.now;
        this._size = o.size || SIZE;
        this._radius = o.radius === undefined ? RADIUS : o.radius;
        this._path = null;
        this._key = null;
        this._checked = -Infinity;
        this._stamp = null;     /* the file's mtime and size, as last read */
        this._stale = null;     /* the previous song's: its path and stamp */
        this._since = 0;        /* when the song changed */
        this._busy = false;
        this._cover = null;     /* { rgba, version } */
        this._version = 0;
        this._noted = new Set();
    }

    /* The cover wanted now: the file (any other path, or none, is no
     * cover) and the song it is for. */
    want(path, key) {
        const p = coverPath(path);
        if (p !== this._path || key !== this._key) {
            this._stale = this._cover && this._path ? this._path + ' ' + this._stamp : null;
            this._since = this._now();
            this._path = p;
            this._key = key;
            this._stamp = null;
            this._cover = null;
            this._checked = -Infinity;
        }
        if (p && !this._busy && this._now() - this._checked >= CHECK_MS) {
            this._check(p, key);
        }
    }

    current() {
        return this._cover;
    }

    _say(path, why) {
        const k = path + ' ' + why;
        path = path.split(' ')[0];
        if (!this._noted.has(k)) {
            this._noted.add(k);
            if (this._noted.size > NOTED_MAX) {
                this._noted.delete(this._noted.values().next().value);   /* the oldest */
            }
            try {
                this._note(`cover: ${path.slice(COVER_DIR.length)} ${why}`);
            } catch (e) {
                /* a note is never worth an error */
            }
        }
    }

    _check(path, key) {
        this._busy = true;
        this._checked = this._now();
        let fd = null;
        const fs = this._fs;
        const done = () => {
            if (fd !== null) {
                const f = fd;
                fd = null;
                try {
                    fs.close(f, () => {});
                } catch (e) {
                    /* closed or gone: nothing to do */
                }
            }
            this._busy = false;
        };
        const still = () => this._path === path && this._key === key;
        try {
            fs.open(path, 'r', (err, opened) => {
                if (!err) fd = opened;
                if (err || !still()) {
                    if (err && still()) this._say(path, `unreadable (${err.code || err.message})`);
                    return done();
                }
                fs.fstat(fd, (err1, st) => {
                    if (err1 || !still()) {
                        if (err1 && still()) this._say(path, `unreadable (${err1.code || err1.message})`);
                        return done();
                    }
                    const stamp = st.mtimeMs + ':' + st.size;
                    if (stamp === this._stamp || (path + ' ' + stamp === this._stale && this._now() - this._since < STALE_MS)) {
                        return done();
                    }
                    if (!st.isFile() || st.size > MAX_BYTES || st.size === 0) {
                        this._say(path, `not a cover (${st.size} bytes)`);
                        return done();
                    }
                    /* one byte more than allowed: a file grown past it is seen */
                    const buf = Buffer.alloc(Math.min(st.size, MAX_BYTES) + 1);
                    this._readAll(fd, buf, 0, (err2, n) => {
                        if (err2 || !still()) {
                            if (err2 && still()) this._say(path, `unreadable (${err2.code || err2.message})`);
                            return done();
                        }
                        if (n > MAX_BYTES || n === 0) {
                            this._say(path, `not a cover (${n > MAX_BYTES ? 'over ' + MAX_BYTES : n} bytes)`);
                            return done();
                        }
                        const bytes = n === buf.length ? buf : buf.subarray(0, n);
                        const t0 = this._now();
                        this._decodeAll(bytes, still, (err3, image, slices) => {
                            if (!still()) return done();
                            if (err3) {
                                this._say(path, `not decoded (${err3 && err3.message})`);
                                return done();
                            }
                            try {
                                this._stamp = stamp;
                                this._cover = { rgba: squareOf(image, this._size, this._radius), version: ++this._version };
                                this._say(path + ' ' + stamp, `shown (${image.width}x${image.height}, ${bytes.length} bytes, ${this._now() - t0} ms, ${slices} slices)`);
                            } catch (e) {
                                this._say(path, `not decoded (${e && e.message})`);
                            }
                            done();
                        });
                    });
                });
            });
        } catch (e) {
            this._say(path, `failed (${e && e.message})`);
            done();
        }
    }

    /* Reads into buf from pos until it is full or the file ends: (err, n). */
    _readAll(fd, buf, pos, cb) {
        this._fs.read(fd, buf, pos, buf.length - pos, pos, (err, got) => {
            if (err) return cb(err);
            if (!got || pos + got >= buf.length) return cb(null, pos + got);
            this._readAll(fd, buf, pos + got, cb);
        });
    }

    /* Decodes at an eighth (whole when that is smaller than the square), a
     * slice at a time, until done or no longer wanted: (err, image, slices). */
    _decodeAll(bytes, wanted, cb) {
        const opts = { maxResolutionInMP: MAX_MP, maxMemoryUsageInMB: 64, formatAsRGBA: true };
        let steps, whole = false, slices = 0;
        try {
            steps = this._steps(bytes, Object.assign({ eighth: true }, opts));
        } catch (e) {
            return cb(e);
        }
        const run = () => {
            if (!wanted()) return cb(null, null, slices);
            slices++;
            const t0 = this._clock();
            let image = null;
            try {
                for (;;) {
                    const r = steps.next();
                    if (r.done) {
                        if (whole || Math.min(r.value.width, r.value.height) >= this._size) {
                            image = r.value;
                            break;
                        }
                        whole = true;
                        steps = this._steps(bytes, opts);
                    }
                    if (this._clock() - t0 >= SLICE_MS) break;
                }
            } catch (e) {
                return cb(e);
            }
            if (image) return cb(null, image, slices);
            this._setImmediate(run);
        };
        run();
    }
}

module.exports = { CoverArt, coverPath, squareOf, COVER_DIR, SIZE, RADIUS, CHECK_MS, STALE_MS, MAX_BYTES, SLICE_MS, NOTED_MAX };
