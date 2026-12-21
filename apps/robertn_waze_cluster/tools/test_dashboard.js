// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
'use strict';
/**
 * The readouts over the map on the whole cluster: src/vehicle_data.js and
 * src/dashboard.js.
 *
 *   node tools/test_dashboard.js [cluster-render's build/host/host_service]
 *
 * The car's values decoded, no value and out of range read as none; the
 * readings from a fake oap-sdk, a service the car does not have tried
 * again, a field it lacks given up, the speed read again on a timer, and
 * nothing after stop. The dashboard against tools/fakes.js's render and a
 * fake cluster-render: nothing drawn or sent while the map is not on the
 * panel; drawn, and the render told "dash" live 1 only once the map shows,
 * every readout layer is shown and the speed is fresh; a stale speed, the
 * map not shown, a layer not shown, a failure, the map back on its slot or
 * the app stopping each tell live 0 once and nothing after; the render's
 * socket kept while the page is hidden. With host_service (cluster-render
 * on the host, fake display), the real font and text layers drawn on the
 * panel and shown, the heartbeat going.
 */
const assert = require('assert');
const EventEmitter = require('events');
const fs = require('fs');
const vd = require('../src/vehicle_data.js');
const { nerdText, NERD_W, accShown, ACC_Y, ACC_ICON_W, ACC_ICON_H, ACC_ICON_FS, ACC_ON, LABEL, MODE, MODE_COLORS, odometerText, ODO_MID, ODO_LABEL_Y, ODO_LABEL_H, SONG_TIME_H, SONG_TIME_Y, SONG_TIME_W, SONG_BAR, SONG_RIGHT, SONG_LINE, songTime, songProgressLayout, SONG, SONG_COVER, SONG_COVER_R, SONG_TOP_Y, SONG_BOTTOM_Y, SONG_ONE_Y, SONG_TEXT_H, SONG_TITLE_X, SONG_ROOM, songLayout, songWidth, Dashboard, ITEMS, BOXES, LEFT, RIGHT, BAND, RANGE_BAR, CONS_UNIT, rangeLevel, POWER_BAR, POWER_BAR_H, POWER_BAR_X0, POWER_BAR_X1, POWER_BAR_MID, POWER_BAR_ZERO, powerLevel, BIG_CHARS, speedText, gearText, temperatureText, rangeText, batteryText, clockText, powerText, powerRegen, powerKw, consumptionText, decimalMark, POWER_DRIVE_KW, POWER_REGEN_KW, stageOf, REGEN } =
    require('../src/dashboard.js');
const { glyphs, interGlyphs, CHARS } = require('../src/dash_font.js');
const { Font } = require('../src/cluster_render_text.js');
const { WazeClusterControl } = require('../src/waze_cluster_control.js');
const { FakeRender, FakePatch } = require('./fakes.js');

const RSOCK = `/tmp/woc-dr-${process.pid}.sock`;
const PSOCK = `/tmp/woc-dp-${process.pid}.sock`;

function sleep(ms) {
    return new Promise((resolve) => setTimeout(resolve, ms));
}
function until(what, check, ms) {
    const deadline = Date.now() + (ms || 1500);
    return new Promise((resolve, reject) => {
        const poll = () => {
            if (check()) resolve();
            else if (Date.now() > deadline) reject(new Error(`timed out waiting for ${what}`));
            else setTimeout(poll, 10);
        };
        poll();
    });
}

const tests = [];
function test(name, fn) {
    tests.push({ name, fn });
}

/* ---- decoding ---- */
test('range bar: under the range and the charge, under the digits\' foot, inside the band; filled as far as the charge', () => {
    const range = ITEMS.find((i) => i.key === 'range').rect;
    const batt = ITEMS.find((i) => i.key === 'battery').rect;
    const cons = ITEMS.find((i) => i.key === 'consumption').rect;
    const foot = range.y + range.h * 1.74 / 2;
    assert.strictEqual(RANGE_BAR.x, range.x, 'from the range\'s start');
    assert.ok(RANGE_BAR.x + RANGE_BAR.w >= batt.x + 87 && RANGE_BAR.x + RANGE_BAR.w < cons.x, 'to the charge\'s end');
    assert.ok(RANGE_BAR.y >= foot + 4 && RANGE_BAR.y + RANGE_BAR.h <= 714, 'under the digits, above the panel\'s edge');
    assert.strictEqual(rangeLevel({ value: 87 }), 0.87);
    assert.strictEqual(rangeLevel({ value: 0 }), 0);
    assert.strictEqual(rangeLevel({ value: 100 }), 1);
    assert.strictEqual(rangeLevel(null), -1);
    assert.strictEqual(rangeLevel({ value: 140 }), -1);
    assert.strictEqual(rangeLevel({ value: '87' }), -1);
});

test('power bar: level in the right box above the cluster\'s black area, the power above it and its scale under it; on the eDrive app\'s scale, -50 to 100 kW', () => {
    const at = (k) => ITEMS.find((i) => i.key === k).rect;
    const box = RIGHT;
    const kombi = require('../src/theme_effects.js').IX3_MASK;
    /* the bar 12 px in from its layer's ends, centred across it */
    assert.deepStrictEqual({ x0: POWER_BAR.x + 12, x1: POWER_BAR.x + POWER_BAR.w - 12, mid: POWER_BAR.y + POWER_BAR.h / 2 },
        { x0: 1416, x1: 1702, mid: 238 }, 'as drawn: x 1416-1702, its middle at y 238');
    assert.strictEqual(POWER_BAR_X0 - box.x, box.x + box.w - POWER_BAR_X1, 'as far in from each side');
    assert.strictEqual(POWER_BAR_ZERO, Math.round(1416 + 286 / 3), '0 a third of the way');
    assert.ok(POWER_BAR.y >= box.y + 26 && POWER_BAR.x >= box.x && POWER_BAR.x + POWER_BAR.w <= box.x + box.w, 'inside the box');
    assert.ok(POWER_BAR.y + POWER_BAR.h <= kombi.y - 30, 'above the cluster\'s black area');
    const p = at('power');
    assert.strictEqual(p.x + p.w / 2, box.x + box.w / 2, 'the power centred in the box');
    assert.ok(p.y + p.h * 0.9 <= POWER_BAR_MID - POWER_BAR_H / 2 - 4, 'the power above the bar');
    ['powerMin', 'powerZero', 'powerMax'].forEach((k) => {
        assert.ok(at(k).y >= POWER_BAR_MID + 15 && at(k).y + at(k).h <= kombi.y - 8, `${k} under the bar, above the black area`);
    });
    assert.strictEqual(at('powerZero').x + at('powerZero').w / 2, POWER_BAR_ZERO, '0 under the bar\'s 0');
    assert.strictEqual(at('powerMin').x, POWER_BAR_X0 - 6, '-50 at its left');
    assert.strictEqual(at('powerMax').x + at('powerMax').w, POWER_BAR_X1 + 6, '100 at its right');
    /* P R N D B centred in the box under the black area */
    const st = ['P', 'R', 'N', 'D', 'B'].map((c) => at('stage' + c));
    assert.strictEqual(st[0].x - box.x, box.x + box.w - (st[4].x + st[4].w), 'the stages centred');
    assert.ok(st.every((r) => r.y >= kombi.y + kombi.h + 8), 'the stages below the black area');
    assert.strictEqual(powerLevel(0), 0.333);
    assert.strictEqual(powerLevel(-50), 0);
    assert.strictEqual(powerLevel(-90), 0, 'clamped');
    assert.strictEqual(powerLevel(100), 1);
    assert.strictEqual(powerLevel(210), 1, 'clamped');
    assert.strictEqual(powerLevel(25), 0.5);
    assert.strictEqual(powerLevel(null), -1);
});

test('speed: expire on elapsed time even if the wall clock goes back, then recover', () => {
    let wall = 100000, elapsed = 100;
    const v = new vd.VehicleData({ now: () => wall, elapsed: () => elapsed });
    const signal = vd.SIGNALS.find((s) => s.reading === 'speed');
    const label = () => ITEMS.find((i) => i.key === 'speed').text(v);
    v._put(signal, { speedVehicleCentreOfGravity: 5120 });
    wall -= 60000;
    elapsed += 3000;
    assert.strictEqual(label(), '80');
    elapsed++;
    assert.strictEqual(v.fresh('speed', 3000), false);
    assert.strictEqual(label(), '--');
    v._put(signal, { speedVehicleCentreOfGravity: 3200 });
    assert.strictEqual(label(), '50');
    elapsed--;
    assert.strictEqual(label(), '--');
});

test('speed: raw x 0.015625; 65535, negative and non-numbers none', () => {
    assert.strictEqual(vd.speedOf({ speedVehicleCentreOfGravity: 6400 }), 100);
    assert.strictEqual(vd.speedOf({ speedVehicleCentreOfGravity: 0 }), 0);
    assert.strictEqual(vd.speedOf({ speedVehicleCentreOfGravity: 65535 }), null);
    assert.strictEqual(vd.speedOf({ speedVehicleCentreOfGravity: -1 }), null);
    assert.strictEqual(vd.speedOf({ speedVehicleCentreOfGravity: '12' }), null);
    assert.strictEqual(vd.speedOf(null), null);
    assert.strictEqual(vd.speedOf(undefined), null);
});

test('gear: stage and gear, by number and by name', () => {
    assert.strictEqual(vd.gearboxText({ statusActualStageDrive: 1, statusActualGearDrive: 2 }), 'P');
    assert.strictEqual(vd.gearboxText({ statusActualStageDrive: 'R', statusActualGearDrive: 1 }), 'R');
    assert.strictEqual(vd.gearboxText({ statusActualStageDrive: 3 }), 'N');
    assert.strictEqual(vd.gearboxText({ statusActualStageDrive: 4, statusActualGearDrive: 5 }), 'D3');
    assert.strictEqual(vd.gearboxText({ statusActualStageDrive: 'D', statusActualGearDrive: 'G8' }), 'D8');
    assert.strictEqual(vd.gearboxText({ statusActualStageDrive: 'B' }), 'B', 'B by its name');
    assert.strictEqual(vd.gearboxText({ statusActualStageDrive: 4, statusActualGearDrive: 2 }), 'D');
    assert.strictEqual(vd.gearboxText({ statusActualGearDrive: 1 }), 'R');
    assert.strictEqual(vd.gearboxText({ statusActualGearDrive: 6 }), 'D4');
    assert.strictEqual(vd.gearboxText({ statusActualGearDrive: 2 }), null, 'N or P alone: not told apart');
    assert.strictEqual(vd.gearboxText({ statusActualStageDrive: 9, statusActualGearDrive: 99 }), null);
    assert.strictEqual(vd.gearboxText({}), null);
    assert.strictEqual(vd.gearboxText(null), null);
    assert.strictEqual(vd.gearboxText('x'), null);
    assert.strictEqual(vd.gearboxText({ statusActualStageDrive: 'toString' }), null, 'no prototype names');
});

test('gear from DataPowerTrain2: N 1, R 2, P 3, NP none, 5..13 D1..D9, names too', () => {
    const t = (x) => vd.selectionText({ statusGearSelectionDrive: x });
    assert.deepStrictEqual([1, 2, 3, 4, 5, 13, 14, 0].map(t), ['N', 'R', 'P', null, 'D1', 'D9', null, null]);
    assert.deepStrictEqual(['N', 'R', 'P', 'NP', '_1', '_9', '7', 'x'].map(t), ['N', 'R', 'P', null, 'D1', 'D9', 'D7', null]);
    assert.strictEqual(vd.selectionText(null), null);
});

test('outside temperature: raw x 0.5 - 40; 255 none', () => {
    assert.strictEqual(vd.temperatureOf({ temperatureExterior: 120 }), 20);
    assert.strictEqual(vd.temperatureOf({ temperatureExterior: 0 }), -40);
    assert.strictEqual(vd.temperatureOf({ temperatureExterior: 75 }), -2.5);
    assert.strictEqual(vd.temperatureOf({ temperatureExterior: 255 }), null);
    assert.strictEqual(vd.temperatureOf({}), null);
});

test('range: km 0..4094; 4095 and beyond none', () => {
    assert.strictEqual(vd.rangeOf({ range: 412 }), 412);
    assert.strictEqual(vd.rangeOf({ range: 0 }), 0);
    assert.strictEqual(vd.rangeOf({ range: 4094 }), 4094);
    assert.strictEqual(vd.rangeOf({ range: 4095 }), null);
    assert.strictEqual(vd.rangeOf({ range: -3 }), null);
    assert.strictEqual(vd.rangeOf({ range: NaN }), null);
});

test('the readouts\' texts: a value, or -- with no value', () => {
    assert.strictEqual(speedText({ value: 99.6 }), '100');
    assert.strictEqual(speedText(null), '--');
    assert.strictEqual(gearText({ value: 'D3' }), 'D3');
    assert.strictEqual(gearText(null), '-');
    assert.strictEqual(temperatureText({ value: -2.5 }), '-2 °C');
    assert.strictEqual(temperatureText({ value: 21.5 }), '22 °C');
    assert.strictEqual(temperatureText(null), '-- °C');
    assert.strictEqual(rangeText({ value: 412 }), '412 km');
    assert.strictEqual(rangeText(null), '-- km');
    assert.strictEqual(rangeText({ value: 999.4 }), '999 km');
    assert.strictEqual(rangeText({ value: 4094 }), '-- km', '1000 km or more: none on an iX3');
    assert.strictEqual(batteryText({ value: 84.6 }), '85 %');
    assert.strictEqual(batteryText(null), '-- %');
    assert.deepStrictEqual(['P', 'R', 'N', 'D', 'D5', 'B'].map((g) => stageOf({ value: g })), ['P', 'R', 'N', 'D', 'D', 'B']);
    assert.strictEqual(stageOf(null), null);
});

test('battery: the 12 V one not shown; the high-voltage one not known yet, its candidates noted', () => {
    const b = vd.SIGNALS.filter((x) => x.reading === 'battery');
    assert.strictEqual(b.length, 1);
    assert.ok(b[0].field === 'highVoltageStorageInfoToExternal' && b[0].noteMs >= 30000 && b[0].logFirst, 'the candidate noted, seldom');
    assert.ok(!vd.SIGNALS.some((x) => x.field === 'statusBattery2'), 'the 12 V battery not read');
    assert.ok(vd.SIGNALS.some((x) => x.field === 'statusHighVoltageStorage' && x.reading !== 'battery' && x.noteMs >= 30000));
    assert.strictEqual(vd.hvChargeOf({ anything: 87 }), null);
});

test('battery (12 V): 0..100 %; anything else none', () => {
    assert.strictEqual(vd.batteryOf({ conditionBatteryChargingCondition: 85 }), 85);
    assert.strictEqual(vd.batteryOf({ conditionBatteryChargingCondition: 0 }), 0);
    assert.strictEqual(vd.batteryOf({ conditionBatteryChargingCondition: 101 }), null);
    assert.strictEqual(vd.batteryOf({ conditionBatteryChargingCondition: 255 }), null);
    assert.strictEqual(vd.batteryOf({}), null);
    assert.strictEqual(vd.batteryOf(null), null);
});

test('clock: the minutes the HMI\'s clock is ahead of UTC, signed; the date and time it shows', () => {
    const at = Date.UTC(2026, 11, 11, 17, 32, 10);
    const show = (h, m, s, st) => ({ statusDisplayClockTimeDate: st === undefined ? 1 : st, displayHour: h, displayMinute: m, displaySecond: s });
    assert.strictEqual(vd.clockOffsetOf(show(14, 32, 9), at), -180, 'Brasilia');
    assert.strictEqual(vd.clockOffsetOf(show(17, 32, 10), at), 0, 'UTC');
    assert.strictEqual(vd.clockOffsetOf(show(23, 2, 10), at), 330, 'India, half hours');
    assert.strictEqual(vd.clockOffsetOf(show(7, 32, 10), at), 840, 'Kiribati, +14');
    assert.strictEqual(vd.clockOffsetOf(show(5, 32, 10), at), 720, 'New Zealand, +12 (-12 shows the same time)');
    assert.strictEqual(vd.clockOffsetOf(show(6, 17, 10), at), 765, 'Chatham Islands, +12:45');
    assert.strictEqual(vd.clockOffsetOf(show(14, 31, 59), at + 20000), -180, 'a notification late or early by seconds');
    assert.strictEqual(vd.clockOffsetOf(show(14, 32, 9, 2), at), null, 'even: the HMI shows --:--');
    assert.strictEqual(vd.clockOffsetOf(show(14, 32, 9, 15), at), undefined, 'unfilled: kept');
    assert.strictEqual(vd.clockOffsetOf(show(24, 0, 0), at), null);
    assert.strictEqual(vd.clockOffsetOf(show(12, 60, 0), at), null);
    assert.strictEqual(vd.clockOffsetOf(show(14, 32, 99), at), -180, 'a bad second taken as 0');
    assert.strictEqual(vd.clockOffsetOf({}, at), null);
    assert.strictEqual(vd.clockOffsetOf(null, at), null);
    assert.deepStrictEqual(clockText({ value: -180 }, at, 'pt-BR'), { weekday: 'Sexta-feira', date: '11/12/2026', time: '14:32' });
    assert.deepStrictEqual(clockText({ value: -180 }, Date.UTC(2027, 0, 1, 2, 5), 'pt-BR'),
        { weekday: 'Quinta-feira', date: '31/12/2026', time: '23:05' });
    assert.deepStrictEqual(clockText({ value: 330 }, Date.UTC(2026, 1, 28, 20, 0)),
        { weekday: 'Sunday', date: '01/03/2026', time: '01:30' });
    assert.deepStrictEqual(clockText({ value: 0 }, Date.UTC(2028, 1, 29), 'pt'),
        { weekday: 'Terça-feira', date: '29/02/2028', time: '00:00' });
    const missing = { weekday: '', date: '--/--/----', time: '--:--' };
    assert.deepStrictEqual(clockText(null, at), missing);
    assert.deepStrictEqual(clockText({ value: -180 }, NaN), missing);
    assert.deepStrictEqual(clockText({ value: NaN }, at), missing);
});

test('power: the eDRIVE needle as one share, in kW as the iX3 gives at most, recuperation negative and green; nothing without it', () => {
    const e = (d, r) => ({ displayActualValuePowerRelativeDrivingElectric: d, displayActualValuePowerRelativeRecuperation: r });
    assert.strictEqual(vd.powerOf(e(35, 0)), 35);
    assert.strictEqual(vd.powerOf(e(0, 18)), -18);
    assert.strictEqual(vd.powerOf(e(0, 0)), 0);
    assert.strictEqual(vd.powerOf(e(5, 18)), null, 'both at once: no reading');
    assert.strictEqual(vd.powerOf(e(15, 15)), null, 'the iX3 parked: 15 and 15, no reading');
    assert.strictEqual(vd.powerOf([e(40, 0)]), 40, 'in a list');
    assert.strictEqual(vd.powerOf({ a: { b: e(7, 0) } }), 7, 'nested');
    assert.strictEqual(vd.powerOf(e(255, 0)), null, '255 no value');
    assert.strictEqual(vd.powerOf(e(10, 255)), null);
    assert.strictEqual(vd.powerOf(e(-1, 0)), null);
    assert.strictEqual(vd.powerOf(e(10)), null, 'the recuperation missing');
    assert.strictEqual(vd.powerOf({}), null);
    assert.strictEqual(vd.powerOf(null), null);
    assert.strictEqual(POWER_DRIVE_KW, 210);
    assert.strictEqual(POWER_REGEN_KW, 134);
    assert.strictEqual(powerKw({ value: 100 }), 210, 'a full needle driving: the motor\'s 210 kW');
    assert.strictEqual(powerKw({ value: -100 }), -134, 'a full needle recuperating: 134 kW');
    assert.strictEqual(powerKw({ value: 40 }), 84);
    assert.strictEqual(powerKw({ value: -30 }), -40);
    assert.strictEqual(powerKw({ value: 0 }), 0);
    assert.strictEqual(powerKw(null), null);
    assert.strictEqual(powerKw({ value: NaN }), null);
    assert.strictEqual(powerText({ value: 40 }), '84,0 kW');
    assert.strictEqual(powerText({ value: -30 }), '-40,2 kW');
    assert.strictEqual(powerText({ value: -30 }, null, '.'), '-40.2 kW', 'the decimal point in a language that writes one');
    assert.strictEqual(powerText({ value: 0 }), '0,0 kW');
    assert.strictEqual(powerText(null, { value: -0.04 }), '0,0 kW', 'no minus on a zero');
    assert.strictEqual(powerText(null), ' ', 'a car without the needle: nothing');
    assert.ok(powerRegen({ value: -18 }) && !powerRegen({ value: 35 }) && !powerRegen({ value: 0 }) && !powerRegen(null));
    const it = ITEMS.find((i) => i.key === 'power');
    const car = (value) => ({ reading: (n) => (n === 'power' && value !== null ? { value } : null) });
    assert.strictEqual(it.color(car(-18)), REGEN);
    assert.strictEqual(it.color(car(35))[1], 1);
});

test('consumption: the BC\'s trip average x 0.01 (one decimal), kWh/100 km with the language\'s decimal mark; 65535 and mpg or km/l none', () => {
    assert.strictEqual(vd.consumptionOf({ consumptionAverage1BC1: 1780, consumptionAverage2BC2: 2010 }), 17.8);
    assert.strictEqual(vd.consumptionOf({ consumptionAverage1BC1: 4093 }), 40.9, 'the iX3: 4093 for the BC\'s 40,9');
    assert.strictEqual(vd.consumptionOf({ consumptionAverage1BC1: 1786 }), 17.9);
    assert.strictEqual(vd.consumptionOf({ consumptionAverage1BC1: 0 }), null, 'an iX3 driving sends 0: none');
    assert.strictEqual(vd.consumptionOf({ consumptionAverage1BC1: 1780, statusUnitOfMeasurementConsumptionBC: 'VERBRAUCH_IN_L_S_100KM' }), 17.8);
    assert.strictEqual(vd.consumptionOf({ consumptionAverage1BC1: 1780, statusUnitOfMeasurementConsumptionBC: 1 }), 17.8);
    assert.strictEqual(vd.consumptionOf({ consumptionAverage1BC1: 1780, statusUnitOfMeasurementConsumptionBC: 'SOMETHING_NEW' }), 17.8);
    [65535, 70000, -1, 'x', null, undefined].forEach((raw) =>
        assert.strictEqual(vd.consumptionOf({ consumptionAverage1BC1: raw }), null, `raw ${raw}`));
    ['VERBRAUCH_IN_MPG_UK', 'VERBRAUCH_IN_MPG_US', 'VERBRAUCH_IN_KM_S_L', 2, 3, 4].forEach((u) =>
        assert.strictEqual(vd.consumptionOf({ consumptionAverage1BC1: 1780, statusUnitOfMeasurementConsumptionBC: u }), null, `unit ${u}`));
    assert.strictEqual(vd.consumptionOf(null), null);
    assert.strictEqual(consumptionText({ value: 17.8 }, ','), '17,8');
    assert.strictEqual(consumptionText({ value: 17.8 }, '.'), '17.8');
    assert.strictEqual(consumptionText({ value: 20 }, ','), '20,0');
    assert.strictEqual(consumptionText({ value: -3.2 }, ','), '-3,2', 'downhill');
    assert.strictEqual(consumptionText({ value: 99.96 }, ','), '--', '100 or more: none');
    assert.strictEqual(consumptionText({ value: -12 }, ','), '--', '-10 or less: none');
    assert.strictEqual(consumptionText(null, ','), '--');
    assert.strictEqual(CONS_UNIT, 'kWh/100km');
    assert.strictEqual(decimalMark('pt-BR'), ',');
    assert.strictEqual(decimalMark('de'), ',');
    assert.strictEqual(decimalMark('en'), '.');
    assert.strictEqual(decimalMark('zh-CN'), '.');
    const sig = vd.SIGNALS.find((x) => x.reading === 'consumption');
    assert.ok(sig && sig.iface === 'de.bmw.infotainment.KombiIF' && sig.field === 'statusBordcomputerAverage' && sig.noteMs > 0,
        'from the board computer, what it sends logged');
});

test('consumption: this drive\'s average from eDrive\'s power over the distance, else the BC\'s', () => {
    const t = new vd.TripEnergy();
    let now = 0;
    /* 36 km/h at 18 kW for 100 s: 1 km, 0.5 kWh */
    for (let i = 0; i <= 200; i++, now += 500)
        t.add(18, 36, now);
    assert.ok(Math.abs(t.km - 1) < 1e-9 && Math.abs(t.kwh - 0.5) < 1e-9);
    assert.strictEqual(t.average(), 50);
    /* recuperating counts against it */
    for (let i = 0; i < 20; i++, now += 500)
        t.add(-36, 36, now);
    assert.ok(Math.abs(t.kwh - 0.4) < 1e-6 && Math.abs(t.km - 1.1) < 1e-6);
    assert.strictEqual(t.average(), 36.4);
    /* a gap, or a missing reading: not counted */
    const km = t.km;
    t.add(18, 36, now + 10000);
    t.add(null, 36, now + 10500);
    t.add(18, 36, now + 11000);
    assert.strictEqual(t.km, km, 'no step over a gap or a missing reading');
    const few = new vd.TripEnergy();
    few.add(18, 36, 0);
    few.add(18, 36, 1000);
    assert.strictEqual(few.average(), null, 'under 0.5 km: none');
    /* VehicleData: poll() sums eDrive's power and the speed */
    let clock = 0;
    const v = new vd.VehicleData({ someip: fakeSomeip({}), now: () => clock,
        edrive: { poll() {}, soc: () => null, range: () => null, power: () => ({ value: 18, at: clock }) } });
    v._readings.consumption = { value: 12.3, at: 0 };
    assert.strictEqual(v.reading('consumption').value, 12.3, "the BC's until this drive has 0.5 km");
    for (let i = 0; i <= 120; i++, clock += 500) {
        v._put(vd.SIGNALS.find((s) => s.reading === 'speed'), { speedVehicleCentreOfGravity: 36 * 64 });
        v.poll(true);
    }
    assert.strictEqual(v.reading('consumption').value, 50, "this drive's from eDrive");
});

test('notes: throttle before shaping but keep decoding on every sample', () => {
    let now = 0;
    let shapes = 0;
    const notes = [];
    const v = new vd.VehicleData({ now: () => 100, elapsed: () => now, note: (line) => notes.push(line) });
    const s = { field: 'test', reading: 'temperature', noteMs: 1000,
        shape: (raw) => { shapes++; return raw; }, decode: (raw) => raw.value };
    for (; now < 1000; now += 10) v._put(s, { value: now });
    assert.strictEqual(v.reading('temperature').value, 990);
    assert.strictEqual(shapes, 1);
    assert.strictEqual(notes.length, 1);
    v._put(s, { value: now });
    assert.strictEqual(notes.length, 2);
    assert.strictEqual(shapes, 2);
});

test('selector notes preserve brief actual/target and display changes between raw notes', () => {
    let elapsed = 54;
    const notes = [];
    const v = new vd.VehicleData({ elapsed: () => elapsed, note: (line) => notes.push(line) });
    const gear = vd.SIGNALS.find((s) => s.reading === 'gear');
    const display = vd.SIGNALS.find((s) => s.reading === 'gearProgram');
    const put = (actual, target) => {
        v._put(gear, { statusActualStageDrive: actual, statusTargetStageDrive: target, alivStatusGearboxDrive: elapsed });
        elapsed += 25;
    };
    put('D', 'D');
    put(4, 4);
    put('N', 'P');
    put('P', 'P');
    put('P', 'P');
    for (const p of ['DUNKELSCHALTUNG', 'B_PROGRAMM', 'B_PROGRAMM', 'SIGNAL_UNGUELTIG']) {
        v._put(display, { displayProgramGearbox: p });
        elapsed += 10;
    }
    assert.deepStrictEqual(notes.filter((s) => s.startsWith('vehicle: selector ')), [
        'vehicle: selector actual=D target=D elapsed_ms=54',
        'vehicle: selector actual=N target=P elapsed_ms=104',
        'vehicle: selector actual=P target=P elapsed_ms=129',
        'vehicle: selector program=dark elapsed_ms=179',
        'vehicle: selector program=B elapsed_ms=189',
        'vehicle: selector program=unknown elapsed_ms=209'
    ]);
    assert.strictEqual(notes.filter((s) => s.includes('statusGearboxDrive')).length, 1);
    assert.strictEqual(v.reading('gear').value, 'P');
});

test('notes: a value noted again only when more than its counters changed', () => {
    assert.deepStrictEqual(vd.withoutCounters({ cRCStatusGearboxDrive: 3, alivStatusGearboxDrive: 1, statusActualStageDrive: 'D', list: [{ cRCx: 1, y: 2 }] }),
        { statusActualStageDrive: 'D', list: [{ y: 2 }] });
    const notes = [];
    let now = 0;
    const v = new vd.VehicleData({ someip: fakeSomeip({}), now: () => now, note: (l) => notes.push(l) });
    const s = vd.SIGNALS.find((x) => x.field === 'statusGearboxDrive');
    v._put(s, { cRCStatusGearboxDrive: 1, alivStatusGearboxDrive: 1, statusActualStageDrive: 'D', x: 'z'.repeat(300) });
    now += 5000;
    v._put(s, { cRCStatusGearboxDrive: 9, alivStatusGearboxDrive: 2, statusActualStageDrive: 'D', x: 'z'.repeat(300) });
    assert.strictEqual(notes.length, 2, 'noted once, in two parts; the counters alone not again');
    assert.ok(/\[1\/2\]/.test(notes[0]) && notes.every((l) => l.length <= 300));
    now += 5000;
    v._put(s, { cRCStatusGearboxDrive: 4, alivStatusGearboxDrive: 3, statusActualStageDrive: 'B', x: 'z'.repeat(300) });
    assert.strictEqual(notes.length, 4, 'a change noted');
});

test('package/manifest.json declares every car field the app reads (the head unit blocks the rest, silently)', () => {
    const path = require('path');
    const man = JSON.parse(fs.readFileSync(path.join(__dirname, '..', 'package', 'manifest.json'), 'utf8'));
    const missing = [];
    vd.SIGNALS.forEach((sg) => {
        const p = man.proxies && man.proxies[sg.iface];
        if (p === '*') return;
        const ok = p && (p.instances || []).map(String).includes(String(sg.instance)) &&
            p.attributes && Object.prototype.hasOwnProperty.call(p.attributes, sg.field);
        if (!ok) { missing.push(sg.iface + '/' + sg.instance + ' ' + sg.field); return; }
        /* the Store refuses a manifest asking more than the unit has: read only what is read */
        const perm = String(p.attributes[sg.field]);
        if (perm !== '*' && perm.includes('s') !== true) missing.push(sg.field + ': not subscribed');
        if (perm !== '*' && perm.includes('r') !== !!sg.read) missing.push(sg.field + ': "r" ' + (sg.read ? 'missing' : 'asked, never read'));
    });
    assert.deepStrictEqual(missing, []);
});

test('songVisual: Hebrew right to left, Latin and digits among it left to right; a line without Hebrew as it came', () => {
    const { songVisual } = require('../src/dashboard.js');
    const rev = (t) => Array.from(t).reverse().join('');
    assert.strictEqual(songVisual('Hello (world)'), 'Hello (world)');
    assert.strictEqual(songVisual('\u05e9\u05d9\u05e8 \u05dc\u05d0\u05d4\u05d1\u05d4'), rev('\u05e9\u05d9\u05e8 \u05dc\u05d0\u05d4\u05d1\u05d4'));
    assert.strictEqual(songVisual('\u05e9\u05d9\u05e8 (Live)'), '(Live) ' + rev('\u05e9\u05d9\u05e8'), 'brackets mirrored, the Latin word kept');
    assert.strictEqual(songVisual('\u05de\u05e1\u05e4\u05e8 2024'), '2024 ' + rev('\u05de\u05e1\u05e4\u05e8'), 'digits left to right');
    assert.strictEqual(songVisual('Static & Ben El - \u05d8\u05d5\u05d3\u05d5'), 'Static & Ben El - ' + rev('\u05d8\u05d5\u05d3\u05d5'), 'a Latin line keeps its order');
    assert.strictEqual(songVisual('\u05d0\u05d1\u05d2\u2026'), '\u2026\u05d2\u05d1\u05d0', 'the cut at the line\'s end, on the left');
    assert.strictEqual(songVisual(''), '');
});

test('songLayout: a Hebrew song shows (the font has its letters), cut in reading order, shown right to left', () => {
    const { songLayout } = require('../src/dashboard.js');
    const font = require('../src/dash_font_inter.js').TEXT.glyphs.map((g) => g.char);
    for (let c = 0x5d0; c <= 0x5ea; c++) assert.ok(font.includes(String.fromCharCode(c)), 'the font has U+0' + c.toString(16));
    const l = songLayout({ value: '\u05ea\u05dc \u05d0\u05d1\u05d9\u05d1\n\u05e2\u05d5\u05de\u05e8 \u05d0\u05d3\u05dd\n\u05e2\u05d5\u05de\u05e8 \u05d0\u05d3\u05dd\n' });
    assert.strictEqual(l.bottom, '\u05d1\u05d9\u05d1\u05d0 \u05dc\u05ea');
    assert.strictEqual(l.top, '\u05dd\u05d3\u05d0 \u05e8\u05de\u05d5\u05e2');
    const long = songLayout({ value: '\u05e9'.repeat(80) + '\n' });
    assert.ok(long.bottom.startsWith('\u2026') && long.bottom.length < 80, 'cut, the "..." on the left');
    assert.strictEqual(songLayout({ value: '\u05e9\u05b8\u05c1\u05dc\u05d5\u05b9\u05dd\n' }).bottom, '\u05dd\u05d5\u05dc\u05e9', 'vowel points left out');
});

test('mgu-app.json lists every module the app requires (the head unit builds only those)', () => {
    const path = require('path');
    const root = path.join(__dirname, '..');
    const app = JSON.parse(fs.readFileSync(path.join(root, 'mgu-app.json'), 'utf8'));
    const listed = new Set(app.modules.concat(app.onDemand || []).map((m) => path.basename(m)));
    app.modules.forEach((m) => {
        const src = fs.readFileSync(path.join(root, m), 'utf8');
        const re = /require\(\s*'\.\/([^']+)'\s*\)/g;
        let x;
        while ((x = re.exec(src)))
            assert.ok(listed.has(x[1]), `${m} requires ./${x[1]}, not in mgu-app.json's modules`);
    });
    fs.readdirSync(path.join(root, 'src')).filter((f) => f.endsWith('.js')).forEach((f) =>
        assert.ok(listed.has(f), `src/${f} not in mgu-app.json's modules`));
});

test('the layout: one box round the cluster\'s own black area, the band at the bottom, nothing overlapping, all inside the panel', () => {
    const inside = (r) => r.x >= 0 && r.y >= 0 && r.x + r.w <= 1920 && r.y + r.h <= 720;
    const over = (a, b) => a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h;
    const within = (a, b) => a.x >= b.x && a.y >= b.y && a.x + a.w <= b.x + b.w && a.y + a.h <= b.y + b.h;
    assert.deepStrictEqual(BOXES, [LEFT, RIGHT], 'two boxes');
    const box = RIGHT;
    assert.ok(BOXES.concat([BAND]).every(inside));
    assert.ok(BOXES.every((b) => !over(b, BAND)) && !over(LEFT, RIGHT));
    assert.ok(LEFT.y === RIGHT.y && LEFT.h === RIGHT.h && LEFT.w === RIGHT.w, 'as high and as wide');
    assert.strictEqual(LEFT.x, 1920 - (RIGHT.x + RIGHT.w), 'as far in from the panel\'s sides');
    /* clear of the bezel's top left corner (nothing seen above y 97 at x 117, y 66 at x 280) */
    assert.ok(LEFT.x >= 150 && LEFT.y >= 112, 'clear of the bezel');
    const at = (k) => ITEMS.find((i) => i.key === k).rect;
    const stages = ['stageP', 'stageR', 'stageN', 'stageD', 'stageB'];
    assert.ok(['speed', 'speedUnit'].every((k) => within(at(k), LEFT)), 'the speed in the left box');
    assert.ok(['power', 'powerMin', 'powerZero', 'powerMax'].concat(stages).every((k) => within(at(k), box)), 'the power and stages in the right box');
    assert.deepStrictEqual(stages.map((k) => at(k).x), stages.map((k) => at(k).x).slice().sort((a, b) => a - b), 'P R N D B, in that order');
    /* the cluster's own black area inside the box, the speed and km/h above
     * it, the stages and the power below it (a big glyph's ink is within
     * 15-105 of its 120 px line, a small one's within 5-42 of 48: scaled) */
    const kombi = require('../src/theme_effects.js').IX3_MASK;
    const inkTop = (k) => at(k).y + (ITEMS.find((i) => i.key === k).font === 'big' ? 15 : 5 * at(k).h / 48);
    const inkEnd = (k) => at(k).y + (ITEMS.find((i) => i.key === k).font === 'big' ? 105 : 42 * at(k).h / 48);
    assert.ok(within(kombi, box), "the iX3 cluster's own black area inside the box");
    assert.ok(['speed', 'speedUnit'].every((k) => at(k).x + at(k).w <= kombi.x), 'the speed and km/h left of it');
    assert.ok(stages.every((k) => inkTop(k) >= kombi.y + kombi.h + 8), 'the stages below it');
    assert.ok(inkEnd('speed') <= inkTop('speedUnit'), 'km/h under the speed');
    assert.ok(['temperature', 'range', 'battery', 'consumption', 'date', 'clock'].every((k) => within(at(k), BAND)), 'the rest in the band');
    /* on the left, left of the seat-belt light the iX3's cluster shows at
     * the bottom (from about x 590): the range, its bar, the charge, the
     * consumption; the date and time right of the cluster's own gear (P,
     * about x 1360-1445) */
    assert.ok(at('range').x + at('range').w <= at('battery').x && at('battery').x + at('battery').w <= at('consumption').x &&
        at('consumption').x + at('consumption').w < at('consumptionUnit').x, 'the range, the charge, the consumption and its unit');
    assert.ok(at('consumptionUnit').x + at('consumptionUnit').w <= 588, 'all left of the seat-belt light');
    /* the unit on the number's foot (the digits CAP_SHARE 0.74 of the line, centred) */
    const footAt = (k) => at(k).y + at(k).h * 1.74 / 2;
    assert.ok(Math.abs(footAt('consumptionUnit') - footAt('consumption')) <= 0.6, 'the unit on the number\'s line');
    assert.ok(at('consumptionUnit').h < at('consumption').h, 'the unit smaller');
    assert.ok(at('clock').x >= 1445 + 12, 'the date and time right of the cluster\'s P');
    for (let i = 0; i < ITEMS.length; i++)
        for (let j = i + 1; j < ITEMS.length; j++)
            /* the speed's line and km/h's: their ink apart (above) */
            assert.ok(!over(ITEMS[i].rect, ITEMS[j].rect) || [ITEMS[i].key, ITEMS[j].key].sort().join() === 'speed,speedUnit',
                `${ITEMS[i].key} and ${ITEMS[j].key} apart`);
    assert.ok(at('speed').h >= 2 * at('temperature').h, 'the speed large');
    /* the range and the charge on the left, the temperature on the right */
    assert.ok(at('range').x < at('battery').x && at('consumption').x + at('consumption').w < 960, 'the range, then the charge, on the left');
    assert.ok(at('temperature').x > 960, 'the temperature on the right');
    assert.ok(at('clock').x > at('range').x + at('range').w && at('clock').x + at('clock').w < at('temperature').x,
        'the date and time left of the temperature');
    const item = (k) => ITEMS.find((i) => i.key === k);
    assert.strictEqual(item('battery').align, 'left');
    assert.strictEqual(item('range').align, 'left');
    assert.strictEqual(item('consumption').align, 'right', 'the number against its unit');
    assert.strictEqual(item('consumptionUnit').align, 'left');
    assert.strictEqual(item('temperature').align, 'right');
    assert.strictEqual(item('clock').align, 'right');
    /* the widest text each can show fits its rect, in the font the panel shows */
    const small = {};
    interGlyphs('SMALL').glyphs.forEach((g) => { small[g.char] = g; });
    const big = {};
    interGlyphs('BIG').glyphs.forEach((g) => { big[g.char] = g; });
    /* at the line height the font was drawn at (60 and 120 px); drawn at h, scaled */
    const drawn = (k, t) => {
        const it = item(k);
        const f = it.font === 'big' ? big : small, line = it.font === 'big' ? 120 : 60;
        return Array.from(t).reduce((w, c) => w + f[c].advance, 0) * at(k).h / line;
    };
    [['battery', batteryText({ value: 100 })], ['range', rangeText({ value: 999 })],
        ['temperature', temperatureText({ value: -40 })], ['power', powerText({ value: -254 })], ['power', powerText({ value: 254 })],
        ['date', '31/12/2026'], ['date', '--/--/----'], ['clock', '23:59'], ['clock', '--:--'],
        ['consumption', consumptionText({ value: 99.9 }, ',')], ['consumption', consumptionText({ value: -9.9 }, ',')], ['consumption', consumptionText(null, '.')],
        ['consumptionUnit', CONS_UNIT],
        ['speed', speedText({ value: 250 })], ['speed', speedText(null)], ['speedUnit', 'km/h']].forEach(([k, t]) =>
        assert.ok(drawn(k, t) <= at(k).w - (at(k).y < BAND.y ? 16 : 0), `${k}: ${t} fits (in a box, with a margin)`));
    assert.ok(at('battery').x - (at('range').x + drawn('range', rangeText({ value: 999 }))) >= 12, 'the range and the charge apart');
    assert.ok(at('consumption').x + at('consumption').w - drawn('consumption', consumptionText({ value: 99.9 }, ',')) -
        (at('battery').x + drawn('battery', batteryText({ value: 100 }))) >= 16, 'the charge and the consumption apart');
    assert.ok(at('consumption').x - (at('battery').x + drawn('battery', batteryText({ value: 100 }))) >= 16, 'the charge and the consumption apart');
    const tempLeft = at('temperature').x + at('temperature').w - drawn('temperature', temperatureText({ value: -40 }));
    assert.ok(tempLeft - (at('clock').x + at('clock').w) >= 20, 'the date and time and the temperature apart');
    const glyphCount = (t) => Array.from(t).length;
    assert.ok(glyphCount(consumptionText({ value: -9.9 }, ',')) <= (item('consumption').maxGlyphs || 16), 'the consumption: its glyphs held');
    ['battery', 'range', 'consumption', 'date', 'clock', 'temperature'].forEach((k) => assert.ok(at(k).h <= 40, `${k}: as small as the cluster's own texts`));
});

test('the font has every character a readout can show', () => {
    const texts = [temperatureText({ value: -40 }), rangeText({ value: 4094 }), batteryText({ value: 100 }), batteryText(null),
        '31/12/2026 23:59', '--/--/---- --:--', '0123456789',
        powerText({ value: 254 }), powerText({ value: -254 }), powerText(null),
        consumptionText({ value: 17.8 }, ','), consumptionText({ value: 17.8 }, '.'), consumptionText(null, ','),
        'km/h', 'P', 'R', 'N', 'D'];
    texts.forEach((t) => Array.from(t).forEach((c) => assert.ok(CHARS.indexOf(c) >= 0, `font lacks ${c}`)));
    /* the large font: the speed and the gear */
    [speedText({ value: 188 }), speedText(null), 'P', 'R', 'N', 'D9', '-'].forEach((t) =>
        Array.from(t).forEach((c) => assert.ok(BIG_CHARS.indexOf(c) >= 0, `the large font lacks ${c}`)));
    /* Inter, the fonts the panel shows: every character, each glyph its pictures */
    const big = interGlyphs('BIG'), small = interGlyphs('SMALL');
    assert.strictEqual(big.line, 120);
    assert.strictEqual(small.line, 60);
    assert.deepStrictEqual(big.glyphs.map((x) => x.char).sort(), Array.from(BIG_CHARS).sort(), 'the large font: its characters');
    texts.forEach((t) => Array.from(t).forEach((c) => assert.ok(small.glyphs.some((x) => x.char === c), `Inter lacks ${c}`)));
    [big, small].forEach((f) => {
        assert.ok(f.glyphs.every((x) => x.pixels.length === x.w * x.h && x.h <= f.line && x.advance > 0), 'every glyph its own size');
        assert.ok(f.glyphs.filter((x) => x.char !== ' ').every((x) => x.pixels.some((p) => p > 200)), 'every glyph has ink');
    });
    assert.ok(Font.fromGlyphs(big.line, big.glyphs) && Font.fromGlyphs(small.line, small.glyphs), 'the fonts made');
    /* the stroked fallback */
    const g = glyphs(60);
    assert.ok(g.every((x) => x.h === 60 && x.pixels.length === x.w * x.h), 'every stroked glyph its own size');
    assert.ok(g.find((x) => x.char === ' ').pixels.every((p) => p === 0), 'the space none');
});

/* ---- VehicleData from a fake oap-sdk ---- */
function fakeSomeip(services) {
    const built = [];
    return {
        built,
        buildTypedProxy(iface, instance) {
            built.push(iface + '/' + instance);
            const s = services[iface];
            if (!s) return Promise.reject(new Error('no such interface'));
            if (s.fail && s.fail-- > 0) return Promise.reject(new Error('not yet'));
            const proxy = { init: () => Promise.resolve(), waitUntilAvailable: () => Promise.resolve() };
            Object.keys(s.fields || {}).forEach((f) => {
                const field = s.fields[f];
                proxy[f] = {
                    subscribe(cb) { field.cb = cb; return Promise.resolve(); },
                    getValue() { field.reads = (field.reads || 0) + 1; return field.value === undefined ? Promise.reject(new Error('no value')) : Promise.resolve(field.value); }
                };
            });
            return Promise.resolve(proxy);
        }
    };
}
function fakeTimers() {
    const t = { timeouts: [], intervals: [] };
    t.setTimeout = (fn, ms) => { const h = { fn, ms }; t.timeouts.push(h); return h; };
    t.clearTimeout = (h) => { t.timeouts = t.timeouts.filter((x) => x !== h); };
    t.setInterval = (fn, ms) => { const h = { fn, ms }; t.intervals.push(h); return h; };
    t.clearInterval = (h) => { t.intervals = t.intervals.filter((x) => x !== h); };
    return t;
}

test('VehicleData: readings from the car, none for no value; a missing service tried again, a missing field given up', async () => {
    let now = 1000;
    const speed = { value: { speedVehicleCentreOfGravity: 3200 } };
    const gearbox = {}, gearDisplay = {}, temp = {}, range = { value: { range: 500 } };
    const battery = { value: { actualValueVoltageHighVoltageStorage: 3871, x: 'y'.repeat(400) } };
    /* now 1000 ms is 00:00:01 UTC; the cluster shows 21:00 the day before: 3 h behind */
    const power = { value: [{ displayActualValuePowerRelativeDrivingElectric: 12, displayActualValuePowerRelativeRecuperation: 0 }] };
    /* LSC has no getter on the unit: its value comes only as a notification */
    const lsc = {};
    const infos = [];
    const notes = [];
    const clock = { value: { statusDisplayClockTimeDate: 1, displayHour: 21, displayMinute: 0, displaySecond: 1 } };
    const odo = { value: { mileageSupreme: 24318420, qualifierMileageSupreme: "EVENT_DATA_AVAILABLE" } };
    const services = {
        'de.bmw.infotainment.vehicle.Vehicle2': { fields: { statusCarSpeed2: speed } },
        'de.bmw.infrastructure.VehicleInformation': { fields: { statusGearboxDrive: gearbox } },   /* no DataPowerTrain2 */
        'de.bmw.infrastructure.EnvironmentalInformation': { fail: 1, fields: { ExteriorTemperature: temp } },
        'de.bmw.infotainment.KombiIF': { fields: { statusRangeTankStatus: range, statusShowTimeDate: clock } },
        'de.bmw.infotainment.lsc.LSCDataSink': { fields: { statusHighVoltageStorage: lsc } },
        'de.bmw.infotainment.drivingexcitement.Efficiencytainment2': { fields: { statusPowerRelativHybrid: power } },
        [vd.MEDIA_STATE]: { fields: { playerMetadata: {}, mainMenuMetadata: {}, coverArt: {} } },
        [vd.MEDIA_PLAYER]: { fields: { currentItemMetadata: {} } },
        [vd.FES]: { fields: { statusFESDisplay: {}, statusFESDriveDynamics: {}, statusFESDriveStrategy: {}, statusFESVehicleDynamicSwitchHMI: {} } },
        [vd.EFFICIENCY]: { fields: { statusDrivingBehavior: {}, statusECOState1: {} } },
        [vd.FASUS]: { fields: { displayDriverAssistenceSystemLongitudinalGuidance: {}, displayDrivingAssistentSystemsMode: {} } },
        'de.bmw.dass.HMIControlAD': { fields: { desiredDisplayedVelocity: {} } },
        [vd.XAD_SPEED]: { fields: { statusDisplaySpeed: {} } },
        [vd.TRAFFIC_SIGNS]: { fields: { displayDriverAssistanceLongitudinal: {} } },
        [vd.MILEAGE_SUPREME]: { fields: { mileageSupreme: odo } },
        [vd.SECURE_MILEAGE]: { fields: { mileage: {} } },
        'de.bmw.infotainment.misc.MDrive': { fields: { dataDisplayGearbox: gearDisplay } }
    };
    const t = fakeTimers();
    const warns = [];
    const v = new vd.VehicleData({ someip: fakeSomeip(services), now: () => now, log: { info: (m) => infos.push(m), warn: (m) => warns.push(m) }, note: (l) => notes.push(l),
        setTimeout: t.setTimeout, clearTimeout: t.clearTimeout, setInterval: t.setInterval, clearInterval: t.clearInterval });
    let changes = 0;
    v.on('change', () => changes++);
    v.start();
    await until('speed read', () => v.reading('speed'));
    await until('range read', () => v.reading('range'));
    assert.strictEqual(v.reading('speed').value, 50);
    assert.strictEqual(v.reading('range').value, 500);
    await until('LSC subscribed', () => lsc.cb);
    assert.ok(!lsc.reads, 'LSC never read');
    lsc.cb(battery.value);
    await until('HV storage noted', () => notes.some((l) => /^vehicle: statusHighVoltageStorage \[3\/3\]/.test(l)));
    const hv = notes.filter((l) => /^vehicle: statusHighVoltageStorage /.test(l));
    assert.ok(hv.length === 3 && hv.every((l) => l.length <= 300) && /^vehicle: statusHighVoltageStorage \[1\/3\] \{"actualValueVoltageHighVoltageStorage":3871/.test(hv[0]) &&
        / speed (50|--)$/.test(hv[2]), 'a long value noted in parts, each within a log line');
    assert.ok(infos.some((m) => /statusHighVoltageStorage first sent: \{"actualValueVoltageHighVoltageStorage":3871,"x":"y{400}"\}/.test(m)), 'logged whole first');
    assert.strictEqual(v.reading('battery'), null, 'no battery charge shown');
    await until('odometer read', () => v.reading('odometer'));
    assert.strictEqual(v.reading('odometer').value, 24318, 'the odometer from MileageSupreme');
    assert.ok(notes.some((l) => /^vehicle: mileageSupreme \{"mileageSupreme":24318420,/.test(l)), 'the odometer noted');
    for (let i = notes.length - 1; i >= 0; i--)
        if (/^vehicle: (statusHighVoltageStorage|mileage)/.test(notes[i]))
            notes.splice(i, 1);
    await until('power read', () => v.reading('power'));
    assert.strictEqual(v.reading('power').value, 12);
    power.cb([{ displayActualValuePowerRelativeDrivingElectric: 0, displayActualValuePowerRelativeRecuperation: 30 }]);
    assert.strictEqual(v.reading('power').value, -30, 'recuperating');
    assert.strictEqual(infos.filter((m) => /statusPowerRelativHybrid first sent: \[\{"displayActualValuePowerRelativeDrivingElectric":12/.test(m)).length, 1,
        'the first value logged as sent, once');
    assert.strictEqual(notes.filter((l) => /^vehicle: statusPowerRelativHybrid \[\{"displayActualValuePowerRelativeDrivingElectric":12.*speed (50|--)$/.test(l)).length, 1,
        'what the car sent noted for the render\'s log, with the speed');
    assert.strictEqual(notes.length, 1, 'a change within NOTE_MS not noted');
    await until('clock read', () => v.reading('clock'));
    assert.strictEqual(v.reading('clock').value, -180);
    assert.strictEqual(v.now(), now);
    clock.cb({ statusDisplayClockTimeDate: 15 });
    assert.strictEqual(v.reading('clock').value, -180, 'unfilled: the clock kept');
    clock.cb({ statusDisplayClockTimeDate: 2, displayHour: 21, displayMinute: 0 });
    assert.strictEqual(v.reading('clock'), null, 'the HMI showing --:--: none');
    clock.cb({ statusDisplayClockTimeDate: 1, displayHour: 21, displayMinute: 0, displaySecond: 1 });
    assert.strictEqual(v.reading('gear'), null);
    assert.strictEqual(v.reading('temperature'), null);
    assert.ok(v.fresh('speed', 3000));
    now += 3001;
    assert.ok(!v.fresh('speed', 3000), 'stale after 3 s');
    power.cb([{ displayActualValuePowerRelativeDrivingElectric: 0, displayActualValuePowerRelativeRecuperation: 30 }]);
    assert.strictEqual(notes.length, 2, 'noted again after NOTE_MS');
    now += 3001;
    power.cb([{ displayActualValuePowerRelativeDrivingElectric: 0, displayActualValuePowerRelativeRecuperation: 30 }]);
    assert.strictEqual(notes.length, 2, 'the same again: not noted');
    /* the speed's re-read every 2 s */
    const poll = t.intervals.find((x) => x.ms === vd.SPEED_READ_MS);
    assert.ok(poll, 'the speed is read again');
    speed.value = { speedVehicleCentreOfGravity: 65535 };
    poll.fn();
    await until('speed gone', () => v.reading('speed') === null);
    speed.value = { speedVehicleCentreOfGravity: 0 };
    poll.fn();
    await until('standing still', () => v.reading('speed') && v.reading('speed').value === 0);
    /* notifications */
    gearbox.cb({ statusActualStageDrive: 4, statusActualGearDrive: 4 });
    assert.strictEqual(v.reading('gear').value, 'D2');
    /* B: the gearbox says D, the cluster's gear display names B (an iX3) */
    await until('gear display subscribed', () => gearDisplay.cb);
    gearDisplay.cb({ displayProgramGearbox: 'B_PROGRAMM', displayDriveLogicGearbox: 'SIGNAL_UNGUELTIG' });
    assert.strictEqual(v.reading('gear').value, 'B', 'B for D while the display names B');
    gearbox.cb({ statusActualStageDrive: 'R', statusActualGearDrive: 'R' });
    assert.strictEqual(v.reading('gear').value, 'R', 'B only in D');
    gearbox.cb({ statusActualStageDrive: 'D', statusActualGearDrive: 'G1' });
    assert.strictEqual(v.reading('gear').value, 'B');
    gearDisplay.cb({ displayProgramGearbox: 'DUNKELSCHALTUNG', displayDriveLogicGearbox: 'SIGNAL_UNGUELTIG' });
    assert.strictEqual(v.reading('gear').value, 'D1', 'back to D');
    gearbox.cb({ garbage: true });
    assert.strictEqual(v.reading('gear'), null);
    /* the temperature's service failed once: tried again */
    await until('retry planned', () => t.timeouts.length === 1);
    assert.ok(warns.some((w) => /ExteriorTemperature unavailable: not yet/.test(w)));
    assert.ok(warns.some((w) => /DataPowerTrain2 unavailable: no field/.test(w)), 'a missing field logged');
    const retry = t.timeouts.shift();
    retry.fn();
    await until('temperature subscribed', () => temp.cb);
    temp.cb({ temperatureExterior: 130 });
    assert.strictEqual(v.reading('temperature').value, 25);
    assert.strictEqual(t.timeouts.length, 0, 'a missing field is not tried again');
    assert.ok(changes > 0);
    v.stop();
    assert.strictEqual(t.intervals.length, 0, 'stop ends the re-reads');
    temp.cb({ temperatureExterior: 0 });
    assert.strictEqual(v.reading('temperature').value, 25, 'nothing taken after stop');
});

test('VehicleData: the song from HmiMediaState\'s lines, the title from the phone\'s player while the artist matches; the cover noted in short', async () => {
    /* as an iX3 sent it with Tidal on CarPlay (its log, 2026-12-11) */
    const hmiValue = { sink: 'FRONT', menuEntry: '0', trackId: '0', uiType: 'TWO_LINES', firstLineText: 'Alek Human', firstLineType: 'ARTIST',
        secondLineText: 'BLACK MAMBA', secondLineType: 'ALBUM', threeRowText: '' };
    const song = { value: hmiValue };
    const cover = { value: { sink: 'FRONT', menuEntry: '0', trackId: '0', coverArt: Array(5000).fill(255), coverArtId: '7', totalSize: 20000, offset: 0 } };
    const player = {};
    const infos = [], notes = [];
    const t = fakeTimers();
    const sip = fakeSomeip({ [vd.MEDIA_STATE]: { fields: { playerMetadata: song, mainMenuMetadata: {}, coverArt: cover } },
        [vd.MEDIA_PLAYER]: { fields: { currentItemMetadata: player } } });
    let clock = 1000;
    const v = new vd.VehicleData({ someip: sip, now: () => clock, log: { info: (m) => infos.push(m), warn() {} }, note: (l) => notes.push(l),
        setTimeout: t.setTimeout, clearTimeout: t.clearTimeout, setInterval: t.setInterval, clearInterval: t.clearInterval });
    v.start();
    await until('song read', () => v.reading('song'));
    assert.strictEqual(v.reading('song').value, 'Alek Human\nBLACK MAMBA\nAlek Human', 'the HMI\'s two lines without a title');
    ['HMI_CID'].forEach((i) => assert.ok(sip.built.indexOf(vd.MEDIA_STATE + '/' + i) >= 0));
    ['CarPlayMedia', 'AndroidAutoProjected'].forEach((i) => assert.ok(sip.built.indexOf(vd.MEDIA_PLAYER + '/' + i) >= 0, i));
    assert.ok(sip.built.every((b) => !/FoMo/.test(b)), 'not the rear screens\'');
    /* (the fake's two instances share one field: the last subscribed gets it) */
    await until('player subscribed', () => player.cb);
    player.cb({ title: 'Black Mamba', artist: 'Alek Human', album: 'BLACK MAMBA' });
    assert.strictEqual(v.reading('song').value, 'Black Mamba\nAlek Human\nAlek Human\n', 'the phone\'s title with the same artist');
    song.cb(Object.assign({}, hmiValue, { firstLineText: 'Radio Eldorado', firstLineType: 'STATION', secondLineText: '', secondLineType: '' }));
    assert.strictEqual(v.reading('song').value, 'Radio Eldorado\n\n', 'another source: the HMI\'s');
    song.cb(Object.assign({}, hmiValue, { firstLineText: '', secondLineText: '' }));
    assert.strictEqual(v.reading('song').value, 'Black Mamba\nAlek Human\nAlek Human\n', 'the HMI without text: the phone\'s');
    await until('cover noted', () => notes.some((l) => /^vehicle: coverArt@HMI_CID /.test(l)));
    const c = notes.find((l) => /^vehicle: coverArt@HMI_CID /.test(l));
    assert.ok(c.length <= 300 && c.indexOf('"coverArt":"<5000 numbers 255,255') > 0 && c.indexOf('"totalSize":20000') > 0, c);
    assert.ok(notes.some((l) => /^vehicle: playerMetadata@HMI_CID \{"sink":"FRONT"/.test(l)), notes.join('\n'));
    assert.ok(notes.some((l) => /^vehicle: currentItemMetadata@(CarPlayMedia|AndroidAutoProjected) \{"title":"Black Mamba"/.test(l)), notes.join('\n'));
    assert.strictEqual(v.reading('cover'), null);
    /* CarPlay's, as an iX3 sent it (its log, 2026-12-11): the title, the
     * cover's file; then a cover alone, kept with the names before it */
    const dir = '/tmp/mediaramdisk_hu/covers/';
    song.cb(Object.assign({}, hmiValue, { firstLineText: 'Alphaville', secondLineText: 'Strange Attractor' }));
    player.cb([{ key: 'ARTIST', value: { stringValue: 'Alphaville' } }, { key: 'ALBUM', value: { stringValue: 'Strange Attractor' } },
        { key: 'TITLE', value: { stringValue: 'A Handful Of Darkness' } }, { key: 'COVER_FILE', value: { stringValue: dir + 'cover_MGU_MediaEngineWifi_19.jpg' } }]);
    assert.strictEqual(v.reading('song').value, 'A Handful Of Darkness\nAlphaville\nAlphaville\n' + dir + 'cover_MGU_MediaEngineWifi_19.jpg');
    player.cb([{ key: 'COVER_FILE', value: { stringValue: dir + 'cover_MGU_MediaEngineWifi_20.jpg' } }]);
    assert.strictEqual(v.reading('song').value, 'A Handful Of Darkness\nAlphaville\nAlphaville\n' + dir + 'cover_MGU_MediaEngineWifi_20.jpg',
        'a cover alone: with the names before it');
    /* the next song: the phone's names first, the head unit's late (as on an iX3: its album a song behind) */
    clock += 1000;
    player.cb([{ key: 'ARTIST', value: { stringValue: 'Steven Roho' } }, { key: 'TITLE', value: { stringValue: 'Turn the Lights Off' } }]);
    assert.strictEqual(v.reading('song').value, 'Turn the Lights Off\nSteven Roho\nSteven Roho\n', 'the phone\'s at once');
    clock += 1000;
    song.cb(Object.assign({}, hmiValue, { firstLineText: 'Steven Roho', secondLineText: 'Strange Attractor' }));
    assert.strictEqual(v.reading('song').value, 'Turn the Lights Off\nSteven Roho\nSteven Roho\n', 'still the phone\'s');
    /* a song the phone names nothing of: the head unit's */
    clock += 1000;
    player.cb([{ key: 'COVER_FILE', value: { stringValue: dir + 'cover_MGU_MediaEngineWifi_21.jpg' } }]);
    song.cb(Object.assign({}, hmiValue, { firstLineText: 'Int\u00e9rprete desconhecido', secondLineText: 'Turn the Lights Off' }));
    assert.strictEqual(v.reading('song').value, 'Int\u00e9rprete desconhecido\nTurn the Lights Off\nInt\u00e9rprete desconhecido');
    /* the radio after the phone: the head unit's, newer */
    clock += 1000;
    player.cb([{ key: 'ARTIST', value: { stringValue: 'Azimov' } }, { key: 'TITLE', value: { stringValue: 'Deep Breath' } }]);
    clock += 1000;
    song.cb(Object.assign({}, hmiValue, { firstLineText: 'Radio Eldorado', firstLineType: 'STATION', secondLineText: '' }));
    assert.strictEqual(v.reading('song').value, 'Radio Eldorado\n\n');
    /* the next song from the steering wheel: the head unit's changes, the phone's player not following */
    clock += 1000;
    player.cb([{ key: 'ARTIST', value: { stringValue: 'Azimov' } }, { key: 'TITLE', value: { stringValue: 'Deep Breath' } }]);
    song.cb(Object.assign({}, hmiValue, { firstLineText: 'Azimov', firstLineType: 'ARTIST', secondLineText: 'Deep Breath' }));
    assert.strictEqual(v.reading('song').value, 'Deep Breath\nAzimov\nAzimov\n');
    clock += 60000;
    song.cb(Object.assign({}, hmiValue, { firstLineText: 'Azimov', firstLineType: 'ARTIST', secondLineText: 'Other Album' }));
    clock += 1000;
    assert.strictEqual(v.reading('song').value, 'Deep Breath\nAzimov\nAzimov\n', 'the phone\'s a while: it may follow');
    clock += 600;
    assert.strictEqual(v.reading('song').value, 'Azimov\nOther Album\nAzimov', 'not followed: the head unit\'s');
    /* the phone's player then sends a cover alone, long after its names: another song's, not put with them */
    player.cb([{ key: 'COVER_FILE', value: { stringValue: dir + 'cover_MGU_MediaEngineWifi_22.jpg' } }]);
    assert.strictEqual(v.reading('song').value, 'Azimov\nOther Album\nAzimov');
    v.stop();
});

test('songWithCover: the names and the cover as they came; a cover alone with the names before it; none without names', () => {
    assert.strictEqual(vd.songWithCover(null, 'T\nA\nA\n/c.jpg', ''), 'T\nA\nA\n/c.jpg');
    assert.strictEqual(vd.songWithCover('T\nA\nA\n/c.jpg', '\n\n\n/d.jpg', 'a'), 'T\nA\nA\n/d.jpg', 'the head unit still on its artist');
    assert.strictEqual(vd.songWithCover('T\nA\nA\n/c.jpg', '\n\n\n/d.jpg', 'Int\u00e9rprete desconhecido'), null, 'another song');
    assert.strictEqual(vd.songWithCover(null, '\n\n\n/d.jpg', 'A'), null);
    assert.strictEqual(vd.songWithCover('T\nA\nA\n', null, 'A'), null);
    assert.strictEqual(vd.songShown('Band\nAlbum\nBand', 'Song\nBand\nBand\n'), 'Song\nBand\nBand\n', 'the same artist: the phone\'s');
    assert.strictEqual(vd.songShown('Old\nAlbum\nOld', 'Song\nNew\nNew\n', false), 'Old\nAlbum\nOld', 'another artist, the HMI\'s newer');
    assert.strictEqual(vd.songShown('Old\nAlbum\nOld', 'Song\nNew\nNew\n', true), 'Song\nNew\nNew\n', 'the phone\'s newer: the HMI late');
    assert.strictEqual(vd.songOf([{ key: 'COVER_FILE', value: { stringValue: '/x/y.jpg' } }]), '\n\n\n/x/y.jpg');
    assert.strictEqual(vd.songOf([{ key: 'COVER_FILE', value: { stringValue: 'not a path' } }]), null);
    assert.strictEqual(vd.songOf([{ key: 'TITLE', value: { stringValue: 'T' } }, { key: 'ALBUM', value: { stringValue: 'Al' } }]), 'T\n\n\n');
});

test('CoverArt: the head unit\'s covers only, read and made a rounded square; read again for another song or a changed file; failures noted once', async () => {
    const { CoverArt, coverPath, squareOf, COVER_DIR, CHECK_MS, STALE_MS } = require('../src/cover_art.js');
    assert.strictEqual(coverPath(COVER_DIR + 'cover_MGU_MediaEngineWifi_18.jpg'), COVER_DIR + 'cover_MGU_MediaEngineWifi_18.jpg');
    ['/etc/passwd', COVER_DIR + '../x.jpg', COVER_DIR + 'a/b.jpg', COVER_DIR + 'x.png', '', null, 3].forEach((p) =>
        assert.strictEqual(coverPath(p), null, String(p)));
    /* a 4 x 2 picture: its middle 2 x 2 */
    const img = { width: 4, height: 2, data: Buffer.from([].concat(...[0, 1, 2, 3, 4, 5, 6, 7].map((i) => [i * 10, 0, 0, 255]))) };
    const sq = squareOf(img, 2, 0);
    assert.deepStrictEqual(Array.from(sq).filter((x, i) => i % 4 === 0), [10, 20, 50, 60]);
    assert.ok(Array.from(sq).filter((x, i) => i % 4 === 3).every((a) => a === 255), 'no radius: opaque');
    const round = squareOf({ width: 44, height: 44, data: Buffer.alloc(44 * 44 * 4, 255) }, 44, 8);
    assert.strictEqual(round[3], 0, 'a corner clear');
    assert.strictEqual(round[(22 * 44 + 22) * 4 + 3], 255, 'the middle opaque');
    /* reading: a fake fs */
    let now = 0, reads = 0, mtime = 1;
    const notes = [];
    const files = { [COVER_DIR + 'a.jpg']: Buffer.from('jpeg-a') };
    /* the open files: fd -> path; read gives the file as it is then */
    const fds = {};
    let nextFd = 10;
    const fsFake = {
        open: (p, flags, cb) => setImmediate(() => {
            assert.strictEqual(flags, 'r');
            if (!files[p]) return cb(Object.assign(new Error('no'), { code: 'ENOENT' }));
            fds[nextFd] = p;
            cb(null, nextFd++);
        }),
        fstat: (fd, cb) => setImmediate(() => cb(null, { mtimeMs: mtime, size: files[fds[fd]].length, isFile: () => true })),
        read: (fd, buf, off, len, pos, cb) => setImmediate(() => {
            if (pos === 0) reads++;
            const got = files[fds[fd]].copy(buf, off, pos, Math.min(files[fds[fd]].length, pos + Math.min(len, 4)));
            cb(null, got);
        }),
        close: (fd, cb) => { assert.ok(fds[fd], 'opened'); delete fds[fd]; setImmediate(cb); }
    };
    const decodes = [];
    const decode = (b, o) => { decodes.push(o); if (String(b) === 'bad') throw new Error('not a JPEG'); return { width: 2, height: 2, data: Buffer.alloc(16, 200) }; };
    const c = new CoverArt({ fs: fsFake, decode, note: (l) => notes.push(l), now: () => now });
    c.want(COVER_DIR + 'a.jpg', 'song 1');
    await until('read', () => c.current());
    assert.strictEqual(c.current().rgba.length, 68 * 68 * 4);
    assert.strictEqual(reads, 1);
    assert.ok(decodes.length === 2 && decodes[0].eighth === true && !decodes[1].eighth, 'an eighth, then whole as that was too small');
    assert.ok(notes.some((l) => /^cover: a\.jpg shown \(2x2, 6 bytes, \d+ ms, 1 slices\)$/.test(l)), notes.join('\n'));
    c.want(COVER_DIR + 'a.jpg', 'song 1');
    now += CHECK_MS;
    c.want(COVER_DIR + 'a.jpg', 'song 1');
    await new Promise((r) => setTimeout(r, 20));
    assert.strictEqual(reads, 1, 'unchanged: not read again');
    const v1 = c.current().version;
    c.want(COVER_DIR + 'a.jpg', 'song 2');
    assert.strictEqual(c.current(), null, 'another song: none until read');
    await new Promise((r) => setTimeout(r, 20));
    assert.ok(c.current() === null && reads === 1, 'the previous song\'s file, not written again: not shown yet');
    now += STALE_MS;
    c.want(COVER_DIR + 'a.jpg', 'song 2');
    await until('read again', () => c.current());
    assert.ok(c.current().version > v1 && reads === 2, 'the same file shown for another song after a while (the same album)');
    c.want(COVER_DIR + 'a.jpg', 'song 2b');
    mtime = 1.5;
    now += CHECK_MS;
    c.want(COVER_DIR + 'a.jpg', 'song 2b');
    await until('written again: read at once', () => reads === 3 && c.current());
    c.want(COVER_DIR + 'a.jpg', 'song 2');
    mtime = 2;
    now += CHECK_MS;
    c.want(COVER_DIR + 'a.jpg', 'song 2');
    await until('changed file read', () => reads === 4);
    c.want(COVER_DIR + 'missing.jpg', 'song 3');
    await until('noted', () => notes.some((l) => /missing\.jpg unreadable \(ENOENT\)/.test(l)));
    now += CHECK_MS;
    c.want(COVER_DIR + 'missing.jpg', 'song 3');
    await new Promise((r) => setTimeout(r, 20));
    assert.strictEqual(notes.filter((l) => /missing/.test(l)).length, 1, 'noted once');
    files[COVER_DIR + 'bad.jpg'] = Buffer.from('bad');
    c.want(COVER_DIR + 'bad.jpg', 'song 4');
    await until('bad noted', () => notes.some((l) => /bad\.jpg not decoded \(not a JPEG\)/.test(l)));
    assert.strictEqual(c.current(), null);
    c.want('/etc/passwd', 'song 5');
    assert.strictEqual(c.current(), null, 'not a cover\'s path: none, nothing read');
    await until('every file closed', () => Object.keys(fds).length === 0);
    /* a file that grows past MAX_BYTES after it was looked at: at most one byte more read */
    const { NOTED_MAX, SLICE_MS } = require('../src/cover_art.js');
    let grown = 0;
    const growFs = Object.assign({}, fsFake, {
        fstat: (fd, cb) => setImmediate(() => cb(null, { mtimeMs: 1, size: 10, isFile: () => true })),
        read: (fd, buf, off, len, pos, cb) => setImmediate(() => { grown = Math.max(grown, buf.length); buf.fill(1, off, off + len); cb(null, len); })
    });
    files[COVER_DIR + 'grow.jpg'] = Buffer.alloc(10);
    const notes2 = [];
    const cg = new CoverArt({ fs: growFs, decode, note: (l) => notes2.push(l), now: () => 0 });
    cg.want(COVER_DIR + 'grow.jpg', 's');
    await until('grown noted', () => notes2.length === 1);
    assert.ok(grown === 11 && cg.current() && cg.current().rgba.length === 68 * 68 * 4, 'read as far as it said, plus the byte that tells a grown file: ' + grown);
    /* the notes remembered: at most NOTED_MAX */
    for (let i = 0; i < NOTED_MAX + 50; i++) cg._say(COVER_DIR + 'n' + i + '.jpg', 'x');
    assert.strictEqual(cg._noted.size, NOTED_MAX);
    cg._say(COVER_DIR + 'n0.jpg', 'x');
    assert.strictEqual(notes2.filter((l) => / n0\.jpg x$/.test(l)).length, 2, 'the oldest forgotten, so noted again');
    /* the real decoder, a slice at a time: each slice gives the others their turn; a new song stops it */
    /* 600 x 600, one colour (ffmpeg, 2389 bytes) */
    const flat = Buffer.from('/9j/4AAQSkZJRgABAgAAAQABAAD//gAQTGF2YzYwLjMxLjEwMgD/2wBDAAg+Pkk+SVVVVVVVVWRdZGhoaGRkZGRoaGhwcHCDg4NwcHBoaHBwfHyDg4+Tj4eHg4eTk5ubm7q6srLZ2eD/////xABMAAEBAAAAAAAAAAAAAAAAAAAABQEBAQAAAAAAAAAAAAAAAAAAAAYQAQAAAAAAAAAAAAAAAAAAAAARAQAAAAAAAAAAAAAAAAAAAAD/wAARCAJYAlgDASIAAhEAAxEA/9oADAMBAAIRAxEAPwCCAu06AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA//2Q==', 'base64');
    files[COVER_DIR + 'flat.jpg'] = flat;
    let clock = 0, others = 0, auto = true;
    const immediates = [];
    const runOne = () => { others++; immediates.shift()(); };
    const cs = new CoverArt({ fs: fsFake, note: (l) => notes2.push(l), now: () => 0,
        clock: () => (clock += SLICE_MS / 2), setImmediate: (f) => { immediates.push(f); if (auto) setImmediate(runOne); } });
    cs.want(COVER_DIR + 'flat.jpg', 'f');
    await until('flat decoded', () => cs.current());
    const shown = notes2.find((l) => /flat\.jpg shown/.test(l));
    const m = /^cover: flat\.jpg shown \(75x75, 2389 bytes, \d+ ms, (\d+) slices\)$/.exec(shown);
    assert.ok(m && Number(m[1]) > 10 && others === Number(m[1]) - 1, shown + ' ' + others);
    const px = cs.current().rgba;
    const mid = (34 * 68 + 34) * 4;
    assert.ok(Math.abs(px[mid] - 0x33) < 8 && Math.abs(px[mid + 1] - 0x66) < 8 && Math.abs(px[mid + 2] - 0xcc) < 8, Array.from(px.subarray(mid, mid + 4)).join());
    /* a new song while it decodes: it stops, and nothing is shown for it (the slices run by hand) */
    files[COVER_DIR + 'flat2.jpg'] = flat;
    auto = false;
    others = 0;
    cs.want(COVER_DIR + 'flat2.jpg', 'g');
    await until('decoding', () => immediates.length === 1);
    runOne();
    runOne();
    assert.strictEqual(immediates.length, 1, 'still decoding after three slices');
    cs.want(null, 'h');
    runOne();
    assert.ok(immediates.length === 0 && cs.current() === null && !cs._busy, 'stopped at the next slice');
    assert.ok(!notes2.some((l) => /flat2/.test(l)), 'nothing noted for it: ' + notes2.filter((l) => /flat/.test(l)).join(' / '));
    await until('every file closed again', () => Object.keys(fds).length === 0);
    /* the real decoder on a real JPEG */
    const jpeg = require('../src/jpeg_decoder.js');
    const tiny = Buffer.from('/9j/4AAQSkZJRgABAQAAAQABAAD/2wBDAAMCAgMCAgMDAwMEAwMEBQgFBQQEBQoHBwYIDAoMDAsKCwsNDhIQDQ4RDgsLEBYQERMUFRUVDA8XGBYUGBIUFRT/2wBDAQMEBAUEBQkFBQkUDQsNFBQUFBQUFBQUFBQUFBQUFBQUFBQUFBQUFBQUFBQUFBQUFBQUFBQUFBQUFBQUFBQUFBT/wAARCAABAAIDASIAAhEBAxEB/8QAHwAAAQUBAQEBAQEAAAAAAAAAAAECAwQFBgcICQoL/8QAtRAAAgEDAwIEAwUFBAQAAAF9AQIDAAQRBRIhMUEGE1FhByJxFDKBkaEII0KxwRVS0fAkM2JyggkKFhcYGRolJicoKSo0NTY3ODk6Q0RFRkdISUpTVFVWV1hZWmNkZWZnaGlqc3R1dnd4eXqDhIWGh4iJipKTlJWWl5iZmqKjpKWmp6ipqrKztLW2t7i5usLDxMXGx8jJytLT1NXW19jZ2uHi4+Tl5ufo6erx8vP09fb3+Pn6/8QAHwEAAwEBAQEBAQEBAQAAAAAAAAECAwQFBgcICQoL/8QAtREAAgECBAQDBAcFBAQAAQJ3AAECAxEEBSExBhJBUQdhcRMiMoEIFEKRobHBCSMzUvAVYnLRChYkNOEl8RcYGRomJygpKjU2Nzg5OkNERUZHSElKU1RVVldYWVpjZGVmZ2hpanN0dXZ3eHl6goOEhYaHiImKkpOUlZaXmJmaoqOkpaanqKmqsrO0tba3uLm6wsPExcbHyMnK0tPU1dbX2Nna4uPk5ebn6Onq8vP09fb3+Pn6/9oADAMBAAIRAxEAPwDwKiiivzI/uM//2Q==', 'base64');
    const im = jpeg(tiny, { maxResolutionInMP: 4, maxMemoryUsageInMB: 64, formatAsRGBA: true });
    assert.ok(im.width === 2 && im.height === 1 && im.data.length === 8 && Math.abs(im.data[0] - 200) < 12 && im.data[3] === 255,
        JSON.stringify([im.width, im.height, Array.from(im.data)]));
});

test('hmiSongOf: a title over its artist; else the first two lines as the HMI shows them; none without text', () => {
    assert.strictEqual(vd.hmiSongOf({ firstLineText: 'Song', firstLineType: 'TITLE', secondLineText: 'Band', secondLineType: 'ARTIST' }), 'Song\nBand\nBand');
    assert.strictEqual(vd.hmiSongOf({ firstLineText: 'Band', firstLineType: 'ARTIST', secondLineText: 'Song', secondLineType: 'TITLE' }), 'Song\nBand\nBand');
    assert.strictEqual(vd.hmiSongOf({ firstLineText: '  Band ', firstLineType: 'ARTIST', secondLineText: 'Album', secondLineType: 'ALBUM' }), 'Band\nAlbum\nBand');
    assert.strictEqual(vd.hmiSongOf({ firstLineText: '', secondLineText: 'Only', secondLineType: 'X' }), 'Only\n\n');
    assert.strictEqual(vd.hmiSongOf({ firstLineText: '', threeRowText: '' }), null);
    assert.strictEqual(vd.hmiSongOf(null), null);
    assert.strictEqual(vd.songShown(null, null), null);
    assert.strictEqual(vd.songShown('A\nB\n', 'T\nX\nX'), 'A\nB\n', 'the HMI naming no artist (the radio): the HMI\'s');
    assert.strictEqual(vd.songShown(null, 'T\nX\nX'), 'T\nX\nX', 'the phone\'s alone');
});

test('songOf: title and artist by their names or in pairs; album and others left out; none without a title', () => {
    assert.strictEqual(vd.songOf({ title: 'A', artist: 'B', album: 'C' }), 'A\nB\nB\n');
    assert.strictEqual(vd.songOf({ items: [{ type: 'TITLE', value: 'Song' }, { type: 'ALBUM', value: 'Al' }, { type: 'ARTIST', value: 'Band' }] }), 'Song\nBand\nBand\n');
    assert.strictEqual(vd.songOf({ source: { name: 'CarPlay' }, track: { title: 'T' } }), 'T\n\n\n', 'a title before a bare name');
    assert.strictEqual(vd.songOf({ name: 'Radio Eldorado' }), 'Radio Eldorado\n\n\n', 'a bare name without a title');
    assert.strictEqual(vd.songOf({ albumTitle: 'X', artist: 'B' }), null);
    assert.strictEqual(vd.songOf({ title: '   ' }), null);
    assert.strictEqual(vd.songOf(null), null);
    assert.strictEqual(vd.songOf({ title: 'a\n  b' + 'c'.repeat(300) }).length, 203, 'one line, at most 200 characters');
});

test('VehicleData: each start its own: stopped, its subscriptions undone and late answers dropped; one read at a time, older than a notification dropped', async () => {
    let now = 1000;
    const SPEED = 'de.bmw.infotainment.vehicle.Vehicle2';
    /* a speed field whose subscribe answers an id, unsubscribe takes it back,
     * and getValue answers when the test says */
    const field = { subs: {}, next: 1, unsubscribed: [], reads: [] };
    let proxyGate = null;
    const someip = {
        buildTypedProxy(iface) {
            if (iface !== SPEED) return Promise.reject(Object.assign(new Error('none here'), {}));
            const proxy = {
                init: () => Promise.resolve(),
                waitUntilAvailable: () => proxyGate ? proxyGate.p : Promise.resolve(),
                statusCarSpeed2: {
                    subscribe(cb) { const id = field.next++; field.subs[id] = cb; return Promise.resolve(id); },
                    unsubscribe(id) { field.unsubscribed.push(id); delete field.subs[id]; return Promise.resolve(); },
                    getValue() { return new Promise((res) => field.reads.push(res)); }
                }
            };
            return Promise.resolve(proxy);
        }
    };
    const kmh = (k) => ({ speedVehicleCentreOfGravity: Math.round(k * 64) });
    const send = (k) => Object.values(field.subs).forEach((cb) => cb(kmh(k)));
    const t = fakeTimers();
    const v = new vd.VehicleData({ someip, now: () => now, setTimeout: t.setTimeout, clearTimeout: t.clearTimeout,
        setInterval: t.setInterval, clearInterval: t.clearInterval });
    v.start();
    await until('subscribed', () => Object.keys(field.subs).length === 1 && field.reads.length === 1);
    /* a read goes, a notification comes, then the read answers older: the notification's kept */
    send(50);
    field.reads.shift()(kmh(40));
    await new Promise((r) => setTimeout(r, 5));
    assert.strictEqual(Math.round(v.reading('speed').value), 50, 'the read older than the notification dropped');
    /* the poll: one read at a time, a hung one let go after READ_STALE_MS */
    const poll = t.intervals.find((h) => h.ms === vd.SPEED_READ_MS);
    poll.fn();
    poll.fn();
    poll.fn();
    await new Promise((r) => setTimeout(r, 5));
    assert.strictEqual(field.reads.length, 1, 'one read at a time');
    now += vd.READ_STALE_MS;
    poll.fn();
    await new Promise((r) => setTimeout(r, 5));
    assert.strictEqual(field.reads.length, 2, 'a read unanswered that long no longer holds the next');
    /* the newer read answers first, then the hung one: the hung one's is older, dropped */
    field.reads.pop()(kmh(61));
    await new Promise((r) => setTimeout(r, 5));
    assert.strictEqual(Math.round(v.reading('speed').value), 61);
    field.reads.shift()(kmh(60));
    await new Promise((r) => setTimeout(r, 5));
    assert.strictEqual(Math.round(v.reading('speed').value), 61, 'the hung read\'s late answer, older than the newer read\'s, dropped');
    poll.fn();
    await until('speed read', () => field.reads.length === 1);
    now += 3001;
    field.reads.shift()(kmh(90));
    await new Promise((r) => setTimeout(r, 5));
    assert.ok(!v.fresh('speed', 3000), 'a slow reply cannot refresh an expired speed');
    /* stopped: undone, nothing after it counts */
    v.stop();
    await new Promise((r) => setTimeout(r, 5));
    assert.deepStrictEqual(field.unsubscribed, [1], 'its subscription undone');
    assert.ok(t.intervals.length === 0 && t.timeouts.length === 0, 'no timer left');
    /* started again: one subscription, a late answer of the old one dropped */
    poll.fn();
    await new Promise((r) => setTimeout(r, 5));
    assert.strictEqual(field.reads.length, 0, 'the old poll reads nothing');
    v.start();
    await until('subscribed again', () => Object.keys(field.subs).length === 1 && field.reads.length === 1);
    field.reads.shift()(kmh(70));
    await new Promise((r) => setTimeout(r, 5));
    assert.strictEqual(Math.round(v.reading('speed').value), 70);
    for (let i = 0; i < 5; i++) {
        v.stop();
        v.start();
    }
    await new Promise((r) => setTimeout(r, 10));
    assert.strictEqual(Object.keys(field.subs).length, 1, 'started and stopped five times: one subscription');
    assert.strictEqual(t.intervals.filter((h) => h.ms === vd.SPEED_READ_MS).length, 1, 'one poll');
    /* stopped while the service is still coming: nothing subscribed when it comes */
    v.stop();
    await new Promise((r) => setTimeout(r, 5));
    let open;
    proxyGate = { p: new Promise((r) => { open = r; }) };
    v._proxies = {};
    v.start();
    await new Promise((r) => setTimeout(r, 5));
    v.stop();
    open();
    await new Promise((r) => setTimeout(r, 10));
    assert.strictEqual(Object.keys(field.subs).length, 0, 'the late service: no subscription left');
    assert.ok(t.intervals.length === 0, 'and no poll');
});

test('VehicleData: a decoder that throws or a subscribe that fails never throws out', async () => {
    const t = fakeTimers();
    const someip = { buildTypedProxy: () => { throw new Error('sdk broken'); } };
    const v = new vd.VehicleData({ someip, setTimeout: t.setTimeout, clearTimeout: t.clearTimeout,
        setInterval: t.setInterval, clearInterval: t.clearInterval });
    v.start();
    await until('retries planned', () => t.timeouts.length === vd.SIGNALS.length);
    assert.strictEqual(v.reading('speed'), null);
    v.stop();
    assert.strictEqual(t.timeouts.length, 0);
});

/* ---- Dashboard ---- */
class FakeCr extends EventEmitter {
    constructor() {
        super();
        this.ready = false;
        this.texts = false;
        this.next = 1;
        this.layers = {};
        this.closed = false;
        this.connects = 0;
    }
    connect() { this.connects++; this.ready = true; this.texts = true; }
    close() { this.closed = true; this.ready = false; }
    effect(o) { const r = this.next++; this.layers[r] = Object.assign({ kind: 'effect' }, o); return r; }
    text(o) { const r = this.next++; this.layers[r] = Object.assign({ kind: 'text' }, o); return r; }
    image(o) { const r = this.next++; this.layers[r] = Object.assign({ kind: 'image' }, o); return r; }
    pixels(r, rects, px) {
        const l = this.layers[r];
        if (!l || l.kind !== 'image' || rects || px.length !== l.iw * l.ih * 4) return false;
        l.pixels = px;
        l.sent = (l.sent || 0) + 1;
        return true;
    }
    set(r, o) { Object.assign(this.layers[r], o); }
    uniform(r, name, v) { (this.layers[r].uniforms = this.layers[r].uniforms || {})[name] = v; }
    /* cluster-render says each visible layer is shown */
    showAll(state) { Object.keys(this.layers).forEach((r) => this.emit('layer', Number(r), this.layers[r].visible ? state || 'shown' : 'hidden')); }
}
function fakeFont() {
    return { asset: () => 99, measure: (t, h) => ({ width: Array.from(String(t)).length * h * 0.55, glyphs: Array.from(String(t)).length }) };
}
function fakeText(cr, font, ref, opts) {
    return { ref: cr.text(Object.assign({ font: ref }, opts)), set(t) { cr.layers[this.ref].text = t; return true; },
        color(c) { cr.layers[this.ref].color = c; } };
}
function fakeVehicle() {
    const v = Object.assign(new EventEmitter(), { r: {}, started: 0, stopped: 0, freshSpeed: true });
    v.start = () => v.started++;
    v.stop = () => v.stopped++;
    v.reading = (n) => v.r[n] || null;
    v.fresh = (n) => n === 'speed' && v.freshSpeed && !!v.r.speed;
    return v;
}

/* a CoverArt: what it was asked for (wants), its cover (art) */
function fakeCover() {
    const c = { wants: [], art: null };
    c.want = (path, key) => c.wants.push([path, key]);
    c.current = () => c.art;
    return c;
}

function dashRig(render) {
    const control = new WazeClusterControl({ renderPath: RSOCK, patchPath: PSOCK, retryMs: 100 });
    const vehicle = fakeVehicle();
    const crs = [];
    const t = fakeTimers();
    const cover = fakeCover();
    const d = new Dashboard({ control, vehicle, makeRender: () => { const c = new FakeCr(); crs.push(c); return c; },
        makeFont: fakeFont, makeText: fakeText, setInterval: t.setInterval, clearInterval: t.clearInterval, cover });
    const dash = () => render.received.filter((m) => m.cmd === 'dash').map((m) => m.live);
    return { control, vehicle, crs, d, dash, timers: t, cover };
}

function panelTestRig(theme) {
    const vehicle = fakeVehicle(), timers = fakeTimers(), cr = new FakeCr(), messages = [], notes = [];
    const control = { connectedRender: () => true, renderStatus: { target: 'panel', state: 'showing' },
        holdRender() {}, sendNote(line) { notes.push(line); }, sendDash(live, cover) { messages.push({ live, cover }); } };
    const r = { vehicle, cr, control, messages, notes, now: 0, parked: true };
    vehicle.r.speed = { value: 0 };
    vehicle.parkedForPanelTest = () => r.parked;
    cr.cuts = true;
    cr.cutout = (target, area, id) => {
        assert.strictEqual(target, 'panel');
        assert.strictEqual(id, 113);
        r.cut = area;
    };
    const d = r.d = new Dashboard({ control, vehicle, makeRender: () => cr, makeFont: fakeFont, makeText: fakeText,
        cover: fakeCover(), now: () => r.now, setInterval: timers.setInterval, clearInterval: timers.clearInterval });
    d.setTheme(theme);
    d.start();
    assert.strictEqual(d.setPanelTest('F'), 'off', 'requires a confirmed live panel');
    cr.showAll();
    d.tick();
    r.side = cr.layers[d._required[1]];
    r.probe = () => (r.side.uniforms && r.side.uniforms.u_panelProbe || [0])[0];
    r.cover = () => {
        r.now += 350;
        d._tickFast();
        return messages[messages.length - 1].cover;
    };
    return r;
}

test('iX3 photos: reserve the entire calibration patch around the measured mask on all four themes', () => {
    const { IX3_MASK } = require('../src/theme_effects.js');
    assert.deepStrictEqual(IX3_MASK, { x: 1422, y: 323, w: 185, h: 114 });
    for (const theme of ['original', 'classic', 'premium', 'minimal']) {
        const r = panelTestRig(theme), layout = r.d._layout;
        const side = layout.sides[1];
        assert(side.x <= 1400 && side.x + side.w >= 1615 && side.y <= 310 && side.y + side.h >= 450);
        for (const b of layout.items.map((it) => it.rect).concat(layout.lines, layout.bar || [])) {
            assert(b.x + b.w <= 1400 || b.x >= 1615 || b.y + b.h <= 310 || b.y >= 450, theme + ' ' + JSON.stringify(b));
        }
        r.d.stop();
    }
});

test('panel diagnostics: A-F isolate map cover, right shader and bottom windows on every theme', () => {
    for (const theme of ['original', 'classic', 'premium', 'minimal']) {
        const r = panelTestRig(theme), d = r.d;
        assert.strictEqual(d.panelTest(), 'off');
        assert.ok(r.side.fs.includes('uniform float u_panelProbe'));
        assert.ok(!r.cr.layers[d._required[0]].fs.includes('u_panelProbe'));
        const normal = r.cover();
        const hits = (s) => s.split(';').some((a) => {
            const [x, y, w, h] = a.split(',').map(Number);
            return x <= 1510 && x + w > 1510 && y <= 380 && y + h > 380;
        });
        assert.ok(hits(normal));
        const gear = { x: 1380, y: 660, w: 80, h: 60 };
        const wide = { x: 1332, y: 624, w: 128, h: 96 };
        for (const mode of ['A', 'B', 'C', 'D', 'E', 'F', 'B', 'C', 'E', 'D', 'A', 'F', 'off']) {
            assert.strictEqual(d.setPanelTest(mode), mode);
            assert.deepStrictEqual(r.cut || null, mode === 'C' ? BAND : mode === 'B' ? wide : mode === 'F' ? gear : null);
            assert.strictEqual(r.probe(), mode === 'D' ? 1 : ['B', 'C', 'E', 'F'].includes(mode) ? 2 : 0);
            const cover = r.cover();
            if (mode !== 'D') assert.strictEqual(cover, normal);
            else {
                assert.ok(!hits(cover));
                assert.strictEqual(cover.split(';').length, normal.split(';').length - 1);
            }
        }
        assert(r.notes.some((s) => s.includes('panel test: E -> F') && s.includes('probe=2 cut=1380,660,80,60')));
        assert(r.notes.some((s) => s.includes('probe=2 cut=1332,624,128,96')));
        assert(r.notes.some((s) => s.includes('probe=2 cut=0,624,1920,96')));
        assert(r.messages.every((m) => m.live), 'no unnecessary panel release');
        d.stop();
    }
});

test('panel diagnostics: every exit clears both controls, including cached state before reconnect', () => {
    for (const reason of ['time', 'park', 'stale', 'lost', 'disconnect', 'target', 'quarantine', 'unsupported',
        'refused', 'unknown', 'stop', 'theme']) {
        const r = panelTestRig('premium'), d = r.d;
        assert.strictEqual(d.setPanelTest('F'), 'F');
        if (reason === 'time') r.now = 60000;
        if (reason === 'park') r.parked = false;
        if (reason === 'stale') r.vehicle.freshSpeed = false;
        if (reason === 'lost') r.control.connectedRender = () => false;
        if (reason === 'disconnect') { r.cr.ready = false; r.cr.emit('disconnected'); }
        if (reason === 'target') r.control.renderStatus.state = 'hidden';
        if (reason === 'quarantine') r.cr.quarantine = 'error';
        if (reason === 'unsupported') r.cr.cuts = false;
        if (reason === 'refused') r.cr.emit('refused', 'cutout', 0);
        if (reason === 'unknown') d.setPanelTest('bad');
        if (reason === 'stop') d.stop();
        if (reason === 'theme') d.setTheme('classic');
        d._tickFast();
        assert.strictEqual(d.panelTest(), 'off', reason);
        assert.strictEqual(r.cut, null, reason);
        assert.strictEqual(r.probe(), 0, reason);
        if (!['time', 'refused', 'unknown'].includes(reason)) assert.strictEqual(d.setPanelTest('F'), 'off', reason);
        d.stop();
    }
    const failed = panelTestRig('classic');
    failed.d.setPanelTest('F');
    failed.control.sendDash = () => false;
    failed.cover();
    assert.strictEqual(failed.d.panelTest(), 'off');
    assert.strictEqual(failed.cut, null);
    assert.strictEqual(failed.probe(), 0);
    failed.d.stop();
    const r = panelTestRig('minimal');
    r.d.setPanelTest('D');
    r.parked = false;
    assert.ok(r.cover().includes('1424,324,180,112'), 'restore the normal cover on leaving Park');
    r.d.stop();
});

function sceneRig(theme) {
    const r = panelTestRig(theme);
    r.rs = r.control.renderStatus;
    r.rs.panel_probe = 'off';
    r.rs.panel_probe_max = 'P';
    r.control.sendDash = (live, cover, stats, chosenTheme, probe) => r.messages.push({ live, cover, probe });
    r.d._makeRender = () => {
        r.cr = new FakeCr();
        r.cr.cuts = true;
        return r.cr;
    };
    r.step = (n = 1) => {
        for (let i = 0; i < n; ++i) {
            r.now += 100;
            if (r.now % 500 === 0) r.d.tick();
            else r.d._tickFast();
            r.d._heartbeat();
            if (!r.cr.closed) r.cr.showAll();
        }
    };
    r.last = () => r.messages[r.messages.length - 1];
    r.show = (mode) => {
        const old = r.cr;
        assert.strictEqual(r.d.setPanelTest(mode), mode);
        assert.ok(old.closed && r.d.preparingPanelTest());
        r.rs.panel_probe = 'prepare';
        r.rs.state = 'off';
        r.step(80);
        assert.strictEqual(r.last().probe, 'prepare');
        assert.strictEqual(r.cr, old);
        r.step();
        assert.strictEqual(r.last().probe, mode);
        assert.strictEqual(r.cr, old, 'wait for the native acknowledgement');
        r.rs.panel_probe = mode;
        r.rs.state = mode === 'K' ? 'off' : 'showing';
        r.step(5);
        assert.ok(r.d.canSceneTest(), r.notes.join('\n'));
        assert.ok(!r.d.preparingPanelTest() && !r.d.canPanelTest());
        assert.strictEqual(r.last().probe, mode);
    };
    return r;
}

test('G–K: fresh scenes, no bottom layers, one stepped separator, and a normal dashboard after stop', () => {
    for (const theme of ['original', 'classic', 'premium', 'minimal']) {
        const r = sceneRig(theme);
        r.messages.length = 0;
        for (const mode of 'GHIJK') {
            r.show(mode);
            const layers = Object.values(r.cr.layers);
            const limit = mode === 'I' ? 624 : 646;
            const below = layers.filter((l) => l.y + l.h > limit).map((l) => [l.x, l.y, l.w, l.h]);
            assert.deepStrictEqual(below, mode === 'H' ?
                [[0, 646, 1196, 16], [1196, 646, 228, 12], [1424, 646, 496, 16]] : [], theme + mode + JSON.stringify(below));
            assert.deepStrictEqual(r.cr.layers[r.d._required[1]].uniforms.u_panelProbe, [2]);
            assert.ok(r.messages.every((m) => m.live && m.probe && m.cover === ''));
        }
        r.d.setPanelTest('off', 'page closed');
        assert.ok(r.cr.closed && !r.last().live);
        r.rs.panel_probe = 'off';
        r.rs.state = 'showing';
        r.step(10);
        assert.ok(r.d.live && r.d.canPanelTest());
        assert.ok(r.last().cover && !r.last().probe);
        assert.ok(r.d._bars.range);
        r.d.stop();
    }
});

test('L–P: restore live readings in stages and keep the native gear free through O', () => {
    for (const theme of ['original', 'classic', 'premium', 'minimal']) {
        const r = sceneRig(theme), d = r.d;
        Object.assign(r.vehicle.r, { gear: { value: 'P' }, battery: { value: 43 }, range: { value: 148 },
            temperature: { value: 27 }, clock: { value: -180 }, driveMode: { value: 'ECO PRO' } });
        const normal = Object.values(r.cr.layers).map((l) => [l.kind, l.x, l.y, l.w, l.h, l.fs]);
        for (const mode of 'LMNOP') {
            r.show(mode);
            const layers = Object.values(r.cr.layers);
            const right = r.cr.layers[d._required[1]];
            const pattern = right.uniforms && right.uniforms.u_panelProbe;
            assert.deepStrictEqual(pattern, mode === 'L' ? undefined : [2]);
            const text = (key) => r.cr.layers[d._texts[key].ref];
            assert.ok(text('range').visible && text('battery').visible);
            assert.strictEqual(text('range').text, '148 km');
            assert.strictEqual(text('battery').text, '43 %');
            if (mode === 'L') {
                for (const layer of [text('range'), text('battery'), r.cr.layers[d._bars.range]]) {
                    assert.ok(layer.x >= 1422 && layer.x + layer.w <= 1607 && layer.y >= 323 && layer.y + layer.h <= 437);
                }
                r.vehicle.r.battery.value = 42;
                r.step(5);
                assert.strictEqual(text('battery').text, '42 %');
                assert.deepStrictEqual(r.cr.layers[d._bars.range].uniforms.u_level, [0.42]);
                r.vehicle.r.battery.value = 43;
            }
            assert.strictEqual(!!d._texts.consumption, mode !== 'L');
            for (const key of ['date', 'temperature', 'clock']) assert.strictEqual(!!d._texts[key], 'NOP'.includes(mode));
            assert.strictEqual(!!d._weekday, 'NOP'.includes(mode));
            assert.strictEqual(!!d._mode && !!d._odo && !!d._nerd, 'OP'.includes(mode));
            if (mode === 'P') {
                assert.deepStrictEqual(layers.map((l) => [l.kind, l.x, l.y, l.w, l.h, l.fs]), normal);
                continue;
            }
            const strips = layers.filter((l) => l.kind === 'effect' && l.z === 0 && l.y >= 646)
                .map((l) => [l.x, l.y, l.w, l.h]);
            const expected = [[0, 646, 1196, 16], [1196, 646, 228, 12], [1424, 646, 496, 16]];
            if (mode !== 'L') expected.push([0, 662, 588, 58]);
            if ('NO'.includes(mode)) expected.push([1460, 662, 460, 58]);
            if (mode === 'O') expected.push([680, 658, 652, 62]);
            assert.deepStrictEqual(strips, expected, theme + mode);
            for (const l of layers.filter((l) => l.y + l.h > 662)) {
                assert.ok(l.x + l.w <= 1332 || l.x >= 1460, 'no layer over the gear');
                assert.ok(l.x + l.w <= 588 || l.x >= 680, 'no layer over the belt indicator');
            }
        }
        d.stop();
        assert.ok(!r.last().live && r.cr.closed);
    }
});

test('stepped panel: first heartbeat, card readings, native openings and continuous fallback', () => {
    for (const theme of ['original', 'classic', 'premium', 'minimal']) {
        const messages = [], timers = fakeTimers(), vehicle = fakeVehicle(), renders = [];
        let layout = 'stepped';
        const rs = { target: 'panel', state: 'showing', panel_layout: 'full', panel_probe: 'off', panel_probe_max: 'P' };
        const control = { connectedRender: () => true, renderStatus: rs, panelLayout: () => layout,
            holdRender() {}, sendDash: WazeClusterControl.prototype.sendDash, render: { send(m) { messages.push(m); } } };
        vehicle.parkedForPanelTest = () => true;
        vehicle.r = { speed: { value: 0 }, gear: { value: 'P' }, battery: { value: 42 }, range: { value: 147 },
            consumption: { value: 40.9 }, driveMode: { value: 'ECO PRO' } };
        const d = new Dashboard({ control, vehicle, makeRender: () => {
            const cr = new FakeCr();
            cr.cuts = true;
            renders.push(cr);
            return cr;
        }, makeFont: fakeFont, makeText: fakeText, cover: fakeCover(), now: () => 0,
        setInterval: timers.setInterval, clearInterval: timers.clearInterval });
        const last = () => messages[messages.length - 1];
        d.setTheme(theme);
        d.start();
        assert.strictEqual(messages.length, 0);
        const first = renders[0];
        first.showAll();
        d.tick();
        assert.ok(d.live && !d.preparingPanelTest());
        assert.strictEqual(messages.length, 1, 'direct entry without a timed probe');
        assert.strictEqual(last().panel_layout, 'stepped');
        assert.strictEqual(last().panel_probe, undefined);
        assert.strictEqual(last().theme || 'original', theme);
        const cover = last().cover.split(';').map((v) => v.split(',').map(Number));
        assert.ok(cover.every(([, y, , h]) => y + h <= 646));
        if (theme === 'minimal') {
            assert.strictEqual(cover.length, 8, 'only the bezel can skip map blocks behind the fades');
            assert.ok(cover.every(([, y, , h]) => y + h <= 132));
            assert.ok(d._layout.sides.every((side) => side.h === 646 && !side.fs.includes('vec2 core')));
        } else assert.ok(cover.length > 8);
        assert.strictEqual(d.setPanelTest('E'), 'off');
        assert.ok(d.canSceneTest('O'));
        assert.ok(!d._mode && d._odo && d._weekday);
        assert.strictEqual(first.layers[d._texts.range.ref].text, '147 km');
        assert.strictEqual(first.layers[d._texts.battery.ref].text, '42 %');
        assert.ok(!Object.keys(d._texts).some((key) => key.startsWith('stage')), 'only native gear');
        const [power, range, battery] = ['power', 'range', 'battery'].map((key) => first.layers[d._texts[key].ref]);
        const bar = first.layers[d._bars.range];
        assert.ok(power.h > range.h && range.h > battery.h);
        assert.ok(power.y + power.h < range.y && range.y + range.h < battery.y && battery.y + battery.h < bar.y);
        assert.ok([power, range, battery, bar].every((r) => r.x >= 1370 && r.y + r.h <= 646 &&
            r.x + r.w / 2 === bar.x + bar.w / 2), 'centre the readings on the charge bar');
        assert.deepStrictEqual(bar.uniforms.u_level, [0.42]);
        assert.ok(first.layers[d._texts.consumption.ref].visible);
        for (const layer of Object.values(first.layers).filter((l) => l.y + l.h > 662)) {
            assert.ok(layer.x + layer.w <= 1196 || layer.x >= 1460, 'leave native mode and gear clear');
            assert.ok(layer.x + layer.w <= 588 || layer.x >= 680, 'leave native belt clear');
        }
        vehicle.parkedForPanelTest = () => false;
        vehicle.r.speed.value = 62;
        vehicle.r.gear.value = 'D';
        d.tick();
        assert.ok(d.live && !d.canSceneTest('O'));
        assert.strictEqual(first.layers[d._texts.speed.ref].text, '62');
        layout = 'full';
        d.tick();
        assert.ok(!first.closed && d.live);
        assert.strictEqual(last().panel_layout, 'stepped');
        renders[1].showAll();
        d.tick();
        assert.ok(first.closed && d.live && d._mode);
        assert.ok(!('panel_layout' in last()) && !last().panel_probe);
        assert.ok(renders[1].layers[d._texts.range.ref].y > 646);
        assert.ok(d._texts.stage || d._texts.stageP);
        if (theme === 'minimal') assert.ok(last().cover.includes('1424,324,180,112'));
        layout = 'stepped';
        delete rs.panel_layout;
        d.tick();
        assert.strictEqual(renders.length, 2, 'old service keeps the continuous band');
        rs.panel_layout = 'full';
        d.tick();
        renders[2].showAll();
        d.tick();
        assert.strictEqual(last().panel_layout, 'stepped');
        vehicle.freshSpeed = false;
        d.tick();
        assert.deepStrictEqual(last(), { cmd: 'dash', live: '0' });
        d.stop();
    }
});

test('stepped instruments: parked L restores the reference scene and exits to the saved layout', () => {
    const r = sceneRig('minimal');
    r.control.panelLayout = () => 'stepped';
    r.rs.panel_layout = 'stepped';
    r.step(15);
    assert.ok(r.d.live && r.d._layout.stepped);
    r.show('L');
    assert.ok(r.d._texts.stage && !r.d._layout.stepped);
    assert.strictEqual(r.cr.layers[r.d._bars.range].y, 419);
    r.d.setPanelTest('off');
    r.rs.panel_probe = 'off';
    r.step(15);
    assert.ok(r.d.live && r.d._layout.stepped && !r.d._texts.stage);
    r.d.stop();
});

test('stepped instruments: readings fit, music has room and missing charge never appears as zero', () => {
    for (const theme of ['original', 'classic', 'premium', 'minimal']) {
        const vehicle = fakeVehicle(), cr = new FakeCr(), timers = fakeTimers();
        cr.font = () => 1000;
        const values = { speed: 200, powerKw: -134, gear: 'B', range: 999, battery: 100,
            song: 'Forever Young\nImagine Dragons', progress: { pos: 83, total: 298 } };
        for (const key of Object.keys(values)) vehicle.r[key] = { value: values[key] };
        const control = { connectedRender: () => true, panelLayout: () => 'stepped',
            renderStatus: { target: 'panel', state: 'showing', panel_layout: 'full' }, holdRender() {}, sendDash() {} };
        const d = new Dashboard({ control, vehicle, makeRender: () => cr, makeText: fakeText, cover: fakeCover(),
            setInterval: timers.setInterval, clearInterval: timers.clearInterval });
        d.setTheme(theme);
        d.start();
        cr.showAll();
        d.tick();
        assert.ok(d.live && d._layout.stepped);
        for (const key of ['speed', 'power', 'battery', 'range']) {
            const l = cr.layers[d._texts[key].ref];
            assert.ok(d._fonts[key === 'speed' ? 'big' : 'small'].measure(l.text, l.h, 0).width <= l.w, theme + ' ' + l.text);
        }
        assert.strictEqual(cr.layers[d._song.title.ref].text, 'Forever Young');
        assert.strictEqual(cr.layers[d._song.artist.ref].text, 'Imagine Dragons');
        assert.ok(cr.layers[d._song.bar].visible && d._layout.song.bar.x + d._layout.song.bar.w <= 550);
        if (theme === 'minimal') assert.ok(d._layout.song.room >= 280);
        vehicle.r.battery.value = 0;
        d.tick();
        assert.strictEqual(cr.layers[d._texts.battery.ref].text, '0 %');
        assert.deepStrictEqual(cr.layers[d._bars.range].uniforms.u_level, [0]);
        delete vehicle.r.battery;
        d.tick();
        assert.strictEqual(cr.layers[d._texts.battery.ref].text, '-- %');
        assert.deepStrictEqual(cr.layers[d._bars.range].uniforms.u_level, [-1]);
        d.stop();
    }
});

test('L–P: older producers retain G–K without starting unsupported scenes', () => {
    const r = sceneRig('classic');
    delete r.rs.panel_probe_max;
    for (const mode of 'LMNOP') {
        assert.ok(!r.d.canSceneTest(mode));
        assert.strictEqual(r.d.setPanelTest(mode), 'off');
        assert.ok(r.d.live && !r.cr.closed);
    }
    r.show('H');
    assert.strictEqual(r.d.setPanelTest('O'), 'H');
    r.rs.panel_probe_max = 'P';
    r.show('O');
    delete r.rs.panel_probe_max;
    r.step();
    assert.ok(!r.last().live && r.cr.closed);
    r.d.stop();
});

test('G–K: fail closed with an old service, lost Park, timeout, stalled start or renderer failure', () => {
    for (const why of ['old', 'park', 'notification', 'disabled', 'lost', 'stalled', 'expired', 'refused', 'route', 'failed', 'disconnect', 'theme', 'stop']) {
        const r = sceneRig('classic');
        if (why === 'old') {
            delete r.rs.panel_probe;
            assert.strictEqual(r.d.setPanelTest('G'), 'off');
            assert.ok(r.d.live && !r.cr.closed);
            r.d.stop();
            continue;
        }
        if (why === 'stalled') {
            r.d.setPanelTest('G');
            r.step(151);
        } else {
            r.show('G');
            if (why === 'park') r.parked = false;
            if (why === 'notification') {
                r.vehicle.emit('parkLost');
                assert.strictEqual(r.d.panelTest(), 'off', 'stop before the next tick');
            }
            if (why === 'disabled') r.rs.cluster = 0;
            if (why === 'lost') r.rs.panel_probe = 'off';
            if (why === 'expired') r.step(514);
            if (why === 'refused') r.cr.emit('refused', 'uniform', 2);
            if (why === 'route') r.rs.bmw_route = 1;
            if (why === 'failed') r.now += 1501;
            if (why === 'disconnect') r.cr.emit('disconnected');
            if (why === 'theme') r.d.setTheme('premium');
            if (why === 'stop') r.d.stop();
            if (r.d.panelTest() !== 'off') r.step();
        }
        assert.strictEqual(r.d.panelTest(), 'off', why);
        assert.ok(!r.last().live, why);
        r.d.stop();
    }
});

test('eDrive: ten live power checks per second, one request, slower reads off the panel', () => {
    const { EdriveShare } = require('../src/edrive_share.js');
    let now = 10000, reads = 0, writes = 0;
    const e = new EdriveShare({ now: () => now, shared: 'shared', wanted: 'wanted', fs: {
        readFileSync(path) {
            if (path === 'wanted') return '{}';
            return JSON.stringify({ t: now, kw: ++reads });
        },
        writeFileSync() { ++writes; }, chmodSync() {}, renameSync() {}
    } });
    for (let i = 1; i <= 10; ++i) {
        e.poll(true);
        assert.strictEqual(e.power().value, i);
        e.poll(true);
        assert.strictEqual(reads, i, 'no duplicate read at the same time');
        now += i % 2 ? 99 : 101;   // timer jitter must not drop alternate samples
    }
    assert.strictEqual(writes, 1);
    e.poll(false);
    assert.strictEqual(reads, 10);
    now += 900;
    e.poll(false);
    assert.strictEqual(reads, 11);
    assert.strictEqual(writes, 1);
});

test('dashboard: changing themes keeps the old instruments until the new cover and layers are confirmed', () => {
    const vehicle = fakeVehicle(), timers = fakeTimers(), crs = [], messages = [];
    let rejectNext = false;
    const control = { connectedRender: () => true, renderStatus: { target: 'panel', state: 'showing' },
        holdRender() {}, sendDash: WazeClusterControl.prototype.sendDash, render: { send(m) {
            messages.push(m);
            if (rejectNext) { rejectNext = false; return false; }
        } } };
    const d = new Dashboard({ control, vehicle, makeRender: () => {
        const cr = new FakeCr();
        crs.push(cr);
        return cr;
    }, makeFont: fakeFont, makeText: fakeText, cover: fakeCover(),
        setInterval: timers.setInterval, clearInterval: timers.clearInterval });
    vehicle.r.speed = { value: 120 };
    vehicle.r.powerKw = { value: -25 };
    vehicle.r.gear = { value: 'D' };
    assert.strictEqual(d.theme(), 'original');
    d.start();
    crs[0].showAll();
    d.tick();
    const first = messages[0];
    assert.strictEqual(first.live, '1');
    assert(!('theme' in first));
    const covers = new Set([first.cover]);
    for (const theme of ['classic', 'premium', 'minimal', 'original']) {
        const previous = crs[crs.length - 1];
        d.setTheme(theme);
        d.setTheme(theme);
        const cr = crs[crs.length - 1];
        assert(cr !== previous && !previous.closed, 'old layers remain while the candidate starts');
        assert(d.live);
        assert.strictEqual(messages[messages.length - 1].cover, [...covers][covers.size - 1], 'old cover remains active');
        vehicle.freshSpeed = false;
        d.tick();
        assert(!d.live);
        vehicle.freshSpeed = true;
        cr.showAll();
        if (theme === 'classic') rejectNext = true;
        d.tick();
        if (theme === 'classic') {
            assert(!previous.closed, 'failed cover send keeps the old connection');
            d.tick();
        }
        assert(d.live);
        assert(previous.closed, 'old connection closes only after candidate confirmation');
        const current = messages[messages.length - 1];
        assert.strictEqual(current.theme || 'original', theme);
        if (theme === 'original') assert.strictEqual(current.cover, first.cover);
        covers.add(current.cover);
        assert.strictEqual(cr.layers[d._bars.power].uniforms.u_level[0], powerLevel(-25));
        if (theme === 'premium') assert.deepStrictEqual(cr.layers[d._bars.speed].uniforms.u_level, [0.5]);
        if (theme === 'minimal') assert.strictEqual(cr.layers[d._texts.stage.ref].text, 'D');
    }
    assert.strictEqual(covers.size, 4);
    d.setTheme('unknown');
    assert.strictEqual(d.theme(), 'original');
    assert.strictEqual(crs.length, 5);
    assert.strictEqual(vehicle.started, 1);
    d.stop();
});

test('dashboard: failed and superseded theme candidates never leave an empty panel', () => {
    const vehicle = fakeVehicle(), timers = fakeTimers(), crs = [], messages = [];
    let failDraw = false, now = 0;
    const control = { connectedRender: () => true, renderStatus: { target: 'panel', state: 'showing' },
        holdRender() {}, sendDash: WazeClusterControl.prototype.sendDash, render: { send(m) { messages.push(m); } } };
    const d = new Dashboard({ control, vehicle, makeRender: () => {
        if (failDraw) throw new Error('no renderer slot');
        const cr = new FakeCr(); crs.push(cr); return cr;
    },
        makeFont: fakeFont, makeText: fakeText, cover: fakeCover(),
        now: () => now, setInterval: timers.setInterval, clearInterval: timers.clearInterval });
    vehicle.r.speed = { value: 70 };
    d.start();
    crs[0].showAll();
    d.tick();
    const original = crs[0], cover = messages[messages.length - 1].cover;
    const oldSpeed = d._texts.speed.ref;
    d.setTheme('classic');
    const classic = crs[1];
    classic.ready = false;
    classic.texts = false;
    vehicle.r.speed = { value: 71 };
    timers.intervals.find((t) => t.ms === 100).fn();
    assert.strictEqual(original.layers[oldSpeed].text, '71', 'live instruments update while the candidate is not ready');
    d.setTheme('premium');
    const premium = crs[2];
    assert(classic.closed && !original.closed && d.live, 'rapid change drops only the unfinished candidate');
    assert.strictEqual(messages[messages.length - 1].cover, cover);
    premium.emit('disconnected');
    assert(premium.closed && !original.closed && d.live, 'candidate failure restores the live instruments');
    assert.strictEqual(d.theme(), 'original');
    assert(!messages.some((m) => m.live === '0'), 'no revocation or empty-panel interval');
    failDraw = true;
    d.setTheme('minimal');
    assert.strictEqual(d.theme(), 'original');
    assert(!original.closed && d.live, 'candidate construction failure leaves the live connection intact');
    failDraw = false;
    d.setTheme('classic');
    const timedOut = crs[crs.length - 1];
    now = 1001;
    d.tick();
    assert(timedOut.closed && !original.closed && d.live, 'an unconfirmed candidate times out back to the live theme');
    d.setTheme('premium');
    const pending = crs[crs.length - 1];
    control.renderStatus = null;
    d.tick();
    assert(original.closed && pending.closed && !d.live, 'loss of panel releases both connections');
    control.renderStatus = { target: 'panel', state: 'showing' };
    d.tick();
    crs[crs.length - 1].showAll();
    d.tick();
    assert.strictEqual(messages[messages.length - 1].theme, 'premium', 'reconnect sends the selected cover');
    d.stop();
});

test('dashboard: every theme shows the weekday, full date and time together across local midnight', () => {
    const vehicle = fakeVehicle(), timers = fakeTimers();
    let now = Date.UTC(2026, 11, 21, 2, 59, 59);
    vehicle.now = () => now;
    vehicle.r.speed = { value: 64 };
    vehicle.r.clock = { value: -180 };
    let cr;
    const control = { connectedRender: () => true, renderStatus: { target: 'panel', state: 'showing' },
        holdRender() {}, sendDash() {} };
    const d = new Dashboard({ control, vehicle, makeRender: () => (cr = new FakeCr()), makeFont: fakeFont,
        makeText: fakeText, language: () => 'pt-BR', setInterval: timers.setInterval, clearInterval: timers.clearInterval,
        cover: fakeCover() });
    const glyphs = interGlyphs('TEXT'), font = Font.fromGlyphs(glyphs.line, glyphs.glyphs);
    const digits = interGlyphs('SMALL'), clockFont = Font.fromGlyphs(digits.line, digits.glyphs);
    d.start();
    for (const theme of ['original', 'classic', 'premium', 'minimal']) {
        d.setTheme(theme);
        const layer = (k) => cr.layers[d._texts[k].ref];
        const day = cr.layers[d._weekday.text.ref], date = layer('date'), time = layer('clock');
        assert(day.x >= 1457 && day.x + day.w <= time.x && day.y + day.h <= date.y);
        assert(date.y + date.h <= 720 && time.x + time.w < layer('temperature').x);
        for (let minute = 0; minute < 24 * 60; ++minute) {
            const label = clockText({ value: 0 }, minute * 60000).time;
            assert(clockFont.measure(label, time.h, 0).width <= time.w, theme + ' ' + label);
        }
        for (const lang of ['pt-BR', 'en', 'es-US', 'de', 'it', 'fr-CA']) {
            for (let i = 0; i < 7; ++i) {
                const name = clockText({ value: 0 }, now + i * 86400000, lang).weekday;
                assert(font.measure(name, day.h, 0).width <= day.w, name);
                assert(Array.from(name).every((c) => glyphs.glyphs.some((g) => g.char === c)), name);
            }
        }
        assert(day.visible);
        assert.deepStrictEqual([day.text, date.text, time.text], ['Domingo', '20/12/2026', '23:59']);
        now += 1000;
        d.tick();
        assert.deepStrictEqual([day.text, date.text, time.text], ['Segunda-feira', '21/12/2026', '00:00']);
        vehicle.r.clock = null;
        d.tick();
        assert(!day.visible);
        assert.deepStrictEqual([date.text, time.text], ['--/--/----', '--:--']);
        vehicle.r.clock = { value: -180 };
        now -= 1000;
    }
    d.stop();
});

test('dashboard: theme typography fits extreme readings and keeps the fixed black area clear', () => {
    const vehicle = fakeVehicle(), timers = fakeTimers();
    vehicle.now = () => Date.UTC(2026, 11, 21, 20, 34);
    const values = { speed: 200, powerKw: -134, gear: 'B', consumption: 99.9, range: 999,
        temperature: -50, battery: 100, clock: 0, song: 'A very long title for the small panel\nA very long artist name',
        progress: { pos: 127, total: 369 } };
    Object.keys(values).forEach((k) => { vehicle.r[k] = { value: values[k] }; });
    for (const theme of ['classic', 'premium', 'minimal']) {
        const cr = new FakeCr();
        cr.font = () => 1000;
        const control = { connectedRender: () => true, renderStatus: { target: 'panel', state: 'showing' },
            holdRender() {}, sendDash() {} };
        const d = new Dashboard({ control, vehicle, makeRender: () => cr, makeText: fakeText, cover: fakeCover(),
            setInterval: timers.setInterval, clearInterval: timers.clearInterval });
        d.setTheme(theme);
        d.start();
        cr.showAll();
        d.tick();
        assert(d.live);
        for (const it of d._layout.items) {
            const r = it.rect, label = cr.layers[d._texts[it.key].ref].text;
            assert(r.x + r.w <= 1400 || r.x >= 1615 || r.y + r.h <= 310 || r.y >= 450, theme + ' ' + it.key);
            assert(d._fonts[it.font].measure(label, r.h, 0).width <= r.w, theme + ' ' + label);
        }
        for (const field of ['title', 'artist']) {
            const l = cr.layers[d._song[field].ref];
            assert(l.text.endsWith('\u2026') && d._layout.song.room >= songWidth(l.text) * l.h / 40, theme + ' ' + l.text);
        }
        assert(cr.layers[d._song.bar].visible);
        d.stop();
    }
});

test('dashboard: independent heartbeat requires a new refresh, all layers and fresh speed', () => {
    const timers = fakeTimers(), vehicle = fakeVehicle(), cr = new FakeCr(), live = [];
    let now = 0, full = 0;
    vehicle.poll = () => ++full;
    vehicle.r.speed = { value: 12 };
    const control = { connectedRender: () => true, renderStatus: { target: 'panel', state: 'showing' },
        holdRender() {}, sendDash(on) { live.push(on); } };
    const d = new Dashboard({ control, vehicle, makeRender: () => cr, makeFont: fakeFont, makeText: fakeText,
        now: () => now, setInterval: timers.setInterval, clearInterval: timers.clearInterval, cover: fakeCover() });
    d.start();
    d.start();
    assert.deepStrictEqual(timers.intervals.map((t) => t.ms), [100, 300]);
    const [fast, beat] = timers.intervals.map((t) => t.fn);
    beat();
    assert.deepStrictEqual(live, [], 'cannot open the panel from the timer');
    cr.showAll();
    d.tick();
    now += 100;
    fast();
    now += 200;
    beat();
    assert.deepStrictEqual(live, [true, true], 'pulse independent of the full tick');
    assert.strictEqual(full, 2);
    beat();
    assert.strictEqual(live.length, 2, 'no refresh since last heartbeat');
    fast();
    now += 1600;
    beat();
    assert.strictEqual(live.length, 2, 'cannot renew stale work after a stall');
    fast();
    assert.strictEqual(live.length, 3, 'successful instrument work renews a delayed pulse');
    beat();
    assert.strictEqual(live.length, 3, 'pulse does not duplicate the opportunistic renewal');
    vehicle.freshSpeed = false;
    beat();
    beat();
    assert.deepStrictEqual(live, [true, true, true, false]);
    vehicle.freshSpeed = true;
    d.tick();
    cr.emit('layer', d._texts.speed.ref, 'suspended');
    beat();
    assert.deepStrictEqual(live.slice(-2), [true, false]);
    cr.showAll();
    d.tick();
    cr.emit('disconnected');
    beat();
    assert.deepStrictEqual(live.slice(-2), [true, false]);
    d.stop();
    assert.strictEqual(timers.intervals.length, 0);
});

test('dashboard: bounded timing summary on live messages and no repeated text measurement', () => {
    const timers = fakeTimers(), vehicle = fakeVehicle(), cr = new FakeCr(), reports = [];
    let now = 0, writes = 0;
    vehicle.now = () => now;
    vehicle.pollPower = () => { now += 3; };
    vehicle.r.speed = { value: 21, at: 0 };
    vehicle.r.powerKw = { value: 12, at: 0 };
    const control = { connectedRender: () => true, renderStatus: { target: 'panel', state: 'showing' },
        holdRender() {}, sendDash(on, cover, stats) { if (stats) reports.push(stats); } };
    const d = new Dashboard({ control, vehicle, makeRender: () => cr, makeFont: fakeFont, makeText: fakeText,
        now: () => now, setInterval: timers.setInterval, clearInterval: timers.clearInterval, cover: fakeCover() });
    d.start();
    cr.showAll();
    d.tick();
    for (const t of Object.values(d._texts)) {
        const set = t.set;
        t.set = function (text) { ++writes; now += 1; return set.call(this, text); };
    }
    const [fast, beat] = timers.intervals.map((t) => t.fn);
    for (let i = 1; i <= 150; ++i) {
        now = i * 100 + (i >= 51 ? 250 : 0);
        vehicle.r.speed = { value: i < 60 ? 21 : 22, at: now - 10 };
        vehicle.r.powerKw = { value: 12, at: now - 30 };
        fast();
        if (i % 3 === 0) beat();
    }
    assert.strictEqual(writes, 1, 'only the changed speed text is measured again');
    assert.strictEqual(reports.length, 1);
    assert.ok(reports[0].length <= 300);
    assert.ok(/ticks=150 lag_max=250 late50=1 tx_max=550 poll_max=3/.test(reports[0]), reports[0]);
    assert.ok(/speed=150\/1\/10\/1000\/11 kw=150\/0\/33\/0\/0/.test(reports[0]), reports[0]);
    d.stop();
});

test('dashboard: speed follows the latest reading every 100 ms even at constant power', () => {
    const timers = fakeTimers(), vehicle = fakeVehicle(), cr = new FakeCr(), live = [];
    vehicle.r = { speed: { value: 40 }, powerKw: { value: 15 } };
    const control = { connectedRender: () => true, renderStatus: { target: 'panel', state: 'showing' },
        holdRender() {}, sendDash(on) { live.push(on); } };
    const d = new Dashboard({ control, vehicle, makeRender: () => cr, makeFont: fakeFont, makeText: fakeText,
        setInterval: timers.setInterval, clearInterval: timers.clearInterval, cover: fakeCover() });
    d.start();
    cr.showAll();
    const timer = timers.intervals[0], speed = d._texts.speed;
    const sample = (value) => {
        vehicle.r.speed = { value };
        timer.fn();
        assert.strictEqual(vehicle.r.speed.value, value, 'raw data unchanged');
        return cr.layers[speed.ref].text;
    };
    assert.strictEqual(timer.ms, 100);
    assert.deepStrictEqual([40.51, 40.49, 40.53, 40.39, 42].map(sample), ['41', '41', '41', '40', '42']);
    assert.deepStrictEqual(live, [true]);
    assert.strictEqual(sample(23), '23', 'no easing through a large drop');
    assert.strictEqual(sample(0.6), '1');
    assert.strictEqual(sample(0.45), '0', 'no hysteresis at standstill');
    assert.strictEqual(sample(0), '0');
    assert.strictEqual(sample(50), '50');
    timers.intervals.find((t) => t.ms === 300).fn();
    vehicle.freshSpeed = false;
    assert.strictEqual(sample(50), '--');
    assert.strictEqual(sample(50), '--');
    assert.deepStrictEqual(live, [true, true, false], 'withdraw full-screen permission once on expiry');
    vehicle.freshSpeed = true;
    assert.strictEqual(sample(49.49), '49', 'no old digit after recovery');
    assert.strictEqual(sample(49.5), '50');
    assert.strictEqual(sample(49.48), '50', 'full and intermediate ticks agree');
    control.renderStatus.state = 'hidden';
    assert.strictEqual(sample(51), '50', 'no intermediate writes while hidden');
    d.tick();
    control.renderStatus.state = 'showing';
    vehicle.r.speed = { value: 50.48 };
    d.tick();
    assert.strictEqual(cr.layers[speed.ref].text, '50', 'no remembered digit after hiding');
    d.stop();
});

test('dashboard: a delayed power poll cannot hold back the newest speed', () => {
    const timers = fakeTimers(), vehicle = fakeVehicle(), cr = new FakeCr();
    vehicle.r = { speed: { value: 30 }, powerKw: { value: 10 } };
    let speedAtPoll = null, d;
    vehicle.pollPower = () => { speedAtPoll = cr.layers[d._texts.speed.ref].text; };
    const control = { connectedRender: () => true, renderStatus: { target: 'panel', state: 'showing' },
        holdRender() {}, sendDash() {} };
    d = new Dashboard({ control, vehicle, makeRender: () => cr, makeFont: fakeFont, makeText: fakeText,
        setInterval: timers.setInterval, clearInterval: timers.clearInterval, cover: fakeCover() });
    d.start();
    cr.showAll();
    d.tick();
    vehicle.r.speed = { value: 87 };
    timers.intervals.find((t) => t.ms === 100).fn();
    assert.strictEqual(speedAtPoll, '87');
    d.stop();
});

test('dashboard: intermediate power refresh changes kW, colour and bar only while shown', () => {
    const timers = fakeTimers(), vehicle = fakeVehicle(), cr = new FakeCr();
    let full = 0, power = 0, live = 0;
    vehicle.poll = () => { ++full; };
    vehicle.pollPower = () => { ++power; };
    vehicle.r = { speed: { value: 40 }, powerKw: { value: 15 }, consumption: { value: 18 } };
    const control = { connectedRender: () => true, renderStatus: { target: 'panel', state: 'showing' },
        holdRender() {}, sendDash() { ++live; } };
    const d = new Dashboard({ control, vehicle, makeRender: () => cr, makeFont: fakeFont, makeText: fakeText,
        setInterval: timers.setInterval, clearInterval: timers.clearInterval, cover: fakeCover(), language: () => 'pt' });
    d.start();
    const timer = timers.intervals[0], text = (key) => cr.layers[d._texts[key].ref];
    assert.strictEqual(timer.ms, 100);
    cr.showAll();
    vehicle.r.powerKw.value = -25;
    vehicle.r.consumption.value = 19;
    timer.fn();
    assert.strictEqual(text('power').text, '0,0 kW', 'pass through zero before regeneration');
    assert.notDeepStrictEqual(text('power').color, REGEN);
    assert.deepStrictEqual(cr.layers[d._bars.power].uniforms.u_level, [powerLevel(0)]);
    assert.strictEqual(text('consumption').text, '18,0');
    assert.deepStrictEqual([full, power, live], [1, 1, 0]);
    for (const [kw, shown] of [[-25, -15], [-25, -25], [-24.2, -24.8]]) {
        vehicle.r.powerKw.value = kw;
        timer.fn();
        assert.strictEqual(text('power').text, shown.toFixed(1).replace('.', ',') + ' kW');
        assert.deepStrictEqual(text('power').color, REGEN);
        assert.deepStrictEqual(cr.layers[d._bars.power].uniforms.u_level, [powerLevel(shown)]);
    }
    assert.deepStrictEqual([full, power, live], [1, 4, 0]);
    assert.strictEqual(text('consumption').text, '18,0');
    timer.fn();
    assert.strictEqual(text('consumption').text, '19,0');
    assert.deepStrictEqual([full, power, live], [2, 4, 1]);
    delete vehicle.r.powerKw;
    vehicle.r.power = { value: 40 };
    timer.fn();
    assert.strictEqual(text('power').text, '84,0 kW', 'needle fallback');
    assert.deepStrictEqual([full, power, live], [2, 5, 1]);
    let updates = 0;
    const set = d._texts.power.set;
    d._texts.power.set = function (value) { ++updates; return set.call(this, value); };
    for (let i = 0; i < 3; ++i) timer.fn();
    assert.strictEqual(updates, 0, 'unchanged power skips intermediate text updates');
    timer.fn();
    assert.strictEqual(live, 1, 'a full update does not duplicate the heartbeat');
    timers.intervals.find((t) => t.ms === 300).fn();
    assert.deepStrictEqual([full, power, live], [3, 8, 2], 'two full updates and eight fast updates per second');
    control.renderStatus.state = 'hidden';
    timer.fn();
    assert.strictEqual(power, 8, 'no intermediate poll after hide');
    d.stop();
    assert.strictEqual(timers.intervals.length, 0);
});

test('dashboard: smooth power uses one bar animation, settles and resets on gaps or lost readings', () => {
    const cr = new FakeCr(), vehicle = fakeVehicle(), moves = [], stops = [];
    let now = 0;
    cr.animate = (ref, opts) => { moves.push({ ref, opts }); return 7; };
    cr.stop = (ref, anim) => stops.push([ref, anim]);
    const control = { connectedRender: () => true, renderStatus: { target: 'panel', state: 'showing' }, sendDash() {} };
    const d = new Dashboard({ control, vehicle, makeRender: () => cr, makeFont: fakeFont, makeText: fakeText,
        now: () => now, cover: fakeCover() });
    const sample = (value, dt = 100) => {
        now += dt;
        vehicle.r.powerKw = value === null ? null : { value };
        d.tick();
        return cr.layers[d._texts.power.ref].text;
    };
    assert.strictEqual(sample(0), '0.0 kW');
    const bar = d._bars.power;
    assert.strictEqual(moves.length, 0, 'first sample has no invented starting point');
    assert.strictEqual(sample(40), '10.0 kW');
    assert.strictEqual(vehicle.r.powerKw.value, 40, 'display filter leaves the vehicle reading alone');
    assert.strictEqual(sample(40), '30.0 kW');
    assert.strictEqual(sample(40), '40.0 kW');
    assert.strictEqual(moves.length, 3);
    [10, 30, 40].forEach((end, i) => {
        const { ref, opts } = moves[i];
        assert.strictEqual(ref, bar);
        assert.strictEqual(opts.property, 'uniform');
        assert.strictEqual(opts.name, 'u_level');
        assert.deepStrictEqual(opts.keys, [[0, powerLevel([0, 10, 30][i])], [100, powerLevel(end)]]);
        if (i) assert.strictEqual(opts.anim, 7, 'replace the same animation');
    });
    assert.strictEqual(sample(40), '40.0 kW');
    assert.strictEqual(moves.length, 3, 'no animation for steady power');
    assert.strictEqual(sample(-20), '0.0 kW');
    assert.strictEqual(sample(-20), '-5.0 kW');
    assert.strictEqual(sample(-20), '-20.0 kW');
    assert.strictEqual(sample(20), '0.0 kW');
    assert.strictEqual(sample(null), ' ');
    assert.deepStrictEqual(stops[stops.length - 1], [bar, 7]);
    assert.deepStrictEqual(cr.layers[bar].uniforms.u_level, [-1]);
    assert.strictEqual(sample(30), '30.0 kW');
    assert.strictEqual(sample(-50, 1000), '-50.0 kW');
    control.renderStatus.state = 'hidden';
    sample(20);
    control.renderStatus.state = 'showing';
    assert.strictEqual(sample(10), '10.0 kW');
    cr.animate = () => 0;
    assert.strictEqual(sample(30), '15.0 kW');
    assert.deepStrictEqual(cr.layers[bar].uniforms.u_level, [powerLevel(15)], 'static fallback');
    cr.animate = () => 8;
    assert.strictEqual(sample(30), '25.0 kW');
    cr.emit('refused', 'animate', bar, 'unavailable');
    assert.deepStrictEqual(cr.layers[bar].uniforms.u_level, [powerLevel(25)]);
    assert.strictEqual(sample(30), '30.0 kW');
    assert.deepStrictEqual(cr.layers[bar].uniforms.u_level, [powerLevel(30)]);
    cr.emit('disconnected');
    assert.strictEqual(sample(-15), '-15.0 kW', 'no replay of old power on reconnect');
});

test('eDrive: asked while on the panel (its other askers kept), its charge and range used while fresh', () => {
    const { EdriveShare, FRESH_MS } = require('../src/edrive_share.js');
    const dir = fs.mkdtempSync(require('path').join(require('os').tmpdir(), 'edrive-'));
    const shared = dir + '/shared.json', wanted = dir + '/wanted.json';
    let now = 100000;
    const infos = [];
    const e = new EdriveShare({ now: () => now, shared, wanted, log: { info: (m) => infos.push(m), warn: (m) => infos.push(m) } });
    e.poll(false);
    assert.ok(!fs.existsSync(wanted), 'not asked off the panel');
    assert.strictEqual(e.soc(), null);
    assert.ok(infos.some((m) => /nothing shared by eDrive/.test(m)), 'no eDrive: said once');
    /* Cluster functions asking for the power: kept */
    fs.writeFileSync(wanted, JSON.stringify({ t: now - 1000, power: true }));
    now += 1000;
    e.poll(true);
    const w = JSON.parse(fs.readFileSync(wanted, 'utf8'));
    assert.deepStrictEqual(w, { t: now, power: true, soc: true }, 'asked for the charge and the power, the other ask kept');
    assert.strictEqual(fs.statSync(wanted).mode & 0o777, 0o644, 'eDrive can read it');
    fs.writeFileSync(wanted, JSON.stringify({ t: now - 5000, power: true }));
    now += 1000;
    e.poll(true);
    assert.deepStrictEqual(JSON.parse(fs.readFileSync(wanted, 'utf8')), { t: now, soc: true, power: true }, 'a stale ask not kept');
    fs.writeFileSync(wanted, JSON.stringify({ t: now + 60000, other: true }));
    now += 1000;
    e.poll(true);
    assert.deepStrictEqual(JSON.parse(fs.readFileSync(wanted, 'utf8')), { t: now, soc: true, power: true }, 'an ask from the future (the clock set back) not kept');
    /* eDrive started with the car: the charge, no range */
    fs.writeFileSync(shared, JSON.stringify({ t: now, kw: null, soc: 87.4, rangeKm: null }));
    now += 1000;
    e.poll(true);
    assert.deepStrictEqual(e.soc(), { value: 87.4, at: now - 1000 });
    assert.strictEqual(e.range(), null);
    /* opened: the range too */
    fs.writeFileSync(shared, JSON.stringify({ t: now, soc: 87, rangeKm: 310 }));
    now += 1000;
    e.poll(true);
    assert.strictEqual(e.range().value, 310);
    assert.strictEqual(e.power(), null, 'no power shared: none');
    fs.writeFileSync(shared, JSON.stringify({ t: now, soc: 87, rangeKm: 310, kw: -23.4 }));
    now += 1000;
    e.poll(true);
    assert.strictEqual(e.power().value, -23.4, 'recuperating');
    now += 2500;
    assert.strictEqual(e.power(), null, 'the power stale after 3 s');
    assert.strictEqual(e.soc().value, 87, 'the charge still fresh');
    now += FRESH_MS + 1;
    assert.strictEqual(e.soc(), null, 'stale: none');
    fs.writeFileSync(shared, JSON.stringify({ t: now, soc: 140, rangeKm: -3 }));
    now += 1000;
    e.poll(true);
    assert.ok(e.soc() === null && e.range() === null, 'out of range: none');
    fs.writeFileSync(shared, '{"t":');
    now += 1000;
    e.poll(true);
    assert.strictEqual(e.soc(), null, 'half written: nothing thrown');
    /* VehicleData: eDrive's charge as the battery, its range before the car's */
    const v = new vd.VehicleData({ someip: fakeSomeip({}), edrive: { poll() {}, soc: () => ({ value: 87, at: 1 }), range: () => null } });
    v._readings.range = { value: 229, at: 1 };
    assert.strictEqual(v.reading('battery').value, 87);
    assert.strictEqual(v.reading('range').value, 229, "the car's range while eDrive has none");
    const v2 = new vd.VehicleData({ someip: fakeSomeip({}), edrive: { poll() {}, soc: () => null, range: () => ({ value: 310, at: 1 }) } });
    v2._readings.range = { value: 229, at: 1 };
    assert.strictEqual(v2.reading('range').value, 310, "eDrive's range first");
    assert.strictEqual(v2.reading('battery'), null);
    assert.strictEqual(batteryText(v.reading('battery')), '87 %');
    /* the power: eDrive's kW first, else the needle's estimate */
    assert.strictEqual(powerText({ value: 40 }, { value: -23.4 }), '-23,4 kW');
    assert.ok(powerRegen(null, { value: -23.4 }) && !powerRegen(null, { value: 12 }));
    assert.strictEqual(powerText(null, { value: 0.4 }), '0,4 kW');
    assert.strictEqual(powerText({ value: 40 }, null), '84,0 kW');
    assert.strictEqual(powerText(null, null), ' ');
    const v3 = new vd.VehicleData({ someip: fakeSomeip({}), edrive: { poll() {}, soc: () => null, range: () => null, power: () => ({ value: 55, at: 1 }) } });
    assert.strictEqual(v3.reading('powerKw').value, 55);
    assert.strictEqual(new vd.VehicleData({ someip: fakeSomeip({}) }).reading('powerKw'), null);
    fs.rmSync(dir, { recursive: true, force: true });
});

test('dashboard: nothing drawn or sent while the map is not on the panel; the render held while the page is hidden',
    async (render) => {
        render._set('showing', 'map', 'p', null);
        const { control, vehicle, crs, d, dash } = dashRig(render);
        d.start();
        assert.strictEqual(vehicle.started, 1);
        await until('render held', () => control.connectedRender() && control.renderStatus);
        d.tick();
        assert.strictEqual(crs.length, 0, 'nothing drawn');
        assert.deepStrictEqual(dash(), [], 'nothing sent');
        /* the page opens and closes: the render's socket stays */
        control.open();
        control.close();
        assert.ok(control.connectedRender(), 'still connected');
        assert.ok(control.renderStatus, 'its status kept');
        d.stop();
        assert.ok(!control.connectedRender(), 'stop lets it go');
        assert.strictEqual(vehicle.stopped, 1);
    });

test('dashboard: long tracks replace the previous song on iDrive without String.trimEnd', () => {
    const vehicle = fakeVehicle(), cr = new FakeCr(), cover = fakeCover();
    const control = { connectedRender: () => true, renderStatus: { target: 'panel', state: 'showing' }, sendDash() {} };
    const d = new Dashboard({ control, vehicle, makeRender: () => cr, makeFont: fakeFont, makeText: fakeText, cover });
    vehicle.r.speed = { value: 40 };
    vehicle.r.song = { value: 'Old track\nOld artist' };
    d.tick();
    const text = (key) => cr.layers[d._song[key].ref].text;
    assert.strictEqual(text('title'), 'Old track');
    const title = 'A very long title that will never fit in the box';
    const artist = 'Another artist name longer than will fit';
    vehicle.r.song = { value: [title, artist, artist, '/new.jpg'].join('\n') };
    vehicle.r.progress = { value: { pos: 2, total: 184 } };
    const trimEnd = String.prototype.trimEnd;
    try {
        String.prototype.trimEnd = undefined;
        d.tick();
    } finally {
        String.prototype.trimEnd = trimEnd;
    }
    assert.match(text('title'), /^A very long.*\S\u2026$/);
    assert.match(text('artist'), /^Another artist.*\S\u2026$/);
    assert.deepStrictEqual(cover.wants[cover.wants.length - 1], ['/new.jpg', title + '\n' + artist]);
    assert.strictEqual(text('time'), '0:02 / 3:04');
    vehicle.r.song = { value: 'Next track\nNext artist' };
    d.tick();
    assert.strictEqual(text('title'), 'Next track');
});

test('dashboard: the song in the left box under the speed, shown only with a song, never holding the map back; the mode and the odometer in the band',
    async (render) => {
        render._set('showing', 'panel', 'p', null);
        const { control, vehicle, crs, d, dash, cover } = dashRig(render);
        vehicle.r.speed = { value: 50 };
        d.start();
        await until('status', () => control.renderStatus && control.renderStatus.state === 'showing');
        d.tick();
        const cr = crs[0];
        const refs = Object.keys(cr.layers);
        const songRefs = refs.slice(BOXES.length + 4 + ITEMS.length, BOXES.length + 4 + ITEMS.length + 9);
        assert.strictEqual(songRefs.length, 9);
        const [note, pic, artist, title, bar, time, mode, odoLabel, odo] = songRefs.map((r) => cr.layers[r]);
        songRefs.splice(6);
        /* the driving mode in the band: shown only with a mode the car names */
        assert.ok(mode.kind === 'text' && mode.visible === false && mode.align === 'right');
        assert.ok(bar.kind === 'effect' && time.kind === 'text');
        const inBox = (l) => l.x >= LEFT.x && l.y >= LEFT.y && l.x + l.w <= LEFT.x + LEFT.w && l.y + l.h <= LEFT.y + LEFT.h;
        assert.ok([note, pic, artist, title, bar, time].every(inBox), 'the song inside the left box');
        assert.ok(SONG_LINE.y < SONG.y && SONG_LINE.y > ITEMS.find((i) => i.key === 'speedUnit').rect.y + 36, 'under a line under km/h');
        assert.strictEqual(pic.kind, 'image');
        assert.deepStrictEqual([pic.x, pic.y, pic.w, pic.h, pic.iw, pic.ih], [SONG.x, SONG.y, SONG_COVER, SONG_COVER, SONG_COVER, SONG_COVER]);
        assert.ok(title.x >= pic.x + pic.w + 8 && artist.x === title.x && title.x + title.w === SONG_RIGHT, 'the cover before the lines');
        assert.ok(artist.y < title.y && artist.y >= SONG.y && title.y + SONG_TEXT_H <= SONG.y + SONG_COVER, 'the artist above the title, by the cover');
        assert.ok(note.x >= pic.x && note.x + note.w <= pic.x + pic.w, 'the note in the cover\'s place');
        assert.ok(bar.y >= pic.y + pic.h && time.y >= pic.y + pic.h - 2 && time.x + time.w === SONG_RIGHT, 'the time row under the cover');
        assert.ok(songRefs.every((r) => cr.layers[r].visible === false), 'no song: none');
        assert.ok(odoLabel.visible === false && odo.visible === false && odoLabel.text === 'ODO', 'no odometer: none');
        assert.strictEqual(note.text, '\u266a');
        cr.showAll();
        d.tick();
        await until('live', () => dash().length === 1);
        assert.strictEqual(d.live, true, 'live without a song');
        vehicle.r.song = { value: 'Evidências\nChitãozinho & Xororó\nChitãozinho & Xororó\n/tmp/mediaramdisk_hu/covers/c.jpg' };
        d.tick();
        assert.ok([note, title, artist].every((l) => l.visible === true), 'shown with a song');
        assert.ok(bar.visible === false && time.visible === false, 'no time: no bar');
        /* the song's time: the bar and the time under the cover */
        vehicle.r.progress = { value: { pos: 83, total: 225 } };
        d.tick();
        assert.ok(bar.visible === true && time.visible === true);
        assert.strictEqual(time.text, '1:23 / 3:45');
        const pg = songProgressLayout(songLayout(vehicle.r.song), vehicle.r.progress.value);
        assert.deepStrictEqual(bar.uniforms.u_pos, [83 / 225]);
        assert.deepStrictEqual(bar.uniforms.u_level, [pg.barLevel]);
        /* the odometer: "ODO" and the km centred in the band together */
        vehicle.r.odometer = { value: 24318 };
        d.tick();
        assert.ok(odoLabel.visible === true && odo.visible === true && odo.text === '24,318 km', 'the odometer, grouped as the language (en) does');
        assert.ok(odoLabel.x < odo.x && odoLabel.x < ODO_MID && odo.x < ODO_MID, 'ODO, then the km, round the band\'s middle');
        const x0 = odoLabel.x;
        vehicle.r.odometer = { value: 1024318 };
        d.tick();
        assert.ok(odo.text === '1,024,318 km' && odoLabel.x < x0, 'a longer one: moved left to stay centred');
        delete vehicle.r.odometer;
        d.tick();
        assert.ok(odoLabel.visible === false && odo.visible === false, 'none again: hidden');
        delete vehicle.r.progress;
        vehicle.r.driveMode = { value: 'ECO PRO' };
        d.tick();
        assert.ok(mode.visible === true && mode.text === 'ECO PRO' && mode.color === MODE_COLORS['ECO PRO']);
        vehicle.r.driveMode = { value: 'SPORT' };
        d.tick();
        assert.ok(mode.text === 'SPORT' && mode.color === MODE_COLORS.SPORT);
        delete vehicle.r.driveMode;
        d.tick();
        assert.strictEqual(mode.visible, false, 'no mode: none');
        assert.ok(bar.visible === false && time.visible === false, 'no time again: no bar');
        assert.strictEqual(pic.visible, false, 'no cover yet: the note');
        assert.deepStrictEqual(cover.wants[cover.wants.length - 1], ['/tmp/mediaramdisk_hu/covers/c.jpg', 'Evidências\nChitãozinho & Xororó']);
        /* the cover read: sent once, shown in the note's place */
        cover.art = { rgba: Buffer.alloc(SONG_COVER * SONG_COVER * 4, 7), version: 1 };
        d.tick();
        d.tick();
        assert.strictEqual(pic.sent, 1, 'sent once');
        assert.strictEqual(pic.pixels, cover.art.rgba);
        assert.ok(pic.visible === true && note.visible === false, 'the cover, not the note');
        cover.art = { rgba: Buffer.alloc(SONG_COVER * SONG_COVER * 4, 9), version: 2 };
        d.tick();
        assert.strictEqual(pic.sent, 2, 'a new cover sent');
        cover.art = null;
        d.tick();
        assert.ok(pic.visible === false && note.visible === true, 'no cover (another song): the note again');
        assert.strictEqual(title.text, 'Evidências');
        assert.strictEqual(artist.text, 'Chitãozinho & Xororó');
        assert.strictEqual(title.y, SONG_BOTTOM_Y);
        d.tick();
        assert.strictEqual(d.live, true, 'the song layers not shown yet: still live');
        vehicle.r.song = { value: 'Sem artista\n' };
        d.tick();
        assert.strictEqual(title.text, 'Sem artista');
        assert.strictEqual(artist.text, '');
        assert.strictEqual(title.y, SONG_ONE_Y, 'one line: in the middle');
        delete vehicle.r.song;
        d.tick();
        assert.ok(songRefs.every((r) => cr.layers[r].visible === false), 'no song: hidden again');
        assert.deepStrictEqual(cover.wants[cover.wants.length - 1], [null, null], 'no song: no cover wanted');
        /* the map not shown: hidden even with a song */
        vehicle.r.song = { value: 'A\nB' };
        render._set('starting', 'panel', null, null);
        await until('not showing', () => control.renderStatus.state !== 'showing');
        d.tick();
        assert.ok(songRefs.every((r) => cr.layers[r].visible === false), 'hidden with the readouts');
        d.stop();
    });

test('the song\'s time: progressOf by names, in s or ms; m:ss; the row inside the box, the bar at least its least, steady while the time runs', () => {
    assert.strictEqual(vd.progressOf({ elapsedTime: 83, totalTime: 225 }), '83/225');
    assert.strictEqual(vd.progressOf({ position: 83500, duration: 225000 }), '83/225', 'in ms');
    assert.strictEqual(vd.progressOf({ current: '1:23', total: '3:45' }), '83/225', 'as m:ss');
    assert.strictEqual(vd.progressOf({ trackProgress: { value: 10, max: 200 } }), '10/200');
    assert.strictEqual(vd.progressOf({ position: 83 }), null, 'no length');
    assert.strictEqual(vd.progressOf({ position: 300, duration: 225 }), null, 'past the length');
    assert.strictEqual(vd.progressOf({ position: 0, duration: 0 }), null);
    assert.strictEqual(vd.progressOf(null), null);
    assert.strictEqual(songTime(83), '1:23');
    assert.strictEqual(songTime(5), '0:05');
    assert.strictEqual(songTime(3725), '1:02:05');
    const l = songLayout({ value: 'A\nB\nB' });
    const a = songProgressLayout(l, { pos: 3, total: 225 }), b = songProgressLayout(l, { pos: 224, total: 225 });
    assert.ok(a.barLevel === b.barLevel, 'steady while the time runs');
    const end = (g) => SONG_BAR.x + g.barLevel * SONG_BAR.w - 6;   /* the bar's end on the panel */
    assert.ok(end(a) - SONG.x >= 150, 'the bar long enough');
    const time = (t) => Array.from(t).reduce((n, c) => n + require('../src/dash_font_inter.js').TEXT.glyphs.find((g) => g.char === c).advance, 0) * SONG_TIME_H / 40;
    assert.ok(SONG_RIGHT - time('3:45 / 3:45') - end(a) >= 10, 'the bar ends before the time');
    const hour = songProgressLayout(l, { pos: 1, total: 3725 });
    assert.ok(SONG_RIGHT - time('1:02:05 / 1:02:05') - end(hour) >= 10 && end(hour) < end(a), 'shorter for a longer time');
    assert.strictEqual(songProgressLayout(l, null), null);
    assert.strictEqual(songProgressLayout(null, { pos: 1, total: 2 }), null);
    assert.ok(SONG_TIME_Y + SONG_TIME_H <= LEFT.y + LEFT.h - 2 && SONG_BAR.y + SONG_BAR.h <= LEFT.y + LEFT.h - 2, 'the row inside the box');
    assert.ok(SONG_BAR.y >= SONG.y + SONG_COVER && SONG_TIME_Y >= SONG.y + SONG_COVER - 2, 'under the cover');
    assert.ok(SONG_BAR.x + SONG_BAR.w <= LEFT.x + LEFT.w, 'the bar\'s layer inside the box');
    /* GLSL ES 1.00 has no int to float: every number a float (a bar's half height was 7, not 7.0) */
    const { songBarFs, powerBarFs } = require('../src/dashboard.js');
    [songBarFs(SONG_BAR.w, SONG_BAR.h), songBarFs(528, 15), powerBarFs(POWER_BAR.w, POWER_BAR.h)].forEach((fs) =>
        assert.ok(!/(float \w+=|vec\d\(|mix\(|[-+*\/<>,]\s*)-?\d+(?![\d.])/.test(fs.replace(/vec[234]|mat\d/g, 'V')), fs));
});

test('accShown: on or standby with a set speed of 5-250 km/h, or none known (the icon alone); else nothing', () => {
    assert.deepStrictEqual(accShown({ value: { state: 'on', speed: 110 } }), { speed: '110', on: true });
    assert.deepStrictEqual(accShown({ value: { state: 'on', speed: null } }), { speed: null, on: true });
    assert.deepStrictEqual(accShown({ value: { state: 'standby' } }), { speed: null, on: false });
    assert.deepStrictEqual(accShown({ value: { state: 'standby', speed: 89.6 } }), { speed: '90', on: false });
    [null, { value: null }, { value: 110 }, { value: { state: 'off', speed: 110 } }, { value: { state: 'off' } },
        { value: { state: 'on', speed: 0 } }, { value: { state: 'on', speed: 300 } }, { value: { state: 'on', speed: NaN } },
        { value: { state: 'on', speed: '110' } }].forEach((r) => assert.strictEqual(accShown(r), null, JSON.stringify(r)));
    assert.ok(!/[^.0-9]\d+[^.0-9\d]/.test(ACC_ICON_FS.replace(/vec[234]|\d+\.\d+/g, '')), 'GLSL ES 1.00: every number a float');
});

test('dashboard: the cruise control in the left box between km/h and the song, centred, green on, grey standby, none off', async (render) => {
    render._set('showing', 'panel', 'p', null);
    const { control, vehicle, crs, d, timers } = dashRig(render);
    vehicle.r.speed = { value: 50 };
    d.start();
    await until('status', () => control.renderStatus && control.renderStatus.state === 'showing');
    d.tick();
    const cr = crs[0];
    const refs = Object.keys(cr.layers);
    const [icon, unit, speed] = refs.slice(-3).map((r) => cr.layers[r]);
    assert.ok(icon.kind === 'effect' && icon.fs === ACC_ICON_FS && icon.w === ACC_ICON_W && icon.h === ACC_ICON_H);
    assert.ok(speed.kind === 'text' && unit.kind === 'text' && unit.text === 'km/h');
    assert.ok([icon, speed, unit].every((l) => l.visible === false), 'none off');
    vehicle.r.acc = { value: { state: 'on', speed: 110 } };
    cr.showAll();
    d.tick();
    assert.ok([icon, speed, unit].every((l) => l.visible === true), 'shown on');
    assert.ok(speed.text === '110' && speed.color === ACC_ON && icon.uniforms.u_on[0] === 1);
    const unitY = ITEMS.find((i) => i.key === 'speedUnit').rect.y + 36;
    [icon, speed, unit].forEach((l) => assert.ok(l.x >= LEFT.x + 20 && l.x + Math.min(l.w, 60) <= LEFT.x + LEFT.w - 20 &&
        l.y >= unitY && l.y + l.h <= SONG_LINE.y, 'between km/h and the song\'s line: ' + JSON.stringify([l.x, l.y, l.w, l.h])));
    assert.ok(icon.x < speed.x && speed.x < unit.x, 'icon, speed, km/h');
    const left = icon.x - LEFT.x, right = LEFT.x + LEFT.w - (unit.x + 'km/h'.length * 26 * 0.55);
    assert.ok(Math.abs(left - right) <= 1, 'centred: ' + left + ' ' + right);
    vehicle.r.acc = { value: { state: 'standby', speed: 90 } };
    timers.intervals.find((t) => t.ms === 100).fn();
    assert.ok(speed.text === '90' && speed.color === LABEL && icon.uniforms.u_on[0] === 0 && icon.visible === true,
        'grey standby on the fast notification path');
    vehicle.r.acc = { value: { state: 'on', speed: null } };
    d.tick();
    assert.ok(icon.visible === true && speed.visible === false && unit.visible === false && icon.uniforms.u_on[0] === 1,
        'no set speed known: the icon alone, green');
    assert.strictEqual(icon.x, Math.round(LEFT.x + (LEFT.w - ACC_ICON_W) / 2), 'the icon alone centred');
    vehicle.r.acc = { value: { state: 'standby', speed: null } };
    d.tick();
    assert.ok(icon.visible === true && speed.visible === false && icon.uniforms.u_on[0] === 0, 'the icon alone, grey');
    vehicle.r.acc = { value: { state: 'off', speed: 90 } };
    d.tick();
    assert.ok([icon, speed, unit].every((l) => l.visible === false), 'none off again');
    assert.strictEqual(d.live, true, 'never holding the map back');
    d.stop();
});

test('VehicleData: the cruise control from the driver assistance, none until it says so', () => {
    const v = new vd.VehicleData({});
    assert.strictEqual(v.reading('acc'), null);
});

test('accOf: the longitudinal guidance as an iX3 sent it (2026-12-20): state and nibble-packed set speed, else icon only', () => {
    const lg = (xcc, req, fn, raw) => ({ cRCDisplayDriverAssistenceSystemLongitudinalGuidance: 246, displayXCC: xcc,
        activeFunctionDriverAssistenceSystemLDM: fn || 'XCC_AKTIV', displaySLD: 0, statusISA2: 'ISA_NICHT_AKTIV',
        displayGapChoice: 6, displayRequestSpeed: req, valueRequestSpeed: raw === undefined ? 0x602 : raw });
    assert.deepStrictEqual(vd.accOf(lg(40, 11, null, 0x604)), { state: 'on', speed: 70 }, 'regulating (11)');
    assert.deepStrictEqual(vd.accOf(lg(44, 10, null, 0xc03)), { state: 'on', speed: 60 }, 'regulating (10)');
    assert.deepStrictEqual(vd.accOf(lg(32, 6, null, 0x703)), { state: 'standby', speed: 55 }, 'standby (6)');
    assert.strictEqual(vd.accOf(lg(32, 6, null, 0x703)), vd.accOf(lg(32, 6, null, 0x703)), 'the same object while nothing changed');
    assert.strictEqual(vd.accOf(lg(0, 2, 'KEINE_LAENGSDYNAMIKFUNKTION_AKTIV')), null, 'off');
    assert.strictEqual(vd.accOf(lg(4095, 15, 'SIGNAL_UNBEFUELLT')), null, 'no signal');
    assert.strictEqual(vd.accOf(null), null);
    assert.deepStrictEqual(vd.accOf({ value: lg(4095, 10, null, 0x203) }), { state: 'on', speed: 50 }, 'wrapped; displayXCC is not speed');
    assert.deepStrictEqual(vd.accOf(lg(90, 10, null, 0x1f02)), { state: 'on', speed: null }, 'non-canonical byte: icon only');
    const s = vd.SIGNALS.find((x) => x.field === 'displayDriverAssistenceSystemLongitudinalGuidance');
    assert.strictEqual(s.decode, vd.accOf);
    assert.deepStrictEqual(accShown({ value: vd.accOf(lg(44, 10, null, 0xc03)) }), { speed: '60', on: true }, 'shown green with speed');
    assert.deepStrictEqual(accShown({ value: vd.accOf(lg(32, 6, null, 0x703)) }), { speed: '55', on: false }, 'shown grey with speed');
    /* its note: one line, without the counters and valueRequestSpeed */
    const shown = s.shape(lg(40, 11));
    assert.ok(!('valueRequestSpeed' in shown) && !('cRCDisplayDriverAssistenceSystemLongitudinalGuidance' in shown) && shown.displayXCC === 40);
    assert.ok(JSON.stringify(shown).length <= 220, JSON.stringify(shown).length);
    assert.ok(s.noteMs <= 1000);
    const t = vd.SIGNALS.find((x) => x.field === 'displayDriverAssistanceLongitudinal');
    assert.ok(t && t.iface === vd.TRAFFIC_SIGNS && t.noteMs <= 1000, 'the traffic signs\' longitudinal assistance noted');
});

test('odometerSupremeOf: MileageSupreme in metres, as an iX3 sent it (2026-12-12), whole km', () => {
    assert.strictEqual(vd.odometerSupremeOf({ mileageSupreme: 5109921, qualifierMileageSupreme: 'EVENT_DATA_AVAILABLE' }), 5109);
    assert.strictEqual(vd.odometerSupremeOf({ mileageSupreme: 999, qualifierMileageSupreme: 'EVENT_DATA_AVAILABLE' }), null, 'under 1 km: none');
    assert.strictEqual(vd.odometerSupremeOf({ mileageSupreme: 5109921, qualifierMileageSupreme: 'SIGNAL_UNGUELTIG' }), null, 'not valid: none');
    assert.strictEqual(vd.odometerSupremeOf({ qualifierMileageSupreme: 'EVENT_DATA_AVAILABLE' }), null);
    assert.strictEqual(vd.odometerSupremeOf(null), null);
    assert.strictEqual(vd.SIGNALS.find((x) => x.field === 'mileageSupreme').decode, vd.odometerSupremeOf);
});

test('nerdText: the map\'s fps and KB an update from the render\'s status, with stats on; in every language clear of its neighbours', () => {
    const rs = { perf_stats: 1, map_fps: '9.8', map_kb: 214 };
    assert.strictEqual(nerdText(rs, '.'), '9.8 fps  214 KB/frame');
    assert.strictEqual(nerdText(Object.assign({}, rs, { map_fps: '0.0', map_kb: 0 }), ','), '0,0 fps  0 KB/frame', 'a still map');
    assert.strictEqual(nerdText(Object.assign({}, rs, { perf_stats: 0 }), '.'), '', 'stats off');
    assert.strictEqual(nerdText({ perf_stats: 1 }, '.'), '', 'none yet');
    assert.strictEqual(nerdText(null, '.'), '');
    const i18n = require('../src/i18n.js');
    const text = {};
    interGlyphs('TEXT').glyphs.forEach((g) => { text[g.char] = g; });
    const modeLeft = 1330 - Array.from('COMFORT+').reduce((n, c) => n + text[c].advance, 0) * 37 / 40;
    try {
        require('../src/locales.js').concat([{ code: 'en', hmiLanguages: ['ENGLISCH__UK'] }]).forEach((l) => {
            i18n.setHmiLanguage(l.hmiLanguages[0]);
            const s = nerdText({ perf_stats: 1, map_fps: '30.0', map_kb: 1013 }, decimalMark(l.code));
            assert.ok(Array.from(s).every((c) => text[c]), `${l.code}: every glyph in the font: ${s}`);
            const w = Array.from(s).reduce((n, c) => n + text[c].advance, 0) * 30 / 40;
            assert.ok(w <= NERD_W && ODO_MID - w / 2 >= 600 && ODO_MID + w / 2 <= modeLeft - 20, `${l.code}: ${s} fits (${Math.round(w)} px)`);
        });
    } finally {
        i18n.setHmiLanguage('ENGLISCH__UK');
    }
});

test('odometerOf and odometerText: km by name or alone, plausible only; grouped by the mark the decimal one is not', () => {
    assert.strictEqual(vd.odometerOf(24318), 24318, 'a number alone');
    assert.strictEqual(vd.odometerOf({ mileageSupreme: 24318.7, cRC: 5 }), 24318, 'by name, whole km');
    assert.strictEqual(vd.odometerOf({ alive: 3, data: { valueMileage: 120 } }), 120, 'deeper, a named one before any other');
    assert.strictEqual(vd.odometerOf({ mileage: 30000, unit: 'MILES' }), null, 'miles: none');
    assert.strictEqual(vd.odometerOf({ mileage: 0 }), null, 'zero: none');
    assert.strictEqual(vd.odometerOf({ mileage: 16777215 }), null, 'past 2,000,000: none');
    assert.strictEqual(vd.odometerOf('x'), null);
    assert.strictEqual(vd.odometerOf(null), null);
    assert.strictEqual(odometerText({ value: 24318 }, ','), '24.318 km');
    assert.strictEqual(odometerText({ value: 1234567 }, '.'), '1,234,567 km');
    assert.strictEqual(odometerText({ value: 999 }, ','), '999 km');
    assert.strictEqual(odometerText(null, ','), '');
    /* "ODO" and the widest km in the band's middle, clear of the consumption's unit (to x 588) and the mode (from x 1070) */
    const small = {};
    interGlyphs('SMALL').glyphs.forEach((g) => { small[g.char] = g; });
    const text = {};
    interGlyphs('TEXT').glyphs.forEach((g) => { text[g.char] = g; });
    const w = Array.from('ODO').reduce((n, c) => n + text[c].advance, 0) * ODO_LABEL_H / 40 + 10 +
        Array.from(odometerText({ value: 1999999 }, ',')).reduce((n, c) => n + small[c].advance, 0) * BAND.h / 96 * 38 / 60;
    const modeLeft = 1330 - Array.from('COMFORT+').reduce((n, c) => n + text[c].advance, 0) * 37 / 40;
    assert.ok(ODO_MID - w / 2 >= 640 && ODO_MID + w / 2 <= modeLeft - 40, 'the odometer clear of its neighbours');
    assert.ok(ODO_LABEL_Y >= BAND.y && ODO_LABEL_Y + ODO_LABEL_H <= BAND.y + BAND.h, 'in the band');
});

test('the driving mode: the FES settings name no mode (an iX3 in ECO PRO, 2026-12-12); the switch\'s position does', () => {
    const sig = (f) => vd.SIGNALS.find((x) => x.field === f);
    const strategy = { statusECOFunctionSailingDrivingExperience: 'SIGNAL_UNGUELTIG', statusSportClusterGroupEngineDrivingExperience: 'SPORT__S',
        statusAdjustEngineSoundVehicle: 'MOTORSOUND_FES_ABHAENGIG' };
    assert.strictEqual(sig('statusFESDriveStrategy').decode(strategy), null, 'Sport\'s setting is not the mode');
    assert.strictEqual(sig('statusFESDriveDynamics').decode({ statusSportClusterGroupVerticalDynamicsDrivingExperience: 'STRAFF' }), null);
    assert.strictEqual(sig('statusFESVehicleDynamicSwitchHMI').reading, 'modeSwitch');
    const v = Object.create(vd.VehicleData.prototype);
    v._readings = { modeStrategy: null, modeSwitch: { value: 'ECO PRO' } };
    assert.strictEqual(v.reading('driveMode').value, 'ECO PRO');
    v._readings = { modeSwitch: null };
    assert.strictEqual(v.reading('driveMode'), null, 'no switch position: no mode shown');
});

test('driveModeOf: the mode a value names; none for what names none', () => {
    assert.strictEqual(vd.driveModeOf('SPORT'), 'SPORT');
    assert.strictEqual(vd.driveModeOf({ mode: 'ECO_PRO' }), 'ECO PRO');
    assert.strictEqual(vd.driveModeOf({ fesDriveStrategy: 'EFFICIENT' }), 'ECO PRO');
    assert.strictEqual(vd.driveModeOf({ a: 'COMFORT_PLUS' }), 'COMFORT+');
    assert.strictEqual(vd.driveModeOf(['SPORT_PLUS']), 'SPORT+');
    assert.strictEqual(vd.driveModeOf({ x: 'NOT_SPORT', y: 'COMFORT' }), 'COMFORT');
    assert.strictEqual(vd.driveModeOf({ mode: 3 }), null, 'a number: not known yet');
    assert.strictEqual(vd.driveModeOf(null), null);
    /* in the band, left of the cluster's own gear, on the band's line */
    assert.ok(MODE.x + MODE.w <= 1410 && MODE.x >= 700 && MODE.y >= 624 && MODE.y + MODE.h <= 720);
});

test('VehicleData: the song\'s time on from the last while it went on, to its length; still when it did not', () => {
    let clock = 0;
    const v = new vd.VehicleData({ someip: fakeSomeip({}), now: () => clock });
    const put = (val) => v._put(vd.SIGNALS.find((x) => x.reading === 'progressHmi'), val);
    put({ elapsed: 10, total: 200 });
    assert.deepStrictEqual(v.reading('progress').value, { pos: 10, total: 200 });
    clock += 3000;
    assert.deepStrictEqual(v.reading('progress').value, { pos: 10, total: 200 }, 'one value: still');
    put({ elapsed: 13, total: 200 });
    clock += 2500;
    assert.deepStrictEqual(v.reading('progress').value, { pos: 15, total: 200 }, 'going on: on from it');
    clock += 1000000;
    assert.deepStrictEqual(v.reading('progress').value, { pos: 200, total: 200 }, 'at most its length');
    put({ elapsed: 12, total: 200 });
    clock += 5000;
    assert.deepStrictEqual(v.reading('progress').value, { pos: 12, total: 200 }, 'gone back (paused, sought): still');
    put(null);
    assert.strictEqual(v.reading('progress'), null);
});

test('songLayout: the artist above, the title below, each cut to the room; one line alone; what the font lacks left out; none without a name', () => {
    const h = songLayout({ value: 'A Handful Of Darkness\nAlphaville\nAlphaville\n/c.jpg' });
    assert.deepStrictEqual([h.top, h.bottom, h.cover, h.song], ['Alphaville', 'A Handful Of Darkness', '/c.jpg',
        'A Handful Of Darkness\nAlphaville'], 'as on an iX3 (2026-12-11)');
    const room = SONG_ROOM * 40 / SONG_TEXT_H;   /* the room at the font's own size */
    assert.ok(!h.bottom.endsWith('…'), 'that title whole');
    const hmi = songLayout({ value: 'Alphaville\nStrange Attractor\nAlphaville' });
    assert.deepStrictEqual([hmi.top, hmi.bottom], ['Alphaville', 'Strange Attractor'], 'the head unit\'s lines: the artist above');
    const a = songLayout({ value: 'Bohemian Rhapsody - Remastered 2011 (Live at Wembley Stadium)\nQueen' });
    assert.ok(a.bottom.endsWith('…') && a.top === 'Queen' && songWidth(a.bottom) <= room, JSON.stringify(a));
    const b = songLayout({ value: 'Song\n' + 'Very Long Artist Name '.repeat(6) });
    assert.ok(b.top.endsWith('…') && songWidth(b.top) <= room && b.bottom === 'Song', JSON.stringify(b));
    const radio = songLayout({ value: 'Radio Eldorado\n\n' });
    assert.deepStrictEqual([radio.top, radio.bottom], ['', 'Radio Eldorado'], 'one line');
    assert.strictEqual(songLayout({ value: '漢字\n漢' }), null, 'nothing the font has: none');
    assert.strictEqual(songLayout({ value: 'Café 🎵  Noir\nArtist' }).bottom, 'Café Noir');
    assert.strictEqual(songLayout(null), null);
    assert.strictEqual(songLayout({ value: 3 }), null);
    /* the lines' capitals (9/40 to 31/40 of a line down) round the cover's middle, by it */
    const capMid = (y) => y + (9 + 31) / 2 / 40 * SONG_TEXT_H;
    assert.ok(Math.abs((capMid(SONG_TOP_Y) + capMid(SONG_BOTTOM_Y)) / 2 - (SONG.y + SONG_COVER / 2)) <= 1.5, 'two lines round the cover\'s middle');
    assert.ok(Math.abs(capMid(SONG_ONE_Y) - (SONG.y + SONG_COVER / 2)) <= 1, 'one line in its middle');
    assert.ok(SONG_BOTTOM_Y - SONG_TOP_Y >= SONG_TEXT_H, 'the lines apart');
    assert.ok(SONG_TITLE_X + SONG_ROOM === SONG_RIGHT && SONG_RIGHT <= LEFT.x + LEFT.w - 16, 'the lines inside the box');
    assert.ok(SONG_COVER_R > 0 && SONG_COVER_R <= SONG_COVER / 4);
    /* the cluster's bezel over the panel's top left (a photo of an iX3): y 210 at x 0, 97 at x 117, 66 at x 280, 0 at x 640 */
    const hidden = (x) => (x < 117 ? 210 - x * (113 / 117) : x < 280 ? 97 - (x - 117) * (31 / 163) : Math.max(0, 66 - (x - 280) * (66 / 360)));
    for (let x = LEFT.x; x <= LEFT.x + LEFT.w; x += 10) assert.ok(LEFT.y >= hidden(x) + 36, 'the left box clear of the bezel at x ' + x);
    assert.ok(LEFT.x + LEFT.w <= 697 - 16, 'left of the turn card');
});

test('dashboard: live 1 only with the map shown on the panel, every readout shown and the speed fresh; live 0 once each time it ends',
    async (render) => {
        render._set('starting', 'panel', null, null);
        const { control, vehicle, crs, d, dash } = dashRig(render);
        d.start();
        await until('status', () => control.renderStatus && control.renderStatus.target === 'panel');
        d.tick();
        assert.strictEqual(crs.length, 1, 'drawn');
        const cr = crs[0];
        assert.strictEqual(cr.connects, 1);
        const refs = Object.keys(cr.layers);
        assert.strictEqual(refs.length, BOXES.length + 4 + ITEMS.length + 11 + 3,
            'the boxes, the band, the line, the two bars, every readout, the song\'s six, the mode, the odometer\'s two, the stats, the weekday and the cruise control\'s three');
        const songRefs = refs.slice(BOXES.length + 4 + ITEMS.length);
        const readoutRefs = refs.slice(0, BOXES.length + 4 + ITEMS.length);
        assert.ok(refs.every((r) => cr.layers[r].target === 'panel' && cr.layers[r].klass === 'overlay'));
        assert.ok(refs.every((r) => cr.layers[r].visible === false), 'hidden while the map is not shown');
        assert.ok(refs.every((r) => { const l = cr.layers[r]; return l.x >= 0 && l.y >= 0 && l.x + l.w <= 1920 && l.y + l.h <= 720; }),
            'inside the panel');
        assert.deepStrictEqual(dash(), []);
        /* the map shows: visible, but not shown yet */
        render._set('showing', 'panel', 'p', null);
        await until('showing', () => control.renderStatus.state === 'showing');
        vehicle.r.speed = { value: 87.4 };
        vehicle.r.gear = { value: 'D5' };
        d.tick();
        assert.ok(readoutRefs.every((r) => cr.layers[r].visible === true));
        assert.ok(songRefs.every((r) => cr.layers[r].visible === false), 'no song: none');
        assert.deepStrictEqual(dash(), [], 'no layer shown yet');
        const byKey = (k) => cr.layers[refs[BOXES.length + 4 + ITEMS.findIndex((i) => i.key === k)]];
        const bar = cr.layers[refs[BOXES.length + 2]];
        assert.deepStrictEqual(bar.uniforms.u_level, [-1], 'the range bar empty with no charge');
        vehicle.r.battery = { value: 84.6 };
        d.tick();
        assert.deepStrictEqual(bar.uniforms.u_level, [0.85], 'filled as far as the charge');
        delete vehicle.r.battery;
        const pbar = cr.layers[refs[BOXES.length + 3]];
        assert.deepStrictEqual(pbar.uniforms.u_level, [-1], 'the power bar empty with no power');
        vehicle.r.powerKw = { value: -25 };
        d.tick();
        assert.deepStrictEqual(pbar.uniforms.u_level, [0.167], 'recuperating 25 kW: left of 0');
        delete vehicle.r.powerKw;
        d.tick();
        assert.deepStrictEqual(['speed', 'speedUnit', 'temperature', 'range', 'battery'].map((k) => byKey(k).text),
            ['87', 'km/h', '-- °C', '-- km', '-- %']);
        assert.deepStrictEqual(['P', 'R', 'N', 'D', 'B'].map((x) => byKey('stage' + x).text), ['P', 'R', 'N', 'D', 'B']);
        assert.deepStrictEqual(['P', 'R', 'N', 'D', 'B'].map((x) => byKey('stage' + x).color[3]), [0.3, 0.3, 0.3, 1, 0.3], 'D lit');
        assert.deepStrictEqual(byKey('stageD').color, [0.42, 0.9, 0.58, 1], 'D green');
        vehicle.r.gear = { value: 'R' };
        d.tick();
        assert.deepStrictEqual(['P', 'R', 'N', 'D', 'B'].map((x) => byKey('stage' + x).color[3]), [0.3, 1, 0.3, 0.3, 0.3], 'R lit');
        assert.deepStrictEqual(byKey('stageR').color, [1, 0.62, 0.2, 1], 'R orange');
        vehicle.r.gear = { value: 'B' };
        d.tick();
        assert.deepStrictEqual(['P', 'R', 'N', 'D', 'B'].map((x) => byKey('stage' + x).color[3]), [0.3, 0.3, 0.3, 0.3, 1], 'B lit');
        assert.deepStrictEqual(byKey('stageB').color, [0.33, 0.66, 1, 1], 'B blue');
        vehicle.r.gear = { value: 'P' };
        d.tick();
        assert.deepStrictEqual(byKey('stageP').color, [1, 0.3, 0.27, 1], 'P red');
        vehicle.r.gear = { value: 'N' };
        d.tick();
        assert.deepStrictEqual(byKey('stageN').color, [1, 1, 1, 1], 'N white');
        vehicle.r.gear = { value: 'D5' };
        cr.showAll('waiting');
        d.tick();
        assert.deepStrictEqual(dash(), [], 'waiting is not shown');
        cr.showAll();
        d.tick();
        await until('live', () => dash().length === 1);
        assert.deepStrictEqual(dash(), ['1']);
        assert.strictEqual(d.live, true);
        d.tick();
        d._stats.start -= 15000;
        d._heartbeat();
        await until('again', () => dash().length === 2);
        const pulses = render.received.filter((m) => m.cmd === 'dash');
        assert.strictEqual(pulses[0].stats, undefined);
        assert.ok(/^ms=\d+ ticks=/.test(pulses[1].stats), 'the real control socket carries the timing summary');
        /* live 1 says what the readouts hide whole: the boxes' insides and
         * the band's black rows, on 4-pixel edges; live 0 says nothing */
        const covers = () => render.received.filter((m) => m.cmd === 'dash').map((m) => m.cover);
        const all = '200,132,324,380;1396,132,324,380;0,660,1920,60;' +
            '0,0,96,120;96,0,128,60;224,0,140,28;776,0,44,72;820,0,304,100;1604,0,156,36;1760,0,92,80;1852,0,68,132';
        assert.deepStrictEqual(covers(), [all, all]);
        /* every rect inside the panel, on 4-pixel edges, none overlapping */
        const { COVER } = require('../src/dashboard.js');
        assert.ok(COVER.length <= 16);
        COVER.forEach((r, i) => {
            assert.ok([r.x, r.y, r.w, r.h].every((v) => v % 4 === 0) && r.w > 0 && r.h > 0 && r.x + r.w <= 1920 && r.y + r.h <= 720);
            COVER.slice(i + 1).forEach((o) => assert.ok(o.x >= r.x + r.w || r.x >= o.x + o.w || o.y >= r.y + r.h || r.y >= o.y + o.h));
        });
        /* the speed stale: live 0, once */
        vehicle.freshSpeed = false;
        d.tick();
        d.tick();
        await sleep(50);
        assert.deepStrictEqual(dash(), ['1', '1', '0']);
        assert.strictEqual(byKey('speed').text, '--');
        assert.strictEqual(covers()[2], undefined, 'no cover with live 0');
        vehicle.freshSpeed = true;
        d.tick();
        await until('back', () => dash().length === 4);
        /* one layer suspended (another app's alert over it) */
        cr.emit('layer', Number(refs[2]), 'suspended');
        d.tick();
        await until('off', () => dash().length === 5);
        assert.strictEqual(dash()[4], '0');
        cr.showAll();
        d.tick();
        await until('on', () => dash().length === 6);
        /* cluster-render restarts: nothing shown until it says so again */
        cr.emit('disconnected');
        d.tick();
        await until('off after reconnect', () => dash().length === 7);
        assert.strictEqual(dash()[6], '0');
        cr.showAll();
        d.tick();
        await until('on again', () => dash().length === 8);
        /* the map stops: hidden, live 0 */
        render._set('idle', 'panel', null, '');
        await until('idle', () => control.renderStatus.state === 'idle');
        d.tick();
        await until('off when idle', () => dash().length === 9);
        assert.strictEqual(dash()[8], '0');
        assert.ok(refs.every((r) => cr.layers[r].visible === false), 'hidden');
        cr.showAll();   /* cluster-render says so */
        /* shown again, then the map back on its own slot: the readouts go */
        render._set('showing', 'panel', 'p', null);
        await until('showing again', () => control.renderStatus.state === 'showing');
        d.tick();
        cr.showAll();
        d.tick();
        await until('on 3', () => dash().length === 10);
        render._set('showing', 'map', 'p', null);
        await until('map', () => control.renderStatus.target === 'map');
        d.tick();
        await until('off on map', () => dash().length === 11);
        assert.strictEqual(dash()[10], '0');
        assert.ok(cr.closed, 'the readouts\' connection closed: their layers go');
        d.tick();
        await sleep(50);
        assert.strictEqual(dash().length, 11, 'nothing more');
        d.stop();
    });

test('dashboard: the render gone, a failure while drawing, and the app stopping: never live, never thrown', async (render) => {
    render._set('showing', 'panel', 'p', null);
    const r = dashRig(render);
    r.vehicle.r.speed = { value: 10 };
    r.d.start();
    await until('status', () => r.control.renderStatus);
    r.d.tick();
    r.crs[0].showAll();
    r.d.tick();
    await until('live', () => r.dash().length >= 1);
    /* the app stops: live 0 */
    const before = r.dash().length;
    r.d.stop();
    await sleep(50);
    assert.ok(r.crs[0].closed);
    /* sent before the socket closed, or the render's own owner-gone puts the map back */
    assert.ok(r.dash().length === before || r.dash()[before] === '0');

    /* a dashboard whose drawing throws */
    const control = new WazeClusterControl({ renderPath: RSOCK, patchPath: PSOCK, retryMs: 100 });
    const t = fakeTimers();
    const logs = [];
    const d = new Dashboard({ control, vehicle: fakeVehicle(), makeRender: () => new FakeCr(),
        makeFont: () => { throw new Error('no font'); }, makeText: fakeText, setInterval: t.setInterval,
        clearInterval: t.clearInterval, log: { info: (m) => logs.push(m), warn() {} } });
    d.start();
    await until('status', () => control.renderStatus);
    assert.doesNotThrow(() => d.tick());
    assert.strictEqual(d.live, false);
    assert.ok(logs.some((l) => /no font/.test(l)), 'the reason logged');
    d.stop();

    /* the render's socket closes under it */
    const r2 = dashRig(render);
    r2.vehicle.r.speed = { value: 10 };
    r2.d.start();
    await until('status', () => r2.control.renderStatus);
    r2.d.tick();
    r2.crs[0].showAll();
    r2.d.tick();
    await until('live', () => r2.dash().length >= 1);
    r2.control.render.close();
    assert.doesNotThrow(() => r2.d.tick());
    assert.strictEqual(r2.d.live, false);
    r2.d.stop();
});

/* ---- with cluster-render on the host ---- */
async function withHostService(bin) {
    const { spawn } = require('child_process');
    const crSock = `/tmp/woc-crs-${process.pid}.sock`;
    const scenes = fs.mkdtempSync('/tmp/woc-crs-scenes-');
    const p = spawn(bin, [crSock, scenes], { stdio: ['pipe', 'pipe', 'ignore'] });
    await new Promise((resolve) => p.stdout.once('data', resolve));
    const render = new FakeRender(RSOCK);
    const patch = new FakePatch(PSOCK);
    await Promise.all([render.listen(), patch.listen()]);
    try {
        render._set('showing', 'panel', 'p', null);
        const control = new WazeClusterControl({ renderPath: RSOCK, patchPath: PSOCK, retryMs: 100 });
        const { ClusterRender } = require('../src/cluster_render_client.js');
        let cr = null;
        const vehicle = fakeVehicle();
        vehicle.r = { speed: { value: 123 }, gear: { value: 'D4' }, temperature: { value: 18 }, range: { value: 456 },
            battery: { value: 85 } };
        const d = new Dashboard({ control, vehicle, makeRender: () => { cr = new ClusterRender('robertn_waze_cluster', crSock); return cr; } });
        d.start();
        const dash = () => render.received.filter((m) => m.cmd === 'dash').map((m) => m.live);
        await until('live with the real service', () => dash().indexOf('1') >= 0, 8000);
        assert.ok(cr.texts, 'the service takes text');
        const errors = [];
        cr.on('refused', (op, ref, why) => errors.push([op, ref, why]));
        vehicle.r.powerKw = { value: 0 };
        d._tickFast();
        vehicle.r.powerKw.value = 40;
        d._tickFast();
        assert.ok(d._powerAnim, 'the power bar has an animation');
        await until('power settles', () => d._lastPowerKw === 40 && !d._powerAnim);
        await sleep(100);
        assert.deepStrictEqual(errors, [], 'the service accepts animation, replacement and stop');
        for (const theme of ['classic', 'premium', 'minimal', 'original']) {
            d.setTheme(theme);
            cr.on('refused', (op, ref, why) => errors.push([op, ref, why]));
            // The old client remains live while the candidate connects.
            // Wait for the handoff before reading the new client's cutouts.
            await until('live with ' + theme, () => d.live && !d._transition && d.theme() === theme && d._cr === cr, 8000);
            vehicle.r.powerKw.value = -vehicle.r.powerKw.value;
            await until('power settles with ' + theme, () => d._lastPowerKw === vehicle.r.powerKw.value && !d._powerAnim);
            assert.deepStrictEqual(errors, [], 'the service accepts ' + theme);
        }
        vehicle.r.speed = { value: 0 };
        vehicle.r.gear = { value: 'P' };
        vehicle.parkedForPanelTest = () => true;
        await until('parked panel ready', () => d.canPanelTest(), 3000);
        for (const mode of ['A', 'D', 'E', 'F', 'B', 'C', 'E', 'off']) {
            assert.strictEqual(d.setPanelTest(mode), mode);
            await sleep(70);
            assert.strictEqual(d.panelTest(), mode);
            assert.strictEqual(cr.cutouts.size, ['B', 'C', 'F'].includes(mode) ? 1 : 0, 'cutout in ' + mode);
            assert.deepStrictEqual(errors, [], 'real service accepts panel test ' + mode);
        }
        // Emulate only the map producer's replies. All probe layers and
        // shader uniforms go through the real renderer connection.
        const ack = (probe) => render._broadcast(Object.assign(render._status(), {
            panel_layout: 'stepped', panel_probe: probe, panel_probe_max: 'P', state: ['prepare', 'K'].includes(probe) ? 'off' : 'showing'
        }));
        render.on('command', (msg) => { if (msg.cmd === 'dash') ack(msg.panel_probe || 'off'); });
        ack('off');
        await until('stepped panel ready', () => d.canSceneTest() && d._layout.stepped, 5000);
        assert.ok(render.received.some((m) => m.cmd === 'dash' && m.live === '1' && m.panel_layout === 'stepped'));
        for (const mode of 'GHIJKLMNOP') {
            assert.strictEqual(d.setPanelTest(mode), mode);
            await until('fresh panel scene ' + mode, () => d.panelTest() === mode && d.canSceneTest(), 16000);
            assert.strictEqual(cr.cutouts.size, 0);
            assert.deepStrictEqual(errors, []);
        }
        d.setPanelTest('off');
        await until('normal layers restored', () => d.live && d.canPanelTest() && d._layout.stepped, 5000);
        d.stop();
        console.log('ok   with host_service: the font and text layers drawn on the panel and shown, live 1 sent');
    } finally {
        p.kill();
        render.close();
        patch.close();
        fs.rmSync ? fs.rmSync(scenes, { recursive: true, force: true }) : null;
    }
}

(async () => {
    let failed = 0;
    for (const t of tests) {
        const render = new FakeRender(RSOCK);
        const patch = new FakePatch(PSOCK);
        await Promise.all([render.listen(), patch.listen()]);
        try {
            await t.fn(render, patch);
            console.log(`ok   ${t.name}`);
        } catch (e) {
            failed++;
            console.log(`FAIL ${t.name}\n     ${e && e.stack}`);
        } finally {
            render.close();
            patch.close();
            await sleep(20);
        }
    }
    const bin = process.argv[2];
    if (bin) {
        try {
            await withHostService(bin);
        } catch (e) {
            failed++;
            console.log(`FAIL with host_service\n     ${e && e.stack}`);
        }
    }
    console.log(failed ? `${failed} failed` : `all ${tests.length + (bin ? 1 : 0)} passed`);
    process.exit(failed ? 1 : 0);
})();
