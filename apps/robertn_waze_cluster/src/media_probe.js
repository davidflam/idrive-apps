// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/**
 * media_probe - finds where the head unit tells what is playing (title,
 * artist), for a readout of it over the map: logs, once a start, the
 * SOME/IP interfaces of iDrive 7's interface database
 * (/etc/oap/someip/someip-interfaces.json, the one MainApp installs an
 * app's manifest against) whose names speak of media, audio, a player, the
 * radio, a phone or a projection (CarPlay, Android Auto), each with its
 * instances, fields (r getter, w setter, s notifier), broadcasts and
 * methods; then those of any other name with a field, broadcast or method
 * speaking of the album's picture (cover, artwork, album, picture, image,
 * thumbnail), for a picture of the album beside the song. It only reads that file: the app's manifest asks for none of
 * them, as MainApp refuses an app asking for an interface, instance or field
 * the unit does not have; a later version asks for the one found here.
 *
 *   media probe: <interface> [extends <base>] instances A=1,B=2 fields
 *                f(rs),... broadcasts e,... methods m,...
 *
 * Nothing here throws, and it never holds up the app: the file is read
 * PROBE_DELAY_MS after start, at most PROBE_MAX_BYTES, without blocking.
 */
'use strict';

const DB_PATH = '/etc/oap/someip/someip-interfaces.json';
const PROBE_DELAY_MS = 30000;
const PROBE_MAX_BYTES = 64 * 1024 * 1024;
/* At most this many interfaces logged by their names, and MAX_ART_INTERFACES
 * more by their members, each line at most LINE_MAX characters (longer ones
 * go as parts, [1/3] ...). */
const MAX_INTERFACES = 80;
const MAX_ART_INTERFACES = 40;
const LINE_MAX = 900;
const MEDIA_NAME = /media|entertain|audio|player|music|tuner|radio|multimedia|carplay|projection|phone|telephon|cover|track|song|title|sound|album|artwork/i;
const ART_MEMBER = /cover|artwork|album|picture|image|thumbnail/i;

function isMap(v) {
    return !!v && typeof v === 'object' && !Array.isArray(v);
}

/* An interface's members of one kind (fields, events, methods), its base
 * interfaces' first (extends), as MainApp reads them. */
function members(db, ifData, key, depth) {
    if (!isMap(ifData) || depth > 20) {
        return {};
    }
    const base = ifData.extends ? db.interfaces[ifData.extends] : null;
    return Object.assign({}, base ? members(db, base, key, depth + 1) : {}, isMap(ifData[key]) ? ifData[key] : {});
}

/* The interface has a field, broadcast or method speaking of a picture
 * (ART_MEMBER); never throws. */
function hasArt(db, id) {
    try {
        const ifData = db.interfaces[id];
        return ['fields', 'events', 'methods'].some((k) => Object.keys(members(db, ifData, k, 0)).some((n) => ART_MEMBER.test(n)));
    } catch (e) {
        return false;
    }
}

/* One interface in words (the module's head). */
function describe(db, id) {
    const ifData = db.interfaces[id];
    const inst = isMap(db.instanceIDs) && isMap(db.instanceIDs[id]) ? db.instanceIDs[id] : {};
    const fields = members(db, ifData, 'fields', 0);
    const flags = (f) => (isMap(f) ? (f.getter ? 'r' : '') + (f.setter ? 'w' : '') + (f.notifier ? 's' : '') : '');
    const parts = [`media probe: ${id}`];
    if (isMap(ifData) && ifData.extends) {
        parts.push(`extends ${ifData.extends}`);
    }
    parts.push('instances ' + (Object.keys(inst).map((n) => `${n}=${inst[n]}`).join(',') || '-'));
    parts.push('fields ' + (Object.keys(fields).map((n) => `${n}(${flags(fields[n])})`).join(',') || '-'));
    parts.push('broadcasts ' + (Object.keys(members(db, ifData, 'events', 0)).join(',') || '-'));
    parts.push('methods ' + (Object.keys(members(db, ifData, 'methods', 0)).join(',') || '-'));
    return parts.join(' ');
}

/* A line, in parts of at most LINE_MAX characters. */
function split(line) {
    if (line.length <= LINE_MAX) {
        return [line];
    }
    const size = LINE_MAX - 20;
    const n = Math.ceil(line.length / size);
    const out = [];
    for (let i = 0; i < n; i++) {
        out.push(`media probe [${i + 1}/${n}] ${line.slice(i * size, (i + 1) * size)}`);
    }
    return out;
}

/* The lines to log for the database's text, or one saying why there are
 * none. */
function probeLines(text) {
    let db;
    try {
        db = JSON.parse(text);
    } catch (e) {
        return ['media probe: the interface database is not JSON'];
    }
    if (!isMap(db) || !isMap(db.interfaces)) {
        return ['media probe: the interface database has no interfaces'];
    }
    const all = Object.keys(db.interfaces);
    const found = all.filter((id) => MEDIA_NAME.test(id)).sort();
    const art = all.filter((id) => !MEDIA_NAME.test(id) && hasArt(db, id)).sort();
    const out = [`media probe: ${found.length} of ${all.length} interfaces speak of media` +
        (found.length > MAX_INTERFACES ? `, the first ${MAX_INTERFACES} logged` : '') +
        `; ${art.length} more have a member speaking of a picture` +
        (art.length > MAX_ART_INTERFACES ? `, the first ${MAX_ART_INTERFACES} logged` : '')];
    found.slice(0, MAX_INTERFACES).concat(art.slice(0, MAX_ART_INTERFACES)).forEach((id) => {
        let line;
        try {
            line = describe(db, id);
        } catch (e) {
            line = `media probe: ${id} unreadable: ${e && e.message}`;
        }
        split(line).forEach((l) => out.push(l));
    });
    return out;
}

/* Logs the probe once, PROBE_DELAY_MS from now. options: log ({info}), fs,
 * path, delayMs, setTimeout (the tests). Returns a function that cancels it. */
function startMediaProbe(options) {
    const o = options || {};
    const log = o.log || { info() {} };
    const fs = o.fs || require('fs');
    const file = o.path || DB_PATH;
    const timers = { setTimeout: o.setTimeout || setTimeout, clearTimeout: o.clearTimeout || clearTimeout };
    const say = (line) => {
        try {
            log.info(line);
        } catch (e) {
            /* never thrown out */
        }
    };
    let cancelled = false;
    const run = () => {
        try {
            fs.stat(file, (err, st) => {
                if (cancelled) {
                    return;
                }
                if (err || !st || !st.isFile()) {
                    say(`media probe: no interface database at ${file}${err ? ` (${err.code || err.message})` : ''}`);
                    return;
                }
                if (st.size > PROBE_MAX_BYTES) {
                    say(`media probe: the interface database is too large (${st.size} bytes)`);
                    return;
                }
                fs.readFile(file, 'utf8', (err2, text) => {
                    if (cancelled) {
                        return;
                    }
                    if (err2) {
                        say(`media probe: the interface database unreadable (${err2.code || err2.message})`);
                        return;
                    }
                    probeLines(text).forEach(say);
                });
            });
        } catch (e) {
            say(`media probe failed: ${e && e.message}`);
        }
    };
    const t = timers.setTimeout(run, o.delayMs === undefined ? PROBE_DELAY_MS : o.delayMs);
    if (t && typeof t.unref === 'function') {
        t.unref();     /* never keeps the process up */
    }
    return () => {
        cancelled = true;
        timers.clearTimeout(t);
    };
}

module.exports = { startMediaProbe, probeLines, describe, DB_PATH, PROBE_DELAY_MS, MEDIA_NAME, ART_MEMBER, MAX_INTERFACES, MAX_ART_INTERFACES, LINE_MAX };
