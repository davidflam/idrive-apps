// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
'use strict';
/**
 * media_probe: the media interfaces of an interface database logged with
 * their instances, fields (r/w/s), broadcasts and methods, a base
 * interface's members included; then others with a member speaking of the
 * album's picture; the rest left out; long lines in parts; a
 * missing, unreadable, too large or broken database said in one line;
 * nothing thrown; nothing read before the delay, nor once cancelled.
 *
 *   node tools/test_media_probe.js
 */
const assert = require('assert');
const fs = require('fs');
const os = require('os');
const path = require('path');
const { startMediaProbe, probeLines, LINE_MAX, MAX_INTERFACES } = require('../src/media_probe.js');

const MS = 'de.bmw.infotainment.hmi.hmimediastate.HmiMediaState';
const DB = {
    version: 1,
    interfaces: {
        'de.bmw.infotainment.media.Base': { fields: { source: { getter: { id: 9 } } } },
        [MS]: { serviceId: 1, extends: 'de.bmw.infotainment.media.Base',
            fields: { playerMetadata: { getter: { id: 1 }, notifier: { id: 32769 } }, coverArt: { getter: { id: 4 } }, volume: { setter: { id: 5 } } },
            methods: { next: { methodId: 2 } }, events: { trackChanged: {} } },
        'de.bmw.infotainment.KombiIF': { fields: { statusShowTimeDate: { getter: { id: 1 } } } },
        'de.bmw.infotainment.hmi.Resources': { methods: { getCoverImage: {} } },
        'de.bmw.infotainment.hmi.Derived': { extends: 'de.bmw.infotainment.hmi.Resources' }
    },
    instanceIDs: { [MS]: { HMI_CID: 1, HMI_FoMo_Left: 2 } }
};

let passed = 0;
function test(name, fn) {
    fn();
    passed++;
    console.log(`ok ${name}`);
}

test('media interfaces described, others left out', () => {
    const lines = probeLines(JSON.stringify(DB));
    assert.strictEqual(lines[0], 'media probe: 2 of 5 interfaces speak of media; 2 more have a member speaking of a picture');
    assert.strictEqual(lines.length, 5);
    assert.strictEqual(lines[3], 'media probe: de.bmw.infotainment.hmi.Derived extends de.bmw.infotainment.hmi.Resources instances - fields - broadcasts - methods getCoverImage');
    assert.strictEqual(lines[4], 'media probe: de.bmw.infotainment.hmi.Resources instances - fields - broadcasts - methods getCoverImage');
    const ms = lines.find((l) => l.includes(MS));
    assert.strictEqual(ms, `media probe: ${MS} extends de.bmw.infotainment.media.Base instances HMI_CID=1,HMI_FoMo_Left=2 ` +
        'fields source(r),playerMetadata(rs),coverArt(r),volume(w) broadcasts trackChanged methods next');
    assert.ok(lines.some((l) => l === 'media probe: de.bmw.infotainment.media.Base instances - fields source(r) broadcasts - methods -'));
    assert.ok(!lines.some((l) => l.includes('KombiIF')));
});

test('long lines in parts, at most so many interfaces', () => {
    const fields = {};
    for (let i = 0; i < 200; i++) fields['someLongFieldName' + i] = { getter: {} };
    const ifs = {};
    for (let i = 0; i < MAX_INTERFACES + 5; i++) ifs['de.bmw.media.M' + String(i).padStart(3, '0')] = i === 0 ? { fields } : {};
    const lines = probeLines(JSON.stringify({ interfaces: ifs }));
    assert.ok(lines[0].includes(`, the first ${MAX_INTERFACES} logged;`));
    assert.ok(lines.every((l) => l.length <= LINE_MAX), 'a line too long');
    assert.ok(lines[1].startsWith('media probe [1/'));
    assert.strictEqual(lines.filter((l) => /^media probe: de\.bmw\.media\.M/.test(l)).length, MAX_INTERFACES - 1);
});

test('a broken database said in one line', () => {
    assert.deepStrictEqual(probeLines('{'), ['media probe: the interface database is not JSON']);
    assert.deepStrictEqual(probeLines('[]'), ['media probe: the interface database has no interfaces']);
    assert.deepStrictEqual(probeLines(JSON.stringify({ interfaces: { [MS]: { extends: 'x.Missing' } } })).length, 2);
});

function run(file, opts) {
    return new Promise((resolve) => {
        const lines = [];
        let pending = null;
        const cancel = startMediaProbe(Object.assign({ path: file, log: { info: (l) => lines.push(l) },
            setTimeout: (fn) => { pending = fn; return 1; }, clearTimeout: () => { pending = null; } }, opts));
        assert.strictEqual(lines.length, 0, 'read before the delay');
        resolve({ lines, fire: () => pending && pending(), cancel });
    });
}

(async () => {
    const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'probe-'));
    const good = path.join(dir, 'db.json');
    fs.writeFileSync(good, JSON.stringify(DB));
    const wait = () => new Promise((r) => setTimeout(r, 100));

    let r = await run(good);
    r.fire();
    await wait();
    assert.strictEqual(r.lines.length, 5);
    console.log('ok the database read after the delay');
    passed++;

    r = await run(good);
    r.cancel();
    r.fire();
    await wait();
    assert.deepStrictEqual(r.lines, []);
    console.log('ok nothing once cancelled');
    passed++;

    r = await run(path.join(dir, 'none.json'));
    r.fire();
    await wait();
    assert.deepStrictEqual(r.lines, [`media probe: no interface database at ${path.join(dir, 'none.json')} (ENOENT)`]);
    console.log('ok a missing database said');
    passed++;

    r = await run(good, { fs: { stat: () => { throw new Error('boom'); } } });
    r.fire();
    assert.deepStrictEqual(r.lines, ['media probe failed: boom']);
    console.log('ok nothing thrown');
    passed++;

    r = await run(good, { log: { info: () => { throw new Error('log'); } } });
    r.fire();
    await wait();
    console.log('ok a failing log never throws');
    passed++;

    fs.rmSync(dir, { recursive: true, force: true });
    console.log(`${passed} passed`);
})().catch((e) => {
    console.error(e);
    process.exit(1);
});
