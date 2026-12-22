// SPDX-License-Identifier: GPL-3.0-or-later
'use strict';

const assert = require('assert');
const { VehicleData } = require('../src/vehicle_data.js');
const { LineSocket, WazeClusterControl } = require('../src/waze_cluster_control.js');

async function run() {
    const fields = {}, subscriptions = [], rows = [];
    let now = 14000, mono = 2000, notes = 0;
    const render = new LineSocket({});
    const control = { render };
    render._socket = { writableLength: 0, write(line) {
        const msg = JSON.parse(line);
        assert.strictEqual(msg.cmd, 'acc');
        assert.ok(Buffer.byteLength(line) < 4096 && msg.text.length <= 1800);
        assert.ok(/^[ -~]+$/.test(msg.text));
        rows.push(JSON.parse(msg.text));
    } };
    const someip = { buildTypedProxy(iface, instance) {
        const proxy = { init() {}, waitUntilAvailable() {} };
        const add = (field) => {
            const name = field + instance;
            proxy[field] = {
                subscribe(fn) { fields[name] = fn; return name; },
                unsubscribe(id) { subscriptions.push(id); }
            };
        };
        if (iface === 'de.bmw.dass.HMIControlAD') add('desiredDisplayedVelocity');
        if (iface.endsWith('.FASuS')) {
            add('displayDriverAssistenceSystemLongitudinalGuidance');
            add('displayDrivingAssistentSystemsMode');
        }
        if (iface.endsWith('.Vehicle2')) add('statusCarSpeed2');
        if (iface.endsWith('.TrafficSignDisplayControl')) add('displayDriverAssistanceLongitudinal');
        return proxy;
    } };
    const car = new VehicleData({ someip, now: () => now, elapsed: () => mono,
        note() { if (notes++ >= 30) throw new Error('general log full'); },
        sendAcc: (text) => WazeClusterControl.prototype.sendAcc.call(control, text) });
    car.start();
    await new Promise((resolve) => setImmediate(resolve));
    assert.strictEqual(rows.length, 0);
    assert.strictEqual(car.reading('acc'), null);
    render.link = 'up';
    car.poll(false);
    assert.deepStrictEqual(rows.filter((r) => r.event === 'subscribed').map((r) => r.source).sort(),
        ['desired1', 'desired2', 'guidance', 'longitudinal', 'mode']);
    assert.ok(rows.some((r) => r.source === 'xad' && r.event === 'unavailable'));
    mono += 500;
    fields.statusCarSpeed21({ speedVehicleCentreOfGravity: 3200 });
    car.poll(false);
    assert.ok(rows.some((r) => r.source === 'speed' && r.raw === 50));
    fields.desiredDisplayedVelocity1({ value: 70 });
    fields.desiredDisplayedVelocity2(88);
    fields.displayDriverAssistanceLongitudinal1({ value: { label: 'ação', n: 3200 } });
    const last = () => rows[rows.length - 1];
    assert.strictEqual(last().raw.value.label, 'ação');
    assert.strictEqual(last().hex['value.n'], '0xc80');
    assert.strictEqual(rows.find((r) => r.source === 'desired2' && !r.event).raw, 88);
    assert.strictEqual(rows.find((r) => r.source === 'desired1' && !r.event).raw.value, 70);
    const guidance = fields.displayDriverAssistenceSystemLongitudinalGuidance1;
    const on = { displayXCC: 40, activeFunctionDriverAssistenceSystemLDM: 'XCC_AKTIV',
        displayRequestSpeed: 11, valueRequestSpeed: 1538 };
    notes = 30;
    for (let i = 0; i < 200; i++) {
        mono += 10;
        guidance(Object.assign({}, on, { valueRequestSpeed: 1538 + i }));
    }
    const active = rows.filter((r) => r.source === 'guidance' && !r.event);
    assert.strictEqual(active.length, 200);
    assert.strictEqual(active[0].hex.valueRequestSpeed, '0x602');
    assert.strictEqual(last().raw.valueRequestSpeed, 1737);
    assert.strictEqual(last().speed, 50);
    assert.strictEqual(last().age, 2000);
    assert.deepStrictEqual(car.reading('acc').value, { state: 'on', speed: null });
    const n = rows.length;
    guidance(Object.assign({}, on, { valueRequestSpeed: 1737, aliveCounter: 1 }));
    assert.strictEqual(rows.length, n);
    now = 5000;
    mono += 1100;
    guidance(on);
    assert.strictEqual(last().speed, null);
    assert.strictEqual(last().age, 3100);
    assert.strictEqual(last().t, now);
    assert.strictEqual(last().mono, mono);
    fields.desiredDisplayedVelocity1({ valueRequestSpeed: 123, padding: 'x'.repeat(2100) });
    assert.strictEqual(last().event, 'oversize');
    assert.strictEqual(last().raw.valueRequestSpeed, 123);
    render._socket.writableLength = 16000;
    const seq = last().seq;
    for (let i = 0; i < 160; i++) fields.desiredDisplayedVelocity1(i);
    assert.strictEqual(last().seq, seq);
    render._socket.writableLength = 0;
    for (let i = 0; i < 20; i++) car.poll(false);
    const pending = rows.filter((r) => r.seq > seq && r.source === 'desired1');
    assert.strictEqual(pending.length, 128);
    assert.strictEqual(pending[0].seq, seq + 33);
    assert.strictEqual(pending[127].raw, 159);
    car.stop();
    const stopped = rows.length;
    guidance(on);
    assert.strictEqual(rows.length, stopped);
    assert.ok(subscriptions.includes('desiredDisplayedVelocity2'));
    console.log('ACC trace: subscriptions, 200 raw changes, clock, stale speed, bounded queue, stop passed');
}

/* without a recorder: its own signals are not asked for, the icon's is */
async function off() {
    const asked = [];
    const someip = { buildTypedProxy: (iface, instance) => ({ init() {}, waitUntilAvailable() {},
        displayDriverAssistenceSystemLongitudinalGuidance: { subscribe() { asked.push('guidance'); } },
        displayDrivingAssistentSystemsMode: { subscribe() { asked.push('mode'); } },
        statusDisplaySpeed: { subscribe() { asked.push('xad'); } },
        displayDriverAssistanceLongitudinal: { subscribe() { asked.push('longitudinal'); } },
        desiredDisplayedVelocity: { subscribe() { asked.push('desired' + instance); } } }) };
    const car = new VehicleData({ someip, sendAcc: null });
    car.start();
    await new Promise((resolve) => setImmediate(resolve));
    car.stop();
    assert.deepStrictEqual(asked, ['guidance']);
    console.log('ACC trace off: only the icon\'s own signal is subscribed to');
}

run().then(off).catch((e) => { console.error(e); process.exitCode = 1; });
