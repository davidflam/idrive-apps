// SPDX-License-Identifier: GPL-3.0-or-later
'use strict';

/* Exercise the app's actual slow tick. Only the clock, vehicle inputs and
 * disk are simulated. Count every filesystem call, not just final files. */
const assert = require('assert');
const { VehicleData, SIGNALS } = require('../src/vehicle_data.js');
const { BatteryPower } = require('../src/battery_power.js');
const { RESUME_MS } = require('../src/drive_state.js');

const dir = '/oap_12345/data', file = dir + '/drive_state.json';
const speed = SIGNALS.find((s) => s.reading === 'speed'), gear = SIGNALS.find((s) => s.reading === 'gear');
const battery = SIGNALS.find((s) => s.reading === 'battery');
const start = 1700000000000;
const close = (x, y) => assert.ok(Math.abs(x - y) < 1e-6, x + ' != ' + y);

function rig(files = {}, epoch = start) {
    const r = { reads: 0, writes: [], bytes: 0, renames: 0, warnings: [], elapsed: 0, epoch };
    const fs = {
        readFileSync(f) {
            r.reads++;
            if (!(f in files)) throw Object.assign(new Error('missing'), { code: 'ENOENT' });
            return files[f];
        },
        writeFile(f, text, opts, cb) {
            r.writes.push(r.elapsed);
            assert.strictEqual(f, file + '.tmp');
            r.bytes += Buffer.byteLength(text);
            files[f] = text;
            if (r.stall) r.finish = cb;
            else cb(r.full ? new Error('full') : null);
        },
        rename(a, b, cb) {
            r.renames++;
            if (r.fail) return cb(new Error('rename'));
            files[b] = files[a];
            delete files[a];
            cb(null);
        }
    };
    const now = () => r.epoch + r.elapsed;
    r.b = new BatteryPower({ now });
    const v = r.v = new VehicleData({ fs, dataDir: dir, now, elapsed: () => r.elapsed, batteryPower: r.b,
        log: { info() {}, warn: (msg) => r.warnings.push(msg) } });
    r.step = (ms, stage = 'D', kmh = stage === 'P' ? 0 : 60) => {
        r.elapsed = ms;
        if (stage) v._put(gear, { statusActualStageDrive: stage });
        if (kmh !== null) v._put(speed, { speedVehicleCentreOfGravity: kmh * 64 });
        v.poll(false);
    };
    r.soc = (u) => v._put(battery, { energyDischargeHighVoltageStoragePresentDynamic: u,
        energyDischargeHighVoltageStorageMaximalDynamic: 12470 });
    return r;
}

const files = {};
files[dir + '/range.json'] = '{"used":20,"km":100}';
files[dir + '/power_fit.json'] = '{"a":1.6,"b":1}';
const run = rig(files);
run.soc(6235);
run.b.restoreDraw(2.35);
run.step(0);
assert.strictEqual(run.v.reading('range').value, 250);
assert.strictEqual(run.v._fit.kw(50), 80);
assert.strictEqual(run.writes.length, 0, 'migration waits for the next save');
for (let t = 500; t <= 3600000; t += 500) {
    if (t === 300000) run.soc(6120);
    run.step(t);
}
assert.deepStrictEqual(run.writes, [600000, 1200000, 1800000, 2400000, 3000000, 3600000]);
assert.strictEqual(run.reads, 3);
assert.strictEqual(run.renames, 6);
assert.ok(run.bytes < 6 * 512);
assert.ok(!files[file + '.tmp']);
assert.strictEqual(files[dir + '/range.json'], '{"used":20,"km":100}');
const saved = JSON.parse(files[file]);
assert.strictEqual(saved.version, 1);
close(saved.trip.km, 60);
assert.strictEqual(saved.draw, 2.35);
assert.strictEqual(saved.trip.back, null);
console.log('one hour, 7201 ticks:', run.writes.length, 'writes,', run.bytes, 'bytes,', run.reads, 'startup reads');

const resume = rig({ [file]: files[file] }, saved.at + 10000);
assert.strictEqual(resume.reads, 1);
assert.strictEqual(resume.b.draw, 2.35);
assert.strictEqual(resume.b.kw(), null);
assert.strictEqual(resume.v._fit.kw(50), 80);
resume.soc(6000);
resume.step(0, null, 60);
resume.step(500);
close(resume.v.reading('tripKm').value, 60);
close(resume.v._batteryTrip.used, saved.trip.used);
close(resume.v._batteryTrip.km, saved.trip.batteryKm);
assert.strictEqual(resume.v.reading('consumption').value, run.v.reading('consumption').value);
resume.step(1000);
close(resume.v.reading('tripKm').value, 60 + 1 / 120);
assert.strictEqual(resume.writes.length, 0);
assert.strictEqual(resume.reads, 1);

const late = rig({ [file]: files[file] }, saved.at);
late.step(0, 'D', null);
late.step(6000);
assert.strictEqual(late.v.reading('tripKm').value, 0, 'no resume after a long wait for signals');

for (const [age, parked, first] of [[-1, false, 'D'], [RESUME_MS + 1, false, 'D'], [5, true, 'D'], [5, false, 'P']]) {
    const r = rig({ [file]: JSON.stringify({ ...saved, parked }) }, saved.at + age);
    r.step(0, first);
    assert.strictEqual(r.v.reading('tripKm').value, 0);
    assert.strictEqual(r.b.draw, 2.35);
}
const rolling = rig({ [file]: JSON.stringify({ ...saved, trip: { km: 10, back: 1.2, used: 2, batteryKm: 8 } }) }, saved.at);
rolling.step(0);
rolling.step(1000);
rolling.soc(6000);
rolling.step(2000);
close(rolling.v._batteryTrip.km, 8);
close(rolling.v.reading('recovered').value, 1.2);

const park = rig();
const idle = rig();
for (let t = 0; t <= 3600000; t += 500) idle.step(t, 'P');
assert.deepStrictEqual(idle.writes, [], 'no files when parked all the time');
assert.strictEqual(idle.reads, 3);
for (let t = 0; t < 300000; t += 500) park.step(t);
park.step(300000, 'P');
park.step(301000, 'D');
assert.strictEqual(park.writes.length, 0);
for (let t = 302000; t <= 900000; t += 500) park.step(t, 'P');
assert.deepStrictEqual(park.writes, [304000], 'one stable P, then idle');
const busy = rig();
for (let t = 0; t <= 3600000; t += 500) {
    if (t === 10000) busy.epoch += 86400000;
    busy.step(t, t % 10000 < 5000 ? 'D' : 'P');
}
assert.ok(busy.writes.length <= 12 && busy.writes.length > 0);
busy.writes.forEach((t, i) => assert.ok(t - (busy.writes[i - 1] || 0) >= 300000));
console.log('one hour, 360 D/P cycles:', busy.writes.length, 'writes');

const disk = { [file]: files[file] };
const r = rig(disk, saved.at);
r.stall = true;
for (let t = 0; t <= 1200000; t += 500) r.step(t);
assert.strictEqual(r.writes.length, 1, 'only one in flight');
r.fail = true;
r.finish(null);
assert.strictEqual(disk[file], files[file], 'failed rename kept the last complete file');
r.stall = false;
r.full = true;
for (let t = 1200500; t < 1500500; t += 500) r.step(t, 'P');
assert.strictEqual(r.writes.length, 2);
assert.strictEqual(r.renames, 1);
assert.strictEqual(r.warnings.length, 1);
assert.strictEqual(disk[file], files[file]);
r.full = r.fail = false;
r.step(1503000, 'P');
assert.strictEqual(JSON.parse(disk[file]).parked, true);
const future = rig({ [file]: '{"version":2}' });
future.step(0);
future.step(1000);
future.step(600000);
assert.strictEqual(future.writes.length, 0);
for (const bad of ['{', JSON.stringify({ ...saved, draw: 51, fit: { a: 200, b: 2 }, trip: { ...saved.trip, km: -1 } })]) {
    const invalid = rig({ [file]: bad }, saved.at);
    invalid.step(0);
    assert.strictEqual(invalid.v.reading('tripKm').value, 0);
    assert.strictEqual(invalid.b.savedDraw(), null);
    assert.strictEqual(invalid.v._fit.kw(30), null);
}
console.log('ok   drive state: migration, restart, parking, write limits, errors and format versions');
