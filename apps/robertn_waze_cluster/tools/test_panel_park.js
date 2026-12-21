// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
'use strict';

const assert = require('assert');
const data = require('../src/vehicle_data.js');

let wall = 100000, elapsed = 50000;
const timers = { setTimeout() { return 1; }, clearTimeout() {}, setInterval() { return 2; }, clearInterval() {} };
const vehicle = new data.VehicleData({ now: () => wall, elapsed: () => elapsed, someip: {},
    setTimeout: timers.setTimeout, clearTimeout: timers.clearTimeout,
    setInterval: timers.setInterval, clearInterval: timers.clearInterval });
const speed = data.SIGNALS.find((s) => s.reading === 'speed');
const primary = data.SIGNALS.find((s) => s.field === 'statusGearboxDrive');
const fallback = data.SIGNALS.find((s) => s.field === 'DataPowerTrain2');

function raw(stage, gear) {
    return { statusActualStageDrive: stage, statusActualGearDrive: gear,
        statusTargetStageDrive: stage, qualifierStatusActualStageDrive: 1 };
}

assert.strictEqual(primary.read, true, 'the primary gearbox getter is read where available');
assert.strictEqual(primary.pollMs, data.SPEED_READ_MS, 'the direct P confirmation is refreshed with speed');
assert.strictEqual(data.gearboxPark(raw('P', 'N_OR_P')), true);
assert.strictEqual(data.gearboxPark(raw('N', 'N_OR_P')), false);
assert.strictEqual(data.gearboxPark(raw('P', 'R')), false, 'both actual fields must agree');
assert.strictEqual(data.gearboxPark(Object.assign(raw('P', 'N_OR_P'), { statusTargetStageDrive: 'R' })), false,
    'a shift out of P is rejected before the actual stage changes');
assert.strictEqual(data.gearboxPark(Object.assign(raw('P', 'N_OR_P'), { qualifierStatusActualStageDrive: 'SIGNAL_UNGUELTIG' })), null,
    'an invalid qualifier is unknown');
assert.strictEqual(data.gearboxPark({ statusActualStageDrive: 'P' }), null, 'an incomplete signal is unknown');

for (const qualifier of [0, 2, undefined]) {
    assert.strictEqual(data.gearboxPark(Object.assign(raw('P', 'N_OR_P'), { qualifierStatusActualStageDrive: qualifier })),
        null, 'only the observed valid qualifier may authorize a test');
}

vehicle.start();
vehicle._put(speed, { speedVehicleCentreOfGravity: 0 });
assert.strictEqual(vehicle.parkedForPanelTest(), false, 'speed zero without direct P is insufficient');
vehicle._put(fallback, { statusGearSelectionDrive: 'P' });
assert.strictEqual(vehicle.parkedForPanelTest(), false, 'fallback gearbox never authorizes the test');
vehicle._put(primary, raw('P', 'N_OR_P'));
assert.strictEqual(vehicle.parkedForPanelTest(), true, 'fresh zero and direct P authorize the test');

let losses = 0;
vehicle.on('parkLost', () => losses++);
vehicle._put(primary, Object.assign(raw('P', 'N_OR_P'), { statusTargetStageDrive: 'D' }));
assert.strictEqual(losses, 1, 'a target change cancels a test even while actual gear remains P');
vehicle._put(primary, raw('P', 'N_OR_P'));

elapsed += data.PANEL_PARK_FRESH_MS;
vehicle._put(speed, { speedVehicleCentreOfGravity: 0 });
assert.strictEqual(vehicle.parkedForPanelTest(), true, 'the freshness limit is inclusive');
elapsed++;
assert.strictEqual(vehicle.parkedForPanelTest(), false, 'stale P is rejected');
vehicle._put(primary, raw('P', 'N_OR_P'));
vehicle._put(speed, { speedVehicleCentreOfGravity: 1 });
assert.strictEqual(vehicle.parkedForPanelTest(), false, 'any nonzero speed stops authorization');
assert.strictEqual(losses, 2, 'a speed change cancels immediately');
vehicle._put(speed, { speedVehicleCentreOfGravity: 0 });
vehicle._put(primary, raw('N', 'N_OR_P'));
assert.strictEqual(vehicle.parkedForPanelTest(), false, 'N at zero is not parked');
vehicle._put(primary, raw('P', 'N_OR_P'));
vehicle._put(speed, { speedVehicleCentreOfGravity: 65535 });
assert.strictEqual(vehicle.parkedForPanelTest(), false, 'invalid speed is rejected');

vehicle._put(speed, { speedVehicleCentreOfGravity: 0 });
vehicle._put(primary, raw('P', 'N_OR_P'));
vehicle.stop();
assert.strictEqual(vehicle.parkedForPanelTest(), false, 'stop invalidates the confirmation');
vehicle.start();
assert.strictEqual(vehicle.parkedForPanelTest(), false, 'a previous generation cannot authorize a test');
vehicle._put(primary, raw('P', 'N_OR_P'));
assert.strictEqual(vehicle.parkedForPanelTest(), false, 'a new P needs a new speed after restart');

vehicle._put(speed, { speedVehicleCentreOfGravity: 0 });
vehicle._put(primary, raw('P', 'N_OR_P'));
elapsed += data.SPEED_FRESH_MS + 1;
assert.strictEqual(vehicle.parkedForPanelTest(), false, 'stale speed is rejected even while P remains fresh');

console.log('panel parked gate: direct P, fresh zero, generation, stale and invalid regression passed');
