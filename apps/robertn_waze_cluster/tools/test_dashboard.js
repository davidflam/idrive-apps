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
const { sleep, until, follow } = require('./fake_time.js');
const assert = require('assert');
const EventEmitter = require('events');
const fs = require('fs');
const vd = require('../src/vehicle_data.js');
const { panelWords, arrivalCharge, WORDS, amountText, tyreText, TYRES, TYRE_CAR, TYRE_WARN, turnNearM, TYRE_INTRO_MS, RECOVERED, RECOVERED_LABEL, TRIP, TRIP_LABEL, TOTAL, TOTAL_WORD_GAP, BELT_X, NERD_LEFT, CHARGE_ICON,
    PEAK_HOLD_MS, PEAK_FADE_MS, nerdText, NERD_W, accShown, ACC_X, ACC_Y, ACC_ICON_W, ACC_ICON_H, ACC_ICON_FS, ACC_ON, LABEL, MODE, MODE_COLORS, odometerText, ODO_MID, ODO_LABEL_Y, ODO_LABEL_H, SONG_BAR, SONG_POS, SONG_TOTAL, songTime, SONG_RIGHT, songProgressLayout, SONG, SONG_COVER, SONG_COVER_R, SONG_TOP_Y, SONG_BOTTOM_Y, SONG_ONE_Y, SONG_TEXT_H, SONG_ARTIST_H, SONG_TITLE_X, SONG_ROOM, songLayout, songWidth, Dashboard, ITEMS, COVER, COVER_TEXT, SIDE_W, BAND, CONS_UNIT, rangeLevel, powerLevel, chargeColor, AMBER, RED, BIG_CHARS, speedText, gearText, temperatureText, rangeText, batteryText, clockText, powerText, powerRegen, powerKw, consumptionText, decimalMark, POWER_DRIVE_KW, POWER_REGEN_KW, stageOf, REGEN } =
    require('../src/dashboard.js');
const { glyphs, interGlyphs, CHARS } = require('../src/dash_font.js');
const { Font } = require('../src/cluster_render_text.js');
const { WazeClusterControl } = require('../src/waze_cluster_control.js');
const { FakeRender, FakePatch } = require('./fakes.js');

const RSOCK = `/tmp/woc-dr-${process.pid}.sock`;
const PSOCK = `/tmp/woc-dp-${process.pid}.sock`;

const tests = [];
function test(name, fn) {
    tests.push({ name, fn });
}

/* ---- decoding ---- */
test('charge level accepts only percentages from zero through one hundred', () => {
    assert.strictEqual(rangeLevel({ value: 87 }), 0.87);
    assert.strictEqual(rangeLevel({ value: 0 }), 0);
    assert.strictEqual(rangeLevel({ value: 100 }), 1);
    assert.strictEqual(rangeLevel(null), -1);
    assert.strictEqual(rangeLevel({ value: 140 }), -1);
    assert.strictEqual(rangeLevel({ value: '87' }), -1);
});

test('the charge turns amber below 20 % and red below 10 %, number and icon at the same percent', () => {
    const at = (value) => chargeColor({ value });
    [100, 20, 19.5].forEach((v) => assert.deepStrictEqual(at(v), [1, 1, 1, 1], String(v)));
    [19.4, 19, 10, 9.5].forEach((v) => assert.strictEqual(at(v), AMBER, String(v)));
    [9.4, 9, 0].forEach((v) => assert.strictEqual(at(v), RED, String(v)));
    [null, { value: 140 }].forEach((r) => assert.deepStrictEqual(chargeColor(r), [1, 1, 1, 1], 'no charge, no warning'));
});

test('the power arc reaches the peaks of the car and keeps its detail in normal driving', () => {
    assert.strictEqual(powerLevel(0), 0.333);
    assert.strictEqual(powerLevel(-POWER_REGEN_KW), 0);
    assert.strictEqual(powerLevel(-200), 0, 'clamped');
    assert.strictEqual(powerLevel(POWER_DRIVE_KW), 1);
    assert.strictEqual(powerLevel(300), 1, 'clamped');
    for (let kw = -POWER_REGEN_KW; kw < POWER_DRIVE_KW; kw++) assert.ok(powerLevel(kw + 1) > powerLevel(kw), String(kw));
    for (const kw of [10, 25, 35]) assert.ok(Math.abs(powerLevel(kw) - (kw + 50) / 150) < 0.03, `${kw} kW near where it was`);
    assert.ok(powerLevel(100) < 0.8, 'room above 100 kW');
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
    assert.strictEqual(vd.powerOf(e(15, 15)), null, 'the iX3, parked or driven: 15 and 15, no value and never a 0');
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
    assert.strictEqual(powerText({ value: 40 }), '84 kW');
    assert.strictEqual(powerText({ value: -30 }), '-40 kW');
    assert.strictEqual(powerText(null, { value: 34.6 }), '35 kW', 'whole kW');
    assert.strictEqual(powerText({ value: 0 }), '0 kW');
    assert.strictEqual(powerText(null, { value: -0.4 }), '0 kW', 'no minus on a zero');
    assert.ok(!powerRegen(null, { value: -0.4 }) && powerRegen(null, { value: -0.6 }), 'green with the minus');
    assert.strictEqual(powerText(null), ' ', 'a car without the needle: nothing');
    assert.ok(powerRegen({ value: -18 }) && !powerRegen({ value: 35 }) && !powerRegen({ value: 0 }) && !powerRegen(null));
    const it = ITEMS.find((i) => i.key === 'power');
    const car = (value) => ({ reading: (n) => (n === 'power' && value !== null ? { value } : null) });
    assert.strictEqual(it.color(car(-18)), REGEN);
    assert.strictEqual(it.color(car(35))[1], 1);
    assert.strictEqual(it.text(car(null), { kw: null }), ' ');
    assert.strictEqual(it.text({ reading: (n) => (n === 'battery' ? { value: 80 } : null) }, { kw: null }), '--', 'an electric car\'s not read');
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

test('battery: the charge and the size from the energies the car sends', () => {
    const e = (now, max) => ({ energyDischargeHighVoltageStoragePresentDynamic: now, energyDischargeHighVoltageStorageMaximalDynamic: max });
    assert.strictEqual(vd.hvChargeOf(e(12243, 12469)).toFixed(2), '98.19', 'an iX3, 2026-12-22');
    assert.strictEqual(vd.hvChargeOf([e(10753, 12455)]).toFixed(2), '86.33');
    assert.strictEqual(vd.hvChargeOf(e(12475, 12470)), 100, 'never over 100');
    assert.ok(Math.abs(vd.hvEnergyOf(e(6235, 12470)).kwh - 74) < 1e-9);
    [e(65535, 12470), e(6000, 65535), e(6000, 0), e(-1, 12470), e(20000, 12470), e(6000), {}, null].forEach((v) =>
        assert.strictEqual(vd.hvChargeOf(v), null, JSON.stringify(v)));
});

test('consumption: what the battery lost since the start over the distance; a cable\'s charge left out; else the BC\'s', () => {
    const t = new vd.BatteryTrip();
    assert.strictEqual(t.average(), null);
    /* the first charge comes 2 km into the drive: counted from there */
    t.add(null, null, 0, 0);
    t.add(90, 74, 2, 60);
    t.add(89.8, 74, 2.9, 60);
    assert.strictEqual(t.average(), null, 'under 1 km: none');
    t.add(88, 74, 12, 60);
    assert.strictEqual(t.average(), 14.8, '2 % of 74 kWh in 10 km');
    t.add(88.5, 74, 22, 60);
    assert.strictEqual(t.average(), 5.6, 'recuperated downhill: counts');
    t.add(87, 74, 22, 0);
    t.add(87.3, 74, 22, 0);
    assert.strictEqual(t.used.toFixed(2), '2.70', 'a little back at a stop: recuperation told late');
    t.add(87, 74, 22, 0);
    [87.4, 87.8, 88, 95].forEach((p) => t.add(p, 74, 22, 0));
    assert.strictEqual(t.used.toFixed(2), '3.00', 'on a cable: not taken off');
    t.add(94, 74, 32, 50);
    assert.strictEqual(t.used.toFixed(2), '4.00');
    assert.strictEqual(t.average(), 9.9);
    /* VehicleData: from the car's charge and speed */
    let clock = 0;
    const sig = (n) => vd.SIGNALS.find((s) => s.reading === n);
    const speed = { speedVehicleCentreOfGravity: 36 * 64 };
    const make = () => new vd.VehicleData({ someip: fakeSomeip({}), now: () => clock });
    const v = make(), energy = (n) => v._put(sig('battery'), { energyDischargeHighVoltageStoragePresentDynamic: n, energyDischargeHighVoltageStorageMaximalDynamic: 12470 });
    v._readings.consumption = { value: 12.3, at: 0 };
    energy(10000);
    const drive = (car, steps) => { for (let i = 0; i < steps; i++, clock += 500) { car._put(sig('speed'), speed); car.poll(true); } };
    drive(v, 190);
    assert.strictEqual(v.reading('consumption'), null, "none until 1 km, not the BC's");
    drive(v, 11);
    energy(9970);
    v.poll(true);
    assert.strictEqual(v.reading('consumption').value, 17.7, '30 units of 74/12470 kWh in 1 km');
    /* a car that does not send its charge: the BC's, from 0.5 km on */
    const bc = make();
    bc._readings.consumption = { value: 12.3, at: 0 };
    drive(bc, 100);
    assert.strictEqual(bc.reading('consumption'), null);
    drive(bc, 2);
    assert.strictEqual(bc.reading('consumption').value, 12.3);
});

test('range: the charge over what the car used lately, kept for the next start; the car\'s own without a charge', () => {
    const { RangeEstimate, SHOW_MS, SAVE_MS } = require('../src/range_estimate.js');
    const files = {};
    const io = { readFileSync(f) { if (!(f in files)) throw new Error('ENOENT'); return files[f]; },
        writeFileSync(f, t) { files[f] = t; }, renameSync(a, b) { files[b] = files[a]; delete files[a]; } };
    const make = () => new RangeEstimate({ fs: io, file: 'range' });
    const e = make();
    assert.strictEqual(e.reading(), null);
    let now = 1000, used = 0, km = 0;
    e.add(null, null, 0, 0, false, now);
    assert.strictEqual(e.reading(), null, 'no charge: none');
    e.add(100, 74, used, km, true, now);
    assert.strictEqual(e.reading().value, 411, '74 kWh at 18 kWh/100 km to start with');
    /* 300 km at 14.8 kWh/100 km: 0.2 % a km */
    const drive = (n, rate) => { for (let i = 0; i < n * 10; i++) { km += 0.1; used += rate / 10; now += 6000; e.add(100 - used, 74, used, km, false, now); } };
    drive(100, 0.2);
    assert.ok(e.reading().value > 80 / 0.243 && e.reading().value < 80 / 0.2, 'one drive does not settle it');
    drive(200, 0.2);
    assert.ok(Math.abs(e.reading().value - 200) <= 4, String(e.reading().value));
    /* thirstier: follows within some tens of km */
    drive(50, 0.3);
    const v = e.reading().value;
    assert.ok(v > 25 / 0.3 && v < 25 / 0.22, String(v));
    /* parked with the climate on, and on a cable: only the charge counts */
    const rate = e.kwh100;
    for (let i = 0; i < 100; i++) { used += 0.05; now += 6000; e.add(25, 74, used, km, true, now); }
    assert.strictEqual(e.kwh100, rate);
    /* one hard acceleration between two updates: the number stays */
    const shown = e.reading().value;
    e.add(24.5, 74, used + 0.5, km, false, now + SHOW_MS - 7000);
    assert.strictEqual(e.reading().value, shown);
    assert.ok(now > SAVE_MS && files.range);
    const next = make();
    next.add(25, 74, 0, 0, true, 0);
    assert.ok(Math.abs(next.reading().value - shown) <= 6, `${next.reading().value} ${shown}`);
    files.range = '{"used":5,"km":-1}';
    const bad = make();
    bad.add(100, 74, 0, 0, true, 0);
    assert.strictEqual(bad.reading().value, 411, 'not plausible: from the start again');
    /* downhill all the way: bounded */
    const down = new RangeEstimate();
    down.add(50, 74, 0, 0, false, 0);
    for (let i = 1; i <= 100; i++) down.add(50, 74, -0.1 * i, i, false, i * SHOW_MS);
    assert.strictEqual(down.reading().value, 463, '8 kWh/100 km at least');
    /* VehicleData: from the car's charge, before the car's own range */
    const car = new vd.VehicleData({ someip: fakeSomeip({}), now: () => 5000 });
    car._readings.range = { value: 229, at: 1 };
    car.poll(true);
    assert.strictEqual(car.reading('range').value, 229);
    car._put(vd.SIGNALS.find((s) => s.reading === 'battery'),
        { energyDischargeHighVoltageStoragePresentDynamic: 6235, energyDischargeHighVoltageStorageMaximalDynamic: 12470 });
    car.poll(true);
    assert.strictEqual(car.reading('range').value, 206);
});

test('power: the needle\'s scale learned from the battery\'s energy, the car\'s own draw left out, kept for the next start', () => {
    const { PowerFit } = require('../src/power_fit.js');
    const files = {};
    const io = { readFileSync(f) { if (!(f in files)) throw new Error('ENOENT'); return files[f]; },
        writeFileSync(f, t) { files[f] = t; }, renameSync(a, b) { files[b] = files[a]; delete files[a]; } };
    const UNIT = 74 / 12470;
    /* a drive: the needle twice a second, wandering; the energy in whole
     * units as it changes; 1.6 kW a unit driving, 1.0 recuperating, and
     * 2.5 kW the car draws */
    let now = 1000, seed = 7, e = 60, sent = null, x = 0, aim = 20;
    const rnd = () => (seed = seed * 16807 % 2147483647) / 2147483647;
    const drive = (f, minutes, onlyDriving) => {
        for (let i = 0; i < minutes * 120; i++, now += 500) {
            if (i % 16 === 0) aim = onlyDriving || rnd() < 0.65 ? rnd() * 40 : -rnd() * 30;
            x = Math.round(x + (aim - x) * 0.3);
            f.needle(x, now);
            e -= ((x < 0 ? 1.0 : 1.6) * x + 2.5) / 7200;
            const u = Math.round(e / UNIT);
            if (u !== sent) f.energy((sent = u) * UNIT, now + 500);
        }
    };
    const f = new PowerFit({ fs: io, file: 'fit' });
    assert.strictEqual(f.kw(40), null, 'nothing learned: none');
    drive(f, 3);
    assert.strictEqual(f.kw(40), null, 'three minutes: not yet');
    drive(f, 12);
    assert.ok(f.learned && Math.abs(f.kw(50) - 80) < 12, `a quarter of an hour: near, ${f}`);
    drive(f, 60);
    assert.ok(Math.abs(f.kw(50) - 80) < 4 && Math.abs(f.kw(-20) + 20) < 3, String(f));
    assert.strictEqual(f.kw(0), 0, 'no traction: 0, whatever the climate draws');
    /* on a cable in P, and with no needle: nothing learned */
    const n = f.n;
    for (let i = 0; i < 200; i++, now += 1000) { f.needle(0, now); f.parked(); f.energy(e += 0.01, now); }
    f.needle(null, now);
    for (let i = 0; i < 200; i++, now += 1000) f.energy(e += 0.01, now);
    assert.strictEqual(f.n, n);
    /* a gap, and the clock set back: no window over them */
    f.needle(10, now); f.energy(e -= 0.01, now);
    f.energy(e -= 0.01, now += 90000);
    f.needle(10, now -= 500000); f.energy(e -= 0.01, now + 40000);
    assert.strictEqual(f.n, n);
    /* the next start: from the file at once */
    const next = new PowerFit({ fs: io, file: 'fit' });
    assert.ok(Math.abs(next.kw(50) - 80) < 5, String(next));
    /* only ever driving: b not known, not used */
    const up = new PowerFit();
    drive(up, 20, true);
    assert.strictEqual(up.kw(40), null);
    files.fit = '{"a":900,"b":1}';
    assert.strictEqual(new PowerFit({ fs: io, file: 'fit' }).kw(50), null, 'not plausible: not used');
    files.fit = '{';
    assert.strictEqual(new PowerFit({ fs: io, file: 'fit' }).kw(50), null);
    /* VehicleData: powerKw from the needle at once, timed as the needle; the
     * energy reaches the fit */
    let clock = 5000;
    const v = new vd.VehicleData({ someip: fakeSomeip({}), now: () => clock, powerFit: next });
    const sig = (r) => vd.SIGNALS.find((s) => s.reading === r);
    const needle = (d, r) => v._put(sig('power'), { displayActualValuePowerRelativeDrivingElectric: d, displayActualValuePowerRelativeRecuperation: r });
    const energy = (u) => v._put(sig('battery'), { energyDischargeHighVoltageStoragePresentDynamic: u, energyDischargeHighVoltageStorageMaximalDynamic: 12470 });
    needle(0, 20);
    clock += 700;
    assert.ok(v.reading('powerKw').value < -17 && v.reading('powerKw').at === 5000);
    needle(20, 0);
    energy(10000);
    clock += 31000;
    energy(9950);
    assert.strictEqual(next.n, 1);
});

test('battery power: only reads of the battery\'s current, one at a time, while driving; the car\'s own draw left out', async () => {
    const bp = require('../src/battery_power.js');
    let now = 0, answer = null, links = 0, mute = false;
    const sent = [], notes = [], timers = [];
    const b = new bp.BatteryPower({ now: () => now, note: (l) => notes.push(l),
        setTimeout: (fn, ms) => { const t = { fn, at: now + ms }; timers.push(t); return t; },
        clearTimeout: (t) => { const i = timers.indexOf(t); if (i >= 0) timers.splice(i, 1); },
        connect: (cb) => { links++; answer = cb; return Promise.resolve({ send: (r) => { sent.push(r); return Promise.resolve({ TasuErrorEnum: 'NO_ERROR' }); } }); } });
    const frame = (uds, unit) => ({ errorCode: 'NO_ERROR', udsResponse: Buffer.from([0, 0, 0, 0, 0, 0, unit === undefined ? 7 : unit, 0, 0].concat(uds)) });
    const amps = (a, did) => { const v = Buffer.alloc(4); v.writeInt32BE(Math.round(-a * 100)); return frame([0x62, did >> 8, did & 255].concat(Array.from(v))); };
    const step = async (ms, a, kmh) => {
        now += ms;
        timers.filter((t) => t.at <= now).forEach((t) => { timers.splice(timers.indexOf(t), 1); t.fn(); });
        const n = sent.length;
        b.poll(true, true, kmh);
        await sleep(0);
        if (sent.length > n && !mute) answer(amps(a, sent[sent.length - 1].udsData.readUInt16BE(0)));
    };
    b.poll(false, true, 50);
    assert.strictEqual(links, 0, 'not wanted: no link');
    b.poll(true, false, 0);
    await sleep(1);
    b.poll(true, false, 0);
    assert.deepStrictEqual([links, sent.length], [1, 0], 'in P: the link only');
    b.poll(true, true, 50);
    assert.strictEqual(sent.length, 0, 'no voltage nor charge: no power, so nothing asked');
    b.volts(4000);
    await step(500, 100, 50);
    assert.strictEqual(sent.length, 1);
    assert.strictEqual(b.kw(), 40 - bp.DRAW_START, '400 V x 100 A less the draw');
    await step(500, 100, 50);
    assert.strictEqual(sent.length, 1, 'once a second');
    await step(500, -50, 50);
    assert.strictEqual(b.kw(), -20 - bp.DRAW_START, 'recuperating');
    /* standing: 0, and the draw learned */
    for (let i = 0; i < 40; i++) await step(1000, 6, 0);
    assert.strictEqual(b.kw(), 0);
    assert.ok(Math.abs(b.draw - 2.4) < 0.01, String(b.draw));
    await step(1000, 56, 30);
    assert.ok(Math.abs(b.kw() - 20) < 0.05);
    now += bp.FRESH_MS + 1;
    assert.strictEqual(b.kw(), null, 'an old reading: none');
    /* nothing but the read of a known identifier ever leaves */
    sent.forEach((r) => assert.ok(r.serviceID === 0x22 && r.targetAddress === 7 && r.udsData.length === 2 && bp.CURRENT.includes(r.udsData.readUInt16BE(0))));
    /* other units', other identifiers' and rejected answers are not ours */
    mute = true;
    await step(1000, 0, 30);
    const was = b.stats.answered;
    [frame([0x62, 0xE5, 0x61, 0, 0, 0, 1], 0x12), amps(9, 0xE5CE), { errorCode: 'FAILED' }, null, {}, frame([0x7F, 0x22, 0x78]), frame([0x62, 0xE5, 0x61, 0x7F, 0, 0, 0])].forEach((f) => answer(f));
    assert.strictEqual(b.stats.answered, was);
    /* no answers: a pause, said once */
    const at = sent.length;
    for (let i = 0; i < 40; i++) await step(1000, 0, 30);
    assert.ok(sent.length - at <= 2 * bp.MISSES, `${sent.length - at} asked in 40 s`);
    assert.strictEqual(notes.filter((l) => /no answer/.test(l)).length, 1);
    /* DD69 where E561 is refused; without the car's voltage, from the charge */
    const c = new bp.BatteryPower({ now: () => now, connect: (cb) => Promise.resolve({ send: (r) => { const d = r.udsData.readUInt16BE(0);
        cb(d === 0xDD69 ? amps(100, d) : frame([0x7F, 0x22, 0x31])); return Promise.resolve('NO_ERROR'); } }) });
    c.charge(100);
    for (let i = 0; i < 4; i++, now += 1000) { c.poll(true, true, 60); await sleep(1); }
    assert.strictEqual(c.kw(), 39.5 - bp.DRAW_START);
    /* the head unit's module missing, as here: said, never thrown */
    const none = new bp.BatteryPower({ note: (l) => notes.push(l) });
    none.poll(true, true, 60);
    await until('no link', () => notes.some((l) => /no link/.test(l)));
});

test('VehicleData: the battery\'s power where the needle sends no value: asked for only while driving; the torque sampled, then let go', async () => {
    let clock = 0;
    const polls = [], notes = [], gone = [];
    const battery = { kw: () => 12, volts(v) { this.v = v; }, charge() {}, poll: (...a) => polls.push(a) };
    const v = new vd.VehicleData({ someip: fakeSomeip({}), now: () => clock, batteryPower: battery, note: (l) => notes.push(l) });
    v._running = true;
    const sig = (r) => vd.SIGNALS.find((s) => s.reading === r);
    const needle = (d, r) => v._put(sig('power'), { displayActualValuePowerRelativeDrivingElectric: d, displayActualValuePowerRelativeRecuperation: r });
    const last = () => polls[polls.length - 1];
    const go = (stage, kmh) => { clock += 500; v._put(sig('gear'), { statusActualStageDrive: stage }); v._put(sig('speed'), { speedVehicleCentreOfGravity: kmh * 64 }); v.poll(true); };
    v._put(sig('battery'), { energyDischargeHighVoltageStoragePresentDynamic: 10419, energyDischargeHighVoltageStorageMaximalDynamic: 12464 });
    v._put(sig('hvStorage'), { actualValueVoltageHighVoltageStorage: 3830 });
    assert.strictEqual(battery.v, 3830);
    needle(15, 15);
    assert.strictEqual(v.reading('power'), null);
    go('P', 0);
    assert.deepStrictEqual(last(), [true, false, 0]);
    assert.strictEqual(v.reading('powerKw').value, 0, 'in P: no traction');
    assert.strictEqual(v.reading('recovered'), null);
    go('D', 40);
    assert.deepStrictEqual(last(), [true, true, 40]);
    assert.strictEqual(v.reading('powerKw').value, 12);
    battery.kw = () => null;
    assert.strictEqual(v.reading('powerKw'), null, 'not read: none, never 0');
    battery.kw = () => -36;
    for (let i = 0; i < 200; i++) go('D', 40);
    assert.ok(Math.abs(v.reading('recovered').value - 1) < 0.05, 'recovered counted');
    v._subs = ['torque1', 'speed'].map((r) => ({ s: sig(r), id: r, f: { unsubscribe: (id) => gone.push(id) } }));
    for (let i = 0; i < vd.TORQUE_MS / 500; i++) go('D', 40);
    assert.deepStrictEqual([gone, v._subs.length], [['torque1'], 1]);
    needle(20, 0);
    go('D', 40);
    assert.strictEqual(last()[0], false, 'a needle with a value: the battery is not asked');
});

test('trip: the distance needs only the speed; the recovered energy only while moving, none without a power reading', () => {
    const t = new vd.TripEnergy();
    let now = 0;
    for (let i = 0; i <= 200; i++, now += 500) t.add(null, 36, now);
    assert.ok(Math.abs(t.driven - 1) < 1e-9);
    assert.strictEqual(t.back, null, 'no power reading: none, not zero');
    now += 60000;
    for (let i = 0; i <= 100; i++, now += 500) t.add(-36, 36, now);
    assert.ok(Math.abs(t.driven - 1.5) < 1e-9, 'nothing over the gap');
    assert.ok(Math.abs(t.back - 0.5) < 1e-9);
    for (let i = 0; i <= 100; i++, now += 500) t.add(18, 36, now);
    const back = t.back;
    assert.ok(back >= 0.5 && back < 0.51, 'driving takes nothing from it');
    for (let i = 0; i <= 100; i++, now += 500) t.add(-11, 0, now);
    assert.strictEqual(t.back, back, 'charging from a cable is not recovered');
    let clock = 0;
    const v = new vd.VehicleData({ someip: fakeSomeip({}), now: () => clock });
    assert.strictEqual(v.reading('tripKm').value, 0);
    assert.strictEqual(v.reading('recovered'), null);
    for (let i = 0; i <= 200; i++, clock += 500) {
        v._put(vd.SIGNALS.find((s) => s.reading === 'speed'), { speedVehicleCentreOfGravity: 36 * 64 });
        v.poll(false);
    }
    assert.ok(Math.abs(v.reading('tripKm').value - 1) < 1e-9);
});

test('tyres: 0.1 of the car\'s unit, the unit sent or told from the values, low against the target, stale after ten minutes', () => {
    const sent = (a, b, c, d, p) => ({ [p + 'FLH']: a, [p + 'FRH']: b, [p + 'RLH']: c, [p + 'RRH']: d });
    const actual = (...x) => vd.tyresOf(sent(...x, 'actualValuePressureTyre'), 'actualValuePressureTyre');
    assert.strictEqual(actual(27, 27, 29, 65535), '27/27/29/');
    [null, {}, sent(65535, 65532, 0, 'x', 'actualValuePressureTyre')].forEach((v) =>
        assert.strictEqual(vd.tyresOf(v, 'actualValuePressureTyre'), null));
    assert.deepStrictEqual([1, 'KPA', 3, 9, 'toString'].map((u) => vd.tyreUnitOf({ unitOfMeasurementAirPressure: u })), ['bar', 'kPa', 'psi', null, null]);
    const bar = vd.tyresShown('27/25/24/', '29/29/29/29', null);
    assert.strictEqual(bar.unit, 'bar');
    assert.deepStrictEqual(bar.wheels, [{ p: 2.7, low: 0 }, { p: 2.5, low: 1 }, { p: 2.4, low: 2 }, { p: null, low: 0 }]);
    assert.strictEqual(vd.tyresShown('390/390/420/420', null, null).unit, 'psi');
    assert.strictEqual(vd.tyresShown('2700/2700/2900/2900', null, null).unit, 'kPa');
    assert.ok(vd.tyresShown('390/390/420/420', null, null).wheels.every((w) => w.low === 0), 'no target: never low');
    assert.strictEqual(vd.tyresShown('900/900/900/900', null, 'bar'), null, 'nothing a tyre can have');
    assert.deepStrictEqual([tyreText({ p: 2.7 }, 'bar', ','), tyreText({ p: 39.4 }, 'psi', ','), tyreText({ p: 270 }, 'kPa', '.'), tyreText({ p: null }, 'bar', ',')],
        ['2,7', '39', '270', '--']);
    let now = 0;
    const v = new vd.VehicleData({ someip: fakeSomeip({}), now: () => now });
    assert.strictEqual(v.reading('tyres'), null);
    const put = (reading, value) => v._put(vd.SIGNALS.find((s) => s.reading === reading), value);
    put('tyrePressure', sent(27, 27, 29, 29, 'actualValuePressureTyre'));
    put('tyreTarget', sent(29, 29, 29, 29, 'targetPressureTyre'));
    put('tyreUnit', { unitOfMeasurementAirPressure: 1 });
    assert.deepStrictEqual(v.reading('tyres').value.wheels.map((w) => w.p), [2.7, 2.7, 2.9, 2.9]);
    now += vd.TYRE_STALE_MS + 1;
    assert.strictEqual(v.reading('tyres'), null, 'stale');
});

/* A dashboard on the stepped panel, shown, its clock moved by step(). */
function steppedRig(over) {
    const cr = new FakeCr(), vehicle = fakeVehicle(), timers = fakeTimers();
    cr.font = () => 1000;
    let now = 1000, lang = 'pt-BR';
    vehicle.r = { speed: { value: 60 }, powerKw: { value: 0 } };
    const control = { connectedRender: () => true, renderStatus: { target: 'panel', state: 'showing', panel_layout: 'full' },
        holdRender() {}, sendDash() {} };
    const d = new Dashboard(Object.assign({ control, vehicle, makeRender: () => cr, makeText: fakeText, cover: fakeCover(), now: () => now,
        language: () => lang, setInterval: timers.setInterval, clearInterval: timers.clearInterval }, over));
    d.start();
    cr.showAll();
    d.tick();
    return { cr, vehicle, d, control, at: (t) => cr.layers[t.ref], language: (l) => { lang = l; },
        step(ms) { now += ms; d.tick(); } };
}

test('stepped band: the trip under the gear, the odometer after the range, the centre free, the stats above the band', () => {
    const r = steppedRig(), { d, vehicle } = r, w = d._way;
    assert.ok(d.live);
    vehicle.r.tripKm = { value: 24.64 };
    vehicle.r.odometer = { value: 5109 };
    vehicle.r.gear = { value: 'P' };
    r.step(500);
    const shown = () => [w.trip.number, w.trip.word, w.total.number, w.total.word].map(r.at);
    assert.deepStrictEqual(shown().map((l) => l.text), ['24,6 km', 'viagem', '5.109 km', 'odo']);
    assert.ok(shown().every((l) => l.visible));
    /* the longest each language can show, each clear of the next and of the belt warning */
    assert.ok(d._fonts.small.measure('888,8 km', TRIP.h, 0).width <= TRIP.w);
    vehicle.r.tripKm.value = 1234;
    vehicle.r.odometer.value = 299999;
    for (const lang of Object.keys(WORDS)) {
        r.language(lang);
        r.step(500);
        const ls = shown(), fonts = [d._fonts.small, w.font, w.font, w.font];
        ls.forEach((l, i) => {
            assert.ok(fonts[i].measure(l.text, l.h, 0).width <= l.w, `${lang}: ${l.text} in ${l.w}`);
        });
        assert.ok(ls[2].x + ls[2].w < ls[3].x && ls[3].x + ls[3].w <= BELT_X, `${lang}: the odometer ends at ${ls[3].x + ls[3].w}`);
        panelWords(lang).forEach((word) => Array.from(word).forEach((c) =>
            assert.ok(interGlyphs('TEXT').glyphs.some((g) => g.char === c), `the text font lacks ${c}`)));
        assert.ok(w.font.measure(panelWords(lang)[2], RECOVERED_LABEL.h, 0).width <= RECOVERED_LABEL.w, lang);
    }
    assert.deepStrictEqual([panelWords('ja'), panelWords(null), panelWords('pt-PT')], [WORDS.en, WORDS.en, WORDS.pt]);
    /* the middle, where the turn card goes: only its black strip */
    assert.deepStrictEqual(Object.values(r.cr.layers).filter((l) => l.visible && l.y >= 646 && l.x + l.w > 680 && l.x < 1196 && l.y >= 658)
        .map((l) => [l.kind, l.z]), [['effect', 0]]);
    Object.assign(r.control.renderStatus, { perf_stats: 1, map_fps: '30.0', map_kb: 1013 });
    r.step(500);
    assert.ok(shown().every((l) => l.visible) && r.at(d._nerd.text).visible, 'the stats take nothing\'s place');
    assert.ok(NERD_LEFT.y >= SONG_BAR.y + SONG_BAR.h && NERD_LEFT.y + NERD_LEFT.h <= 646 && NERD_LEFT.x + NERD_LEFT.w <= SIDE_W);
    assert.deepStrictEqual([r.at(d._nerd.text).x, r.at(d._nerd.text).y], [NERD_LEFT.x, NERD_LEFT.y]);
    for (const gear of [{ value: 'D5' }, { value: 'R' }, null]) {
        vehicle.r.gear = gear;
        r.step(500);
        assert.deepStrictEqual(shown().map((l) => l.visible), [true, true, false, false], 'the odometer only in P');
    }
    vehicle.r.gear = { value: 'P' };
    r.step(500);
    assert.ok(shown().every((l) => l.visible));
    assert.deepStrictEqual(r.at(d._texts.consumptionUnit).color, LABEL, 'the unit in grey, as the words');
    delete vehicle.r.odometer;
    r.control.renderStatus.perf_stats = 0;
    r.step(500);
    assert.deepStrictEqual(shown().map((l) => l.visible), [true, true, false, false], 'no odometer: the trip alone');
    d.stop();
});

test('a turn stands out from some 12 seconds away', () => {
    assert.deepStrictEqual([0, 40, 60, 80, 110, 180].map(turnNearM), [150, 150, 200, 275, 375, 500]);
    assert.deepStrictEqual([undefined, null, NaN].map(turnNearM), [300, 300, 300]);
});

test('the speed limit is noted, never shown, until its coding is known', () => {
    const vd = require('../src/vehicle_data.js');
    const s = vd.SIGNALS.find((x) => x.field === 'displaySpeedLimitAndNoPassingRestriction');
    assert.ok(s && !s.traceOnly && s.noteMs >= 1000 && s.iface === vd.TRAFFIC_SIGNS);
    assert.strictEqual(s.decode({ value: 80 }), null);
    assert.deepStrictEqual(Object.keys(s.shape({ cRCx: 1, aliveCounter: 2, limit: 80 })), ['limit']);
});

test('the charge on arrival: the route\'s share of the range, rounded down, steady', () => {
    const f = (soc, km, m, prev) => arrivalCharge(soc === null ? null : { value: soc }, km === null ? null : { value: km }, m, prev);
    assert.strictEqual(f(68, 287, 57400, null), 54);
    assert.strictEqual(f(68, 287, 0, null), 68);
    assert.strictEqual(f(20, 60, 60000, null), 0);
    assert.strictEqual(f(20, 60, 90000, null), 0, 'a route longer than the range');
    for (const none of [f(null, 287, 1000), f(68, null, 1000), f(68, 0, 1000), f(68, 287, undefined), f(68, 287, null), f(68, 287, -1), f(68, 287, '1000')]) {
        assert.strictEqual(none, null);
    }
    /* 100 km of range: a kilometre a percent */
    assert.strictEqual(f(100, 100, 46100, 54), 54, 'a little under: it stands');
    assert.strictEqual(f(100, 100, 46300, 54), 53);
    assert.strictEqual(f(100, 100, 44800, 54), 54, 'a little over: it stands');
    assert.strictEqual(f(100, 100, 44700, 54), 55);
    assert.strictEqual(f(100, 100, 20000, 54), 80, 'another route: at once');
});

test('stepped band: with a route, the charge on arrival in the odometer\'s place', () => {
    const r = steppedRig(), { d, vehicle } = r, w = d._way, rs = r.control.renderStatus;
    const number = () => r.at(w.goal.number), word = () => r.at(w.goal.word), total = () => [w.total.number, w.total.word].map(r.at);
    Object.assign(vehicle.r, { battery: { value: 68 }, range: { value: 287 }, odometer: { value: 24318 }, gear: { value: 'D5' } });
    r.step(500);
    assert.ok(!number().visible && !word().visible, 'driving with no route: neither');
    rs.route_m = 57400;
    r.step(500);
    assert.ok(number().visible && word().visible);
    assert.deepStrictEqual([number().text, word().text, number().color], ['54 %', 'chegada', [1, 1, 1, 1]]);
    vehicle.r.gear = { value: 'P' };
    r.step(500);
    assert.strictEqual(number().text, '54 %', 'parked with a route: still it');
    assert.ok(number().visible && total().every((l) => !l.visible), 'in the odometer\'s place');
    for (const lang of Object.keys(WORDS)) {
        r.language(lang);
        r.step(500);
        for (const [soc, m, text] of [[99, 0, '99 %'], [68, 57400, '54 %']]) {
            vehicle.r.battery.value = soc;
            rs.route_m = m;
            r.step(500);
            assert.strictEqual(number().text, text);
            assert.strictEqual(number().w, Math.ceil(d._fonts.small.measure(text, number().h, 0).width));
            assert.strictEqual(word().w, Math.ceil(w.font.measure(word().text, word().h, 0).width));
            assert.ok(number().x >= 256 + 126 && number().x + number().w < word().x && word().x + word().w <= BELT_X, `${lang}: ends at ${word().x + word().w}`);
        }
    }
    r.language('pt-BR');
    rs.route_m = 230000;
    r.step(500);
    assert.deepStrictEqual([number().text, number().color], ['13 %', AMBER]);
    rs.route_m = 300000;
    r.step(500);
    assert.deepStrictEqual([number().text, number().color], ['0 %', RED]);
    delete rs.route_m;
    r.step(500);
    assert.deepStrictEqual(total().map((l) => [l.text, l.visible]), [['24.318 km', true], ['odo', true]], 'the route ended: the odometer in P');
    assert.ok(!number().visible && !word().visible);
    r.control.connectedRender = () => false;
    rs.route_m = 57400;
    assert.doesNotThrow(() => r.step(500));
    assert.ok(!number().visible, 'the map service gone: none');
    d.stop();
});

test('stepped panel: the recovered energy; the tyres in its place as they first come and while one is low', () => {
    const r = steppedRig(), { d, vehicle } = r, e = d._energy;
    const back = () => [e.number, e.word].map((t) => r.at(t).visible), tyres = () => e.tyres.map((t) => r.at(t).visible).concat(r.cr.layers[e.car].visible);
    const all = (list, v) => list.every((x) => x === v);
    assert.ok(all(back(), false) && all(tyres(), false), 'no reading: neither');
    vehicle.r.recovered = { value: 1.84 };
    for (const gear of ['D5', 'B', 'N', 'R', null]) {
        vehicle.r.gear = gear && { value: gear };
        r.step(500);
        assert.ok(all(back(), false), `none in ${gear}`);
    }
    vehicle.r.gear = { value: 'P' };
    r.step(500);
    assert.ok(all(back(), true), 'in P');
    assert.deepStrictEqual([r.at(e.number).text, r.at(e.word).text], ['1,8 kWh', 'recuperados']);
    assert.ok(d._fonts.small.measure('99,9 kWh', RECOVERED.h, 0).width <= RECOVERED.w);
    const wheel = (p, low) => ({ p, low: low || 0 });
    vehicle.r.tyres = { value: { unit: 'bar', wheels: [wheel(2.7), wheel(2.7), wheel(2.9), wheel(2.9)] } };
    r.step(500);
    const warn = () => r.cr.layers[e.warn].visible;
    assert.ok(all(back(), true) && all(tyres(), true) && !warn(), 'the first pressures, under the energy');
    assert.deepStrictEqual(e.tyres.map((t) => r.at(t).text), ['2,7', '2,7', '2,9', '2,9']);
    r.step(TYRE_INTRO_MS - 1);
    assert.ok(all(tyres(), true));
    r.step(1);
    assert.ok(all(back(), true) && all(tyres(), false), 'then the energy again');
    vehicle.r.tyres = { value: { unit: 'bar', wheels: [wheel(2.7), wheel(2.5, 1), wheel(2.9), wheel(2.2, 2)] } };
    r.step(500);
    assert.ok(all(tyres(), true) && warn());
    assert.deepStrictEqual(r.cr.layers[e.warn].uniforms.u_red, [1], 'the sign as the worst tyre');
    assert.deepStrictEqual(e.tyres.map((t) => r.at(t).color), [[1, 1, 1, 1], AMBER, [1, 1, 1, 1], RED]);
    assert.deepStrictEqual(r.cr.layers[e.car].uniforms.u_low, [0, 1, 0, 2]);
    r.step(60000);
    assert.ok(all(tyres(), true), 'as long as one is low');
    vehicle.r.tyres = null;
    r.step(500);
    assert.ok(all(back(), true) && all(tyres(), false) && !warn());
    assert.ok(d.live, 'none of them needed for the panel');
    assert.ok(e.tyres.concat(e.number, e.word).every((t) => !d._required.includes(t.ref)));
    d.stop();
});

test('stepped panel: the arc marks the latest peaks, then they fade', () => {
    const r = steppedRig(), { d, vehicle } = r;
    const peak = () => (r.cr.layers[d._bars.power].uniforms.u_peak || [0, 0, 0, 0]);
    const settle = (kw) => { vehicle.r.powerKw = { value: kw }; for (let i = 0; i < 4; i++) r.step(100); };
    settle(4);
    assert.deepStrictEqual(peak(), [0, 0, 0, 0], 'too little to mark');
    settle(80);
    assert.deepStrictEqual(peak(), [powerLevel(80), 1, 0, 0]);
    settle(20);
    assert.deepStrictEqual(peak(), [powerLevel(80), 1, 0, 0], 'stays at the most');
    settle(-60);
    assert.deepStrictEqual(peak(), [powerLevel(80), 1, powerLevel(-60), 1]);
    settle(0);
    r.step(PEAK_HOLD_MS - 1600 + PEAK_FADE_MS / 2);
    assert.ok(peak()[1] > 0 && peak()[1] < 1 && peak()[3] >= peak()[1], JSON.stringify(peak()));
    r.step(PEAK_FADE_MS + 400);
    assert.deepStrictEqual(peak(), [0, 0, 0, 0]);
    settle(30);
    vehicle.r.powerKw = null;
    r.step(100);
    assert.deepStrictEqual(peak(), [0, 0, 0, 0], 'no reading: none');
    let sent = 0;
    const uniform = r.cr.uniform;
    r.cr.uniform = function (ref, name, v) { sent += name === 'u_peak'; return uniform.call(this, ref, name, v); };
    settle(3);
    assert.strictEqual(sent, 0, 'sent only when it changes');
    d.stop();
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

test('the Minimalist layout stays inside the panel and keeps the map corridor open', () => {
    const inside = (r) => r.x >= 0 && r.y >= 0 && r.x + r.w <= 1920 && r.y + r.h <= 720;
    const at = (key) => ITEMS.find((item) => item.key === key).rect;
    assert.strictEqual(SIDE_W, 550);
    assert.ok(ITEMS.every((item) => inside(item.rect)) && inside(BAND));
    assert.ok(['speed', 'speedUnit'].every((key) => at(key).x + at(key).w <= SIDE_W));
    assert.ok(['power', 'powerUnit', 'stage'].every((key) => at(key).x >= 1920 - SIDE_W));
    assert.ok(['battery', 'range', 'date', 'clock', 'temperature'].every((key) => at(key).y >= BAND.y));
    const car = [CHARGE_ICON, at('battery'), at('range'), TOTAL];
    assert.ok(car.every((r, i) => !i || car[i - 1].x + car[i - 1].w <= r.x), 'charge, range and odometer side by side');
    const energy = ['consumption', 'consumptionUnit'].map(at).concat(TRIP, TRIP_LABEL, RECOVERED, RECOVERED_LABEL, TYRES, TYRE_CAR, TYRE_WARN);
    /* under the gear, over the band, clear of the arc and its 14 px fill */
    energy.forEach((r) => {
        assert.ok(r.y >= at('stage').y + at('stage').h && r.y + r.h <= 646, JSON.stringify(r));
        assert.ok(r.x >= 1920 - SIDE_W && r.x + r.w <= 1920 - 160, JSON.stringify(r));
    });
    const apart = (a, b) => a.x + a.w <= b.x || b.x + b.w <= a.x || a.y + a.h <= b.y || b.y + b.h <= a.y;
    [energy].forEach((set) =>
        set.forEach((a, i) => set.slice(i + 1).forEach((b) => assert.ok(apart(a, b), JSON.stringify([a, b])))));
    assert.ok(at('clock').x >= 1457 && at('clock').x + at('clock').w < at('temperature').x,
        'date and time clear the native gear and temperature');
    assert.strictEqual(at('speed').h, 178);
    assert.strictEqual(at('power').h, 82);
    assert.strictEqual(ITEMS.find((item) => item.key === 'stage').rect.x, 1560);
    const small = Font.fromGlyphs(interGlyphs('SMALL').line, interGlyphs('SMALL').glyphs);
    const big = Font.fromGlyphs(interGlyphs('BIG').line, interGlyphs('BIG').glyphs);
    const samples = { speed: '250', speedUnit: 'km/h', power: '-134', powerUnit: 'kW', range: '999 km',
        battery: '100 %', consumption: '99,9', consumptionUnit: CONS_UNIT, date: '31/12/2026',
        clock: '23:59', temperature: '-40 °C', stage: 'B' };
    for (const item of ITEMS) {
        const font = item.font === 'big' ? big : small;
        assert.ok(font.measure(samples[item.key], item.rect.h, 0).width <= item.rect.w,
            item.key + ': ' + samples[item.key]);
    }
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
        [vd.POWERTRAIN]: { fields: { WheelMomentDrive1: {}, WheelMomentDrive4: {} } },
        [vd.EFFICIENCY]: { fields: { statusDrivingBehavior: {}, statusECOState1: {} } },
        [vd.FASUS]: { fields: { displayDriverAssistenceSystemLongitudinalGuidance: {}, displayDrivingAssistentSystemsMode: {} } },
        'de.bmw.dass.HMIControlAD': { fields: { desiredDisplayedVelocity: {} } },
        [vd.XAD_SPEED]: { fields: { statusDisplaySpeed: {} } },
        [vd.TRAFFIC_SIGNS]: { fields: { displayDriverAssistanceLongitudinal: {} } },
        [vd.MILEAGE_SUPREME]: { fields: { mileageSupreme: odo } },
        [vd.SECURE_MILEAGE]: { fields: { mileage: {} } },
        'de.bmw.infotainment.vehicle.TPMS': { fields: { statusTyrePressure: {}, statusTargetTyrePressure: {} } },
        'de.bmw.infotainment.vehicle.Vehicle': { fields: { statusNewCurrentUnitsStatusExt: {} } },
        'de.bmw.infotainment.misc.MDrive': { fields: { dataDisplayGearbox: gearDisplay } }
    };
    const t = fakeTimers();
    const warns = [];
    const v = new vd.VehicleData({ someip: fakeSomeip(services), now: () => now, log: { info: (m) => infos.push(m), warn: (m) => warns.push(m) }, note: (l) => { if (!/ (subscribed|unavailable: .*)$/.test(l)) notes.push(l); }, sendAcc: () => {},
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

test('VehicleData: what the panel does not use is subscribed only for the ACC trace', () => {
    const built = (o) => {
        const seen = [];
        const t = fakeTimers();
        const v = new vd.VehicleData(Object.assign({ someip: fakeSomeip({}), setTimeout: t.setTimeout, clearTimeout: t.clearTimeout,
            setInterval: t.setInterval, clearInterval: t.clearInterval }, o));
        v._watch = (s) => seen.push(s.field);
        v.start();
        v.stop();
        return seen;
    };
    const noted = ['mainMenuMetadata', 'coverArt', 'statusFESDisplay', 'statusFESDriveDynamics',
        'statusFESDriveStrategy', 'statusDrivingBehavior', 'statusECOState1'];
    const usual = built({}), traced = built({ sendAcc() {} });
    noted.forEach((f) => assert.ok(!usual.includes(f) && traced.includes(f), f));
    ['statusCarSpeed2', 'statusHighVoltageStorage', 'highVoltageStorageInfoToExternal', 'statusPowerRelativHybrid', 'playerMetadata', 'statusFESVehicleDynamicSwitchHMI',
        'statusTyrePressure'].forEach((f) => assert.ok(usual.includes(f), f));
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
    const v = new vd.VehicleData({ someip: sip, now: () => clock, log: { info: (m) => infos.push(m), warn() {} }, note: (l) => notes.push(l), sendAcc: () => {},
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
    await sleep(20);
    assert.strictEqual(reads, 1, 'unchanged: not read again');
    const v1 = c.current().version;
    c.want(COVER_DIR + 'a.jpg', 'song 2');
    assert.strictEqual(c.current(), null, 'another song: none until read');
    await sleep(20);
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
    await sleep(20);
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
    await sleep(5);
    assert.strictEqual(Math.round(v.reading('speed').value), 50, 'the read older than the notification dropped');
    /* the poll: one read at a time, a hung one let go after READ_STALE_MS */
    const poll = t.intervals.find((h) => h.ms === vd.SPEED_READ_MS);
    poll.fn();
    poll.fn();
    poll.fn();
    await sleep(5);
    assert.strictEqual(field.reads.length, 1, 'one read at a time');
    now += vd.READ_STALE_MS;
    poll.fn();
    await sleep(5);
    assert.strictEqual(field.reads.length, 2, 'a read unanswered that long no longer holds the next');
    /* the newer read answers first, then the hung one: the hung one's is older, dropped */
    field.reads.pop()(kmh(61));
    await sleep(5);
    assert.strictEqual(Math.round(v.reading('speed').value), 61);
    field.reads.shift()(kmh(60));
    await sleep(5);
    assert.strictEqual(Math.round(v.reading('speed').value), 61, 'the hung read\'s late answer, older than the newer read\'s, dropped');
    poll.fn();
    await until('speed read', () => field.reads.length === 1);
    now += 3001;
    field.reads.shift()(kmh(90));
    await sleep(5);
    assert.ok(!v.fresh('speed', 3000), 'a slow reply cannot refresh an expired speed');
    /* stopped: undone, nothing after it counts */
    v.stop();
    await sleep(5);
    assert.deepStrictEqual(field.unsubscribed, [1], 'its subscription undone');
    assert.ok(t.intervals.length === 0 && t.timeouts.length === 0, 'no timer left');
    /* started again: one subscription, a late answer of the old one dropped */
    poll.fn();
    await sleep(5);
    assert.strictEqual(field.reads.length, 0, 'the old poll reads nothing');
    v.start();
    await until('subscribed again', () => Object.keys(field.subs).length === 1 && field.reads.length === 1);
    field.reads.shift()(kmh(70));
    await sleep(5);
    assert.strictEqual(Math.round(v.reading('speed').value), 70);
    for (let i = 0; i < 5; i++) {
        v.stop();
        v.start();
    }
    await sleep(10);
    assert.strictEqual(Object.keys(field.subs).length, 1, 'started and stopped five times: one subscription');
    assert.strictEqual(t.intervals.filter((h) => h.ms === vd.SPEED_READ_MS).length, 1, 'one poll');
    /* stopped while the service is still coming: nothing subscribed when it comes */
    v.stop();
    await sleep(5);
    let open;
    proxyGate = { p: new Promise((r) => { open = r; }) };
    v._proxies = {};
    v.start();
    await sleep(5);
    v.stop();
    open();
    await sleep(10);
    assert.strictEqual(Object.keys(field.subs).length, 0, 'the late service: no subscription left');
    assert.ok(t.intervals.length === 0, 'and no poll');
});

test('VehicleData: a decoder that throws or a subscribe that fails never throws out', async () => {
    const t = fakeTimers();
    const someip = { buildTypedProxy: () => { throw new Error('sdk broken'); } };
    const v = new vd.VehicleData({ someip, setTimeout: t.setTimeout, clearTimeout: t.clearTimeout,
        setInterval: t.setInterval, clearInterval: t.clearInterval });
    v.start();
    await until('retries planned', () => t.timeouts.length === vd.SIGNALS.filter((s) => !s.traceOnly).length);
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

function panelTestRig() {
    const vehicle = fakeVehicle(), timers = fakeTimers(), cr = new FakeCr(), messages = [], notes = [];
    const control = { connectedRender: () => true, renderStatus: { target: 'panel', state: 'showing', panel_layout: 'full' },
        holdRender() {}, sendNote(line) { notes.push(line); }, sendDash(live, cover) { messages.push({ live, cover }); } };
    const r = { vehicle, cr, control, messages, notes, now: 0, parked: true };
    vehicle.r.speed = { value: 0 };
    vehicle.parkedForPanelTest = () => r.parked;
    const d = r.d = new Dashboard({ control, vehicle, makeRender: () => cr, makeFont: fakeFont, makeText: fakeText,
        cover: fakeCover(), now: () => r.now, setInterval: timers.setInterval, clearInterval: timers.clearInterval });
    d.start();
    cr.showAll();
    d.tick();
    return r;
}

test('the black iX3 box is not painted by the driving layout, and the retired A–F tests stay off', () => {
    const r = panelTestRig(), d = r.d;
    assert.ok(d.live && d._layout.stepped);
    assert.ok(d._layout.sides.every((side) => side.h === 646 && !side.fs.includes('vec2 core')));
    for (const mode of 'ABCDEF') assert.strictEqual(d.setPanelTest(mode), 'off');
    assert.ok(d.live && !r.cr.closed);
    d.stop();
});

function sceneRig() {
    const r = panelTestRig();
    r.rs = r.control.renderStatus;
    r.rs.panel_probe = 'off';
    r.rs.panel_probe_max = 'P';
    r.control.sendDash = (live, cover, stats, chosenTheme, probe) => r.messages.push({ live, cover, probe });
    r.d._makeRender = () => {
        r.cr = new FakeCr();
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
        const r = sceneRig();
        r.messages.length = 0;
        for (const mode of 'GHIJK') {
            r.show(mode);
            const layers = Object.values(r.cr.layers);
            const limit = mode === 'I' ? 624 : 646;
            const below = layers.filter((l) => l.y + l.h > limit).map((l) => [l.x, l.y, l.w, l.h]);
            assert.deepStrictEqual(below, mode === 'H' ?
                [[0, 646, 1196, 16], [1196, 646, 228, 12], [1424, 646, 496, 16]] : [], mode + JSON.stringify(below));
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
});

test('L–P: restore live readings in stages and keep the native gear free through O', () => {
        const r = sceneRig(), d = r.d;
        Object.assign(r.vehicle.r, { gear: { value: 'P' }, battery: { value: 43 }, range: { value: 148 },
            temperature: { value: 27 }, clock: { value: -180 }, driveMode: { value: 'ECO PRO' } });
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
                assert.ok(layers.some((l) => l.kind === 'effect' && l.x === 0 && l.y === 624 && l.w === 1920 && l.h === 96));
                assert.strictEqual(right.h, 660);
                continue;
            }
            const strips = layers.filter((l) => l.kind === 'effect' && l.z === 0 && l.y >= 646)
                .map((l) => [l.x, l.y, l.w, l.h]);
            const expected = [[0, 646, 1196, 16], [1196, 646, 228, 12], [1424, 646, 496, 16]];
            if (mode !== 'L') expected.push([0, 662, 588, 58]);
            if ('NO'.includes(mode)) expected.push([1460, 662, 460, 58]);
            if (mode === 'O') expected.push([680, 658, 652, 62]);
            assert.deepStrictEqual(strips, expected, mode);
            for (const l of layers.filter((l) => l.y + l.h > 662)) {
                assert.ok(l.x + l.w <= 1332 || l.x >= 1460, 'no layer over the gear');
                assert.ok(l.x + l.w <= 588 || l.x >= 680, 'no layer over the belt indicator');
            }
        }
        d.stop();
        assert.ok(!r.last().live && r.cr.closed);
});

test('stepped panel: first heartbeat, card readings, native openings and an old map service', () => {
        const messages = [], timers = fakeTimers(), vehicle = fakeVehicle(), renders = [];
        const rs = { target: 'panel', state: 'showing', panel_layout: 'full', panel_probe: 'off', panel_probe_max: 'P' };
        const control = { connectedRender: () => true, renderStatus: rs,
            holdRender() {}, sendDash: WazeClusterControl.prototype.sendDash, render: { send(m) { messages.push(m); } } };
        vehicle.parkedForPanelTest = () => true;
        vehicle.r = { speed: { value: 0 }, gear: { value: 'P' }, battery: { value: 42 }, range: { value: 147 },
            consumption: { value: 40.9 }, driveMode: { value: 'ECO PRO' } };
        const d = new Dashboard({ control, vehicle, makeRender: () => {
            const cr = new FakeCr();
            renders.push(cr);
            return cr;
        }, makeFont: fakeFont, makeText: fakeText, cover: fakeCover(), now: () => 0,
        setInterval: timers.setInterval, clearInterval: timers.clearInterval });
        const last = () => messages[messages.length - 1];
        d.start();
        assert.strictEqual(messages.length, 0);
        const first = renders[0];
        first.showAll();
        d.tick();
        assert.ok(d.live && !d.preparingPanelTest());
        assert.strictEqual(messages.length, 1, 'direct entry without a timed probe');
        assert.strictEqual(last().panel_layout, 'stepped');
        assert.strictEqual(last().panel_probe, undefined);
        assert.strictEqual(last().theme, 'minimal');
        const cover = last().cover.split(';').map((v) => v.split(',').map(Number));
        assert.ok(cover.every(([, y, , h]) => y + h <= 646));
        assert.strictEqual(cover.length, 8, 'only the bezel can skip map blocks behind the fades');
        assert.ok(cover.every(([, y, , h]) => y + h <= 132));
        assert.ok(d._layout.sides.every((side) => side.h === 646 && !side.fs.includes('vec2 core')));
        assert.strictEqual(d.setPanelTest('E'), 'off');
        assert.ok(d.canSceneTest('O'));
        assert.ok(!d._mode && !d._odo && d._way && d._energy && d._weekday);
        assert.strictEqual(first.layers[d._texts.range.ref].text, '147 km');
        assert.strictEqual(first.layers[d._texts.battery.ref].text, '42 %');
        const gear = first.layers[d._texts.stage.ref], kw = first.layers[d._texts.powerUnit.ref];
        assert.ok(gear.y >= kw.y + kw.h && gear.y + gear.h <= 646 && gear.x + gear.w / 2 === kw.x + kw.w / 2,
            'the gear is centred under the power, clear of the native band');
        for (const [value, text, color] of [['R', 'R', [1, 0.62, 0.2, 1]], ['N', 'N', [1, 1, 1, 1]],
            ['D5', 'D', [0.42, 0.9, 0.58, 1]], ['B', 'B', [0.33, 0.66, 1, 1]], [null, '-', [1, 1, 1, 1]],
            ['P', 'P', [1, 0.3, 0.27, 1]]]) {
            vehicle.r.gear = value && { value };
            d.tick();
            assert.strictEqual(gear.text, text);
            assert.deepStrictEqual(gear.color, color, text);
        }
        const [power, range, battery] = ['power', 'range', 'battery'].map((key) => first.layers[d._texts[key].ref]);
        const bar = first.layers[d._bars.range];
        const [consumption, unit] = ['consumption', 'consumptionUnit'].map((key) => first.layers[d._texts[key].ref]);
        assert.ok(power.x >= 1370 && power.y + power.h <= 646, 'power stays in the right instrument');
        assert.ok([consumption, unit].every((r) => r.y >= gear.y + gear.h && r.y + r.h <= 646), 'the trip under the gear, over the band');
        assert.ok([bar, battery, range].every((r) => r.y >= 662 && r.x + r.w <= 588), 'the charge and the range in the band');
        assert.ok(bar.x + bar.w <= battery.x && battery.x + battery.w <= range.x && range.y === battery.y);
        assert.ok(consumption.x + consumption.w <= unit.x);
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
        delete rs.panel_layout;
        d.tick();
        assert.ok(first.closed && !d.live, 'an old service would cover the native gear');
        assert.deepStrictEqual(last(), { cmd: 'dash', live: '0' });
        d.tick();
        assert.strictEqual(renders.length, 1);
        rs.panel_layout = 'full';
        d.tick();
        renders[1].showAll();
        d.tick();
        assert.strictEqual(last().panel_layout, 'stepped');
        vehicle.freshSpeed = false;
        d.tick();
        assert.deepStrictEqual(last(), { cmd: 'dash', live: '0' });
        d.stop();
});

test('stepped instruments: parked L restores the reference scene and exits to the segmented layout', () => {
    const r = sceneRig();
    r.rs.panel_layout = 'stepped';
    r.step(15);
    assert.ok(r.d.live && r.d._layout.stepped);
    r.show('L');
    assert.ok(r.d._texts.stage && !r.d._layout.stepped);
    assert.strictEqual(r.cr.layers[r.d._bars.range].y, 419);
    r.d.setPanelTest('off');
    r.rs.panel_probe = 'off';
    r.step(15);
    assert.ok(r.d.live && r.d._layout.stepped && r.cr.layers[r.d._texts.stage.ref].x === 1560);
    r.d.stop();
});

test('stepped instruments: readings fit, music has room and missing charge never appears as zero', () => {
        const vehicle = fakeVehicle(), cr = new FakeCr(), timers = fakeTimers();
        cr.font = () => 1000;
        const values = { speed: 200, powerKw: -134, gear: 'B', range: 999, battery: 100,
            song: 'Forever Young\nImagine Dragons', progress: { pos: 83, total: 298 } };
        for (const key of Object.keys(values)) vehicle.r[key] = { value: values[key] };
        const control = { connectedRender: () => true,
            renderStatus: { target: 'panel', state: 'showing', panel_layout: 'full' }, holdRender() {}, sendDash() {} };
        const d = new Dashboard({ control, vehicle, makeRender: () => cr, makeText: fakeText, cover: fakeCover(),
            setInterval: timers.setInterval, clearInterval: timers.clearInterval });
        d.start();
        cr.showAll();
        d.tick();
        assert.ok(d.live && d._layout.stepped);
        for (const key of ['speed', 'power', 'battery', 'range']) {
            const l = cr.layers[d._texts[key].ref];
            assert.ok(d._fonts[key === 'speed' ? 'big' : 'small'].measure(l.text, l.h, 0).width <= l.w, l.text);
        }
        assert.strictEqual(cr.layers[d._song.title.ref].text, 'Forever Young');
        assert.strictEqual(cr.layers[d._song.artist.ref].text, 'Imagine Dragons');
        assert.ok(cr.layers[d._song.bar].visible && d._layout.song.bar.x + d._layout.song.bar.w <= 550);
        assert.strictEqual(d._layout.song.room, 308);
        assert.strictEqual(cr.layers[d._song.title.ref].h, 37);
        assert.strictEqual(cr.layers[d._song.artist.ref].h, 33);
        const icon = cr.layers[d._bars.range].fs;
        assert.ok(icon.includes('step(u_level,0.195)') && icon.includes('step(u_level,0.095)'), 'the icon at the limits of the number');
        vehicle.r.battery.value = 15;
        d.tick();
        assert.deepStrictEqual(cr.layers[d._texts.battery.ref].color, AMBER);
        vehicle.r.battery.value = 0;
        d.tick();
        assert.deepStrictEqual(cr.layers[d._texts.battery.ref].color, RED);
        assert.strictEqual(cr.layers[d._texts.battery.ref].text, '0 %');
        assert.deepStrictEqual(cr.layers[d._bars.range].uniforms.u_level, [0]);
        delete vehicle.r.battery;
        d.tick();
        assert.strictEqual(cr.layers[d._texts.battery.ref].text, '-- %');
        assert.deepStrictEqual(cr.layers[d._bars.range].uniforms.u_level, [-1]);
        d.stop();
});

test('L–P: older producers retain G–K without starting unsupported scenes', () => {
    const r = sceneRig();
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
    for (const why of ['old', 'park', 'notification', 'disabled', 'lost', 'stalled', 'expired', 'refused', 'route', 'failed', 'disconnect', 'stop']) {
        const r = sceneRig();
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
            if (why === 'stop') r.d.stop();
            if (r.d.panelTest() !== 'off') r.step();
        }
        assert.strictEqual(r.d.panelTest(), 'off', why);
        assert.ok(!r.last().live, why);
        r.d.stop();
    }
});

test('dashboard: Minimalist shows the weekday, full date and time together across local midnight', () => {
    const vehicle = fakeVehicle(), timers = fakeTimers();
    let now = Date.UTC(2026, 11, 21, 2, 59, 59);
    vehicle.now = () => now;
    vehicle.r.speed = { value: 64 };
    vehicle.r.clock = { value: -180 };
    let cr;
    const control = { connectedRender: () => true, renderStatus: { target: 'panel', state: 'showing', panel_layout: 'full' },
        holdRender() {}, sendDash() {} };
    const d = new Dashboard({ control, vehicle, makeRender: () => (cr = new FakeCr()), makeFont: fakeFont,
        makeText: fakeText, language: () => 'pt-BR', setInterval: timers.setInterval, clearInterval: timers.clearInterval,
        cover: fakeCover() });
    const glyphs = interGlyphs('TEXT'), font = Font.fromGlyphs(glyphs.line, glyphs.glyphs);
    const digits = interGlyphs('SMALL'), clockFont = Font.fromGlyphs(digits.line, digits.glyphs);
    d.start();
        const layer = (k) => cr.layers[d._texts[k].ref];
        const day = cr.layers[d._weekday.text.ref], date = layer('date'), time = layer('clock');
        assert(day.x >= 1457 && day.x + day.w <= time.x && day.y + day.h <= date.y);
        assert(date.y + date.h <= 720 && time.x + time.w < layer('temperature').x);
        for (let minute = 0; minute < 24 * 60; ++minute) {
            const label = clockText({ value: 0 }, minute * 60000).time;
            assert(clockFont.measure(label, time.h, 0).width <= time.w, label);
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
    d.stop();
});

test('dashboard: Minimalist typography fits extreme readings', () => {
    const vehicle = fakeVehicle(), timers = fakeTimers();
    vehicle.now = () => Date.UTC(2026, 11, 21, 20, 34);
    const values = { speed: 200, powerKw: -134, gear: 'B', consumption: 99.9, range: 999,
        temperature: -50, battery: 100, clock: 0, song: 'A very long title for the small panel\nA very long artist name',
        progress: { pos: 127, total: 369 } };
    Object.keys(values).forEach((k) => { vehicle.r[k] = { value: values[k] }; });
        const cr = new FakeCr();
        cr.font = () => 1000;
        const control = { connectedRender: () => true, renderStatus: { target: 'panel', state: 'showing', panel_layout: 'full' },
            holdRender() {}, sendDash() {} };
        const d = new Dashboard({ control, vehicle, makeRender: () => cr, makeText: fakeText, cover: fakeCover(),
            setInterval: timers.setInterval, clearInterval: timers.clearInterval });
        d.start();
        cr.showAll();
        d.tick();
        assert(d.live);
        for (const it of d._layout.items) {
            const r = it.rect, label = cr.layers[d._texts[it.key].ref].text;
            assert(d._fonts[it.font].measure(label, r.h, 0).width <= r.w, label);
        }
        for (const field of ['title', 'artist']) {
            const l = cr.layers[d._song[field].ref];
            assert(d._layout.song.room >= songWidth(l.text) * l.h / 40, l.text);
        }
        assert(cr.layers[d._song.bar].visible);
        d.stop();
});

test('dashboard: independent heartbeat requires a new refresh, all layers and fresh speed', () => {
    const timers = fakeTimers(), vehicle = fakeVehicle(), cr = new FakeCr(), live = [];
    let now = 0, full = 0;
    vehicle.poll = () => ++full;
    vehicle.r.speed = { value: 12 };
    const control = { connectedRender: () => true, renderStatus: { target: 'panel', state: 'showing', panel_layout: 'full' },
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
    const control = { connectedRender: () => true, renderStatus: { target: 'panel', state: 'showing', panel_layout: 'full' },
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
    const control = { connectedRender: () => true, renderStatus: { target: 'panel', state: 'showing', panel_layout: 'full' },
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

test('dashboard: the gear follows its notification every 100 ms, ahead of the power read', () => {
    const timers = fakeTimers(), vehicle = fakeVehicle(), cr = new FakeCr();
    vehicle.r = { speed: { value: 0 }, powerKw: { value: 1 }, gear: { value: 'P' } };
    const control = { connectedRender: () => true,
        renderStatus: { target: 'panel', state: 'showing', panel_layout: 'full' }, holdRender() {}, sendDash() {} };
    const d = new Dashboard({ control, vehicle, makeRender: () => cr, makeFont: fakeFont, makeText: fakeText,
        setInterval: timers.setInterval, clearInterval: timers.clearInterval, cover: fakeCover() });
    d.start();
    cr.showAll();
    const timer = timers.intervals[0], gear = cr.layers[d._texts.stage.ref];
    let atPoll = null;
    vehicle.pollPower = () => { atPoll = gear.text; };
    for (const [value, color] of [['R', [1, 0.62, 0.2, 1]], ['N', [1, 1, 1, 1]], ['D', [0.42, 0.9, 0.58, 1]], ['B', [0.33, 0.66, 1, 1]]]) {
        vehicle.r.gear = { value };
        timer.fn();
        assert.strictEqual(gear.text, value, 'shown on the next 100 ms tick');
        assert.strictEqual(atPoll, value, 'before the power read');
        assert.deepStrictEqual(gear.color, color);
    }
    let writes = 0;
    d._texts.stage.set = () => { writes++; return true; };
    for (let i = 0; i < 10; i++) timer.fn();
    assert.strictEqual(writes, 0, 'an unchanged gear is not sent again');
    d.stop();
});

test('dashboard: a delayed power poll cannot hold back the newest speed', () => {
    const timers = fakeTimers(), vehicle = fakeVehicle(), cr = new FakeCr();
    vehicle.r = { speed: { value: 30 }, powerKw: { value: 10 } };
    let speedAtPoll = null, d;
    vehicle.pollPower = () => { speedAtPoll = cr.layers[d._texts.speed.ref].text; };
    const control = { connectedRender: () => true, renderStatus: { target: 'panel', state: 'showing', panel_layout: 'full' },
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
    const control = { connectedRender: () => true, renderStatus: { target: 'panel', state: 'showing', panel_layout: 'full' },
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
    assert.strictEqual(text('power').text, '0', 'pass through zero before regeneration');
    assert.strictEqual(text('powerUnit').text, 'kW');
    assert.notDeepStrictEqual(text('power').color, REGEN);
    assert.deepStrictEqual(cr.layers[d._bars.power].uniforms.u_level, [powerLevel(0)]);
    assert.strictEqual(text('consumption').text, '18,0');
    assert.deepStrictEqual([full, power, live], [1, 1, 0]);
    for (const [kw, shown] of [[-25, -15], [-25, -25], [-24.2, -24.8]]) {
        vehicle.r.powerKw.value = kw;
        timer.fn();
        assert.strictEqual(text('power').text, String(Math.round(shown)));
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
    assert.strictEqual(text('power').text, '84', 'needle fallback');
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
    const control = { connectedRender: () => true, renderStatus: { target: 'panel', state: 'showing', panel_layout: 'full' }, sendDash() {} };
    const d = new Dashboard({ control, vehicle, makeRender: () => cr, makeFont: fakeFont, makeText: fakeText,
        now: () => now, cover: fakeCover() });
    const sample = (value, dt = 100) => {
        now += dt;
        vehicle.r.powerKw = value === null ? null : { value };
        d.tick();
        return cr.layers[d._texts.power.ref].text;
    };
    assert.strictEqual(sample(0), '0');
    const bar = d._bars.power;
    assert.strictEqual(moves.length, 0, 'first sample has no invented starting point');
    assert.strictEqual(sample(40), '10');
    assert.strictEqual(vehicle.r.powerKw.value, 40, 'display filter leaves the vehicle reading alone');
    assert.strictEqual(sample(40), '30');
    assert.strictEqual(sample(40), '40');
    assert.strictEqual(moves.length, 3);
    [10, 30, 40].forEach((end, i) => {
        const { ref, opts } = moves[i];
        assert.strictEqual(ref, bar);
        assert.strictEqual(opts.property, 'uniform');
        assert.strictEqual(opts.name, 'u_level');
        assert.deepStrictEqual(opts.keys, [[0, powerLevel([0, 10, 30][i])], [100, powerLevel(end)]]);
        if (i) assert.strictEqual(opts.anim, 7, 'replace the same animation');
    });
    assert.strictEqual(sample(40), '40');
    assert.strictEqual(moves.length, 3, 'no animation for steady power');
    assert.strictEqual(sample(-20), '0');
    assert.strictEqual(sample(-20), '-5');
    assert.strictEqual(sample(-20), '-20');
    assert.strictEqual(sample(20), '0');
    assert.strictEqual(sample(null), ' ');
    assert.deepStrictEqual(stops[stops.length - 1], [bar, 7]);
    assert.deepStrictEqual(cr.layers[bar].uniforms.u_level, [-1]);
    assert.strictEqual(sample(30), '30');
    assert.strictEqual(sample(-50, 1000), '-50');
    control.renderStatus.state = 'hidden';
    sample(20);
    control.renderStatus.state = 'showing';
    assert.strictEqual(sample(10), '10');
    cr.animate = () => 0;
    assert.strictEqual(sample(30), '15');
    assert.deepStrictEqual(cr.layers[bar].uniforms.u_level, [powerLevel(15)], 'static fallback');
    cr.animate = () => 8;
    assert.strictEqual(sample(30), '25');
    cr.emit('refused', 'animate', bar, 'unavailable');
    assert.deepStrictEqual(cr.layers[bar].uniforms.u_level, [powerLevel(25)]);
    assert.strictEqual(sample(30), '30');
    assert.deepStrictEqual(cr.layers[bar].uniforms.u_level, [powerLevel(30)]);
    cr.emit('disconnected');
    assert.strictEqual(sample(-15), '-15', 'no replay of old power on reconnect');
});

test('battery, range and power: only the car\'s, nothing read from another app', () => {
    const v = new vd.VehicleData({ someip: fakeSomeip({}) });
    v._readings.range = { value: 229, at: 1 };
    assert.strictEqual(v.reading('battery'), null, 'a car that does not send it: none');
    assert.strictEqual(v.reading('range').value, 229, 'then its own range');
    assert.strictEqual(v.reading('powerKw'), null);
    v._readings.battery = { value: 86.3, at: 1 };
    assert.strictEqual(batteryText(v.reading('battery')), '86 %');
    const src = require('path').join(__dirname, '..', 'src');
    fs.readdirSync(src).forEach((f) => assert.ok(!/mgu-edrive/.test(fs.readFileSync(src + '/' + f, 'utf8')), f));
    /* the power: with the learned scale first, else the needle's estimate */
    assert.strictEqual(powerText({ value: 40 }, { value: -23.4 }), '-23 kW');
    assert.ok(powerRegen(null, { value: -23.4 }) && !powerRegen(null, { value: 12 }));
    assert.strictEqual(powerText(null, { value: 0.4 }), '0 kW');
    assert.strictEqual(powerText({ value: 40 }, null), '84 kW');
    assert.strictEqual(powerText(null, null), ' ');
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
    const control = { connectedRender: () => true, renderStatus: { target: 'panel', state: 'showing', panel_layout: 'full' }, sendDash() {} };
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
    assert.strictEqual(d._song.time, undefined, 'the enlarged row spends no space on a timer');
    assert.deepStrictEqual(cr.layers[d._song.bar].uniforms.u_level, [1], 'the full track remains visible');
    assert.deepStrictEqual(cr.layers[d._song.bar].uniforms.u_pos, [2 / 184], 'the current position remains visible');
    vehicle.r.song = { value: 'Next track\nNext artist' };
    d.tick();
    assert.strictEqual(text('title'), 'Next track');
});

test('dashboard: the enlarged song row stays in the left fade and never holds the map back', async (render) => {
    render._set('showing', 'panel', 'p', null);
    const { control, vehicle, crs, d, dash } = dashRig(render);
    vehicle.r.speed = { value: 50 };
    d.start();
    await until('status', () => control.renderStatus && control.renderStatus.state === 'showing');
    d.tick();
    const cr = crs[0], song = d._song;
    const layers = [song.note.ref, song.cover, song.artist.ref, song.title.ref, song.bar].map((ref) => cr.layers[ref]);
    assert.ok(layers.every((layer) => layer.x >= 0 && layer.x + layer.w <= SIDE_W && layer.y + layer.h <= 646));
    assert.deepStrictEqual([layers[1].x, layers[1].y, layers[1].w, layers[1].h], [80, 498, 64, 64]);
    assert.deepStrictEqual([layers[3].x, layers[3].y, layers[3].w, layers[3].h], [156, 498, 308, 37]);
    assert.deepStrictEqual([layers[2].x, layers[2].y, layers[2].w, layers[2].h], [156, 536, 308, 33]);
    assert.deepStrictEqual([layers[4].x, layers[4].y, layers[4].w, layers[4].h], [74, 574, 396, 14]);
    assert.ok(layers.every((layer) => layer.visible === false), 'no song: none');
    vehicle.r.song = { value: 'We Can’t Stop\nBoyce Avenue, Bea Miller' };
    vehicle.r.progress = { value: { pos: 83, total: 225 } };
    cr.showAll();
    d.tick();
    await until('live', () => dash().length === 1);
    assert.strictEqual(cr.layers[song.title.ref].text, 'We Can’t Stop');
    assert.strictEqual(cr.layers[song.artist.ref].text, 'Boyce Avenue, Bea Miller');
    assert.ok([layers[0], layers[2], layers[3], layers[4]].every((layer) => layer.visible));
    assert.strictEqual(layers[1].visible, false, 'cover stays hidden until artwork is available');
    d.stop();
});

test('the song progress uses the full widened bar', () => {
    assert.strictEqual(vd.progressOf({ elapsedTime: 83, totalTime: 225 }), '83/225');
    assert.strictEqual(vd.progressOf({ position: 83500, duration: 225000 }), '83/225', 'in ms');
    assert.strictEqual(vd.progressOf({ current: '1:23', total: '3:45' }), '83/225', 'as m:ss');
    assert.strictEqual(vd.progressOf({ position: 83 }), null, 'no length');
    assert.strictEqual(vd.progressOf({ position: 300, duration: 225 }), null, 'past the length');
    const l = songLayout({ value: 'A\\nB\\nB' });
    const start = songProgressLayout(l, { pos: 3, total: 225 });
    const end = songProgressLayout(l, { pos: 224, total: 225 });
    assert.deepStrictEqual([start.barLevel, end.barLevel], [1, 1]);
    assert.ok(start.pos < end.pos && start.pos > 0 && end.pos < 1);
    assert.strictEqual(songProgressLayout(l, null), null);
    assert.strictEqual(songProgressLayout(null, { pos: 1, total: 2 }), null);
    assert.deepStrictEqual(SONG_BAR, { x: 74, y: 574, w: 396, h: 14 });
    const { songBarFs } = require('../src/dashboard.js');
    assert.ok(!/(float \w+=|vec\d\(|mix\(|[-+*\/<>,]\s*)-?\d+(?![\d.])/.test(
        songBarFs(SONG_BAR.w, SONG_BAR.h).replace(/vec[234]|mat\d/g, 'V')));
});

test('stepped panel: the time played and the song\'s length under the bar\'s ends, with the bar', () => {
    assert.deepStrictEqual([0, 9.9, 83, 240, 3599, 3600, 3723].map(songTime), ['0:00', '0:09', '1:23', '4:00', '59:59', '1:00:00', '1:02:03']);
    const r = steppedRig(), { d, vehicle } = r, s = d._song;
    const at = () => s.times.map(r.at);
    vehicle.r.song = { value: 'Title\nArtist\nArtist\n' };
    r.step(500);
    assert.ok(at().every((l) => !l.visible) && !r.cr.layers[s.bar].visible, 'no duration: neither the bar nor the times');
    vehicle.r.progress = { value: { pos: 83, total: 240 } };
    r.step(500);
    assert.ok(at().every((l) => l.visible) && r.cr.layers[s.bar].visible);
    assert.deepStrictEqual(at().map((l) => [l.text, l.align]), [['1:23', 'left'], ['4:00', 'right']]);
    vehicle.r.progress = { value: { pos: 84, total: 240 } };
    r.step(500);
    assert.deepStrictEqual(at().map((l) => l.text), ['1:24', '4:00']);
    /* the longest: each in its rect, clear of the other, the bar and the stats */
    assert.ok(d._fonts.text.measure('10:00:00', SONG_POS.h, 0).width <= SONG_POS.w);
    assert.ok(SONG_POS.x + SONG_POS.w <= SONG_TOTAL.x && SONG_TOTAL.x + SONG_TOTAL.w === SONG_RIGHT);
    assert.ok(SONG_POS.y >= SONG_BAR.y + SONG_BAR.h && SONG_POS.y + SONG_POS.h <= NERD_LEFT.y);
    assert.ok(Array.from('0123456789:').every((c) => interGlyphs('TEXT').glyphs.some((g) => g.char === c)));
    vehicle.r.song = null;
    r.step(500);
    assert.ok(at().every((l) => !l.visible), 'no song: none');
    d.stop();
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
    [icon, speed, unit].forEach((l) => assert.ok(l.x >= 0 && l.x + Math.min(l.w, 60) <= SIDE_W &&
        l.y >= unitY && l.y + l.h <= SONG.y, 'between km/h and the song: ' + JSON.stringify([l.x, l.y, l.w, l.h])));
    assert.ok(icon.x < speed.x && speed.x < unit.x, 'icon, speed, km/h');
    const left = icon.x, right = 2 * ACC_X - (unit.x + 'km/h'.length * 26 * 0.55);
    assert.ok(Math.abs(left - right) <= 1, 'centred: ' + left + ' ' + right);
    vehicle.r.acc = { value: { state: 'standby', speed: 90 } };
    timers.intervals.find((t) => t.ms === 100).fn();
    assert.ok(speed.text === '90' && speed.color === LABEL && icon.uniforms.u_on[0] === 0 && icon.visible === true,
        'grey standby on the fast notification path');
    vehicle.r.acc = { value: { state: 'on', speed: null } };
    d.tick();
    assert.ok(icon.visible === true && speed.visible === false && unit.visible === false && icon.uniforms.u_on[0] === 1,
        'no set speed known: the icon alone, green');
    assert.strictEqual(icon.x, Math.round(ACC_X - ACC_ICON_W / 2), 'the icon alone centred');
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
    const room = SONG_ROOM * 40 / SONG_TEXT_H;
    const artistRoom = SONG_ROOM * 40 / SONG_ARTIST_H;
    assert.ok(!h.bottom.endsWith('…'), 'that title whole');
    const hmi = songLayout({ value: 'Alphaville\nStrange Attractor\nAlphaville' });
    assert.deepStrictEqual([hmi.top, hmi.bottom], ['Alphaville', 'Strange Attractor'], 'the head unit\'s lines: the artist above');
    const a = songLayout({ value: 'Bohemian Rhapsody - Remastered 2011 (Live at Wembley Stadium)\nQueen' });
    assert.ok(a.bottom.endsWith('…') && a.top === 'Queen' && songWidth(a.bottom) <= room, JSON.stringify(a));
    const b = songLayout({ value: 'Song\n' + 'Very Long Artist Name '.repeat(6) });
    assert.ok(b.top.endsWith('…') && songWidth(b.top) <= artistRoom && b.bottom === 'Song', JSON.stringify(b));
    const radio = songLayout({ value: 'Radio Eldorado\n\n' });
    assert.deepStrictEqual([radio.top, radio.bottom], ['', 'Radio Eldorado'], 'one line');
    assert.strictEqual(songLayout({ value: '漢字\n漢' }), null, 'nothing the font has: none');
    assert.strictEqual(songLayout({ value: 'Café 🎵  Noir\nArtist' }).bottom, 'Café Noir');
    assert.strictEqual(songLayout(null), null);
    assert.strictEqual(songLayout({ value: 3 }), null);
    assert.deepStrictEqual([SONG_TOP_Y, SONG_BOTTOM_Y, SONG_ONE_Y], [498, 536, 512]);
    assert.deepStrictEqual([SONG_TEXT_H, SONG_ARTIST_H], [37, 33]);
    assert.ok(SONG_BOTTOM_Y >= SONG_TOP_Y + SONG_TEXT_H, 'the lines apart');
    assert.ok(SONG_TITLE_X + SONG_ROOM === SONG_RIGHT && SONG_RIGHT <= SIDE_W - 16, 'the lines inside the fade');
    assert.ok(SONG_COVER_R > 0 && SONG_COVER_R <= SONG_COVER / 4);
    assert.ok(SONG_BAR.x >= 0 && SONG_BAR.x + SONG_BAR.w <= SIDE_W, 'progress stays inside the fade');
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
        assert.strictEqual(refs.length, 9 + ITEMS.length + 11 + 4 + 3 + 8,
            'the fades, band pieces, charge, every readout, song and its times, trip, odometer and charge on arrival, stats, weekday, cruise control, recovered energy and tyres');
        const songRefs = [d._song.note.ref, d._song.cover, d._song.artist.ref, d._song.title.ref, d._song.bar];
        const readoutRefs = d._required;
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
        const byKey = (k) => cr.layers[d._texts[k].ref];
        const bar = cr.layers[d._bars.range];
        assert.deepStrictEqual(bar.uniforms.u_level, [-1], 'the range bar empty with no charge');
        vehicle.r.battery = { value: 84.6 };
        d.tick();
        assert.deepStrictEqual(bar.uniforms.u_level, [0.85], 'filled as far as the charge');
        delete vehicle.r.battery;
        const pbar = cr.layers[d._bars.power];
        assert.deepStrictEqual(pbar.uniforms.u_level, [-1], 'the power bar empty with no power');
        vehicle.r.powerKw = { value: -25 };
        d.tick();
        assert.deepStrictEqual(pbar.uniforms.u_level, [powerLevel(-25)], 'recuperating 25 kW: left of 0');
        delete vehicle.r.powerKw;
        d.tick();
        assert.deepStrictEqual(['speed', 'speedUnit', 'temperature', 'range', 'battery'].map((k) => byKey(k).text),
            ['87', 'km/h', '-- °C', '-- km', '-- %']);
        assert.strictEqual(byKey('stage').text, 'D');
        assert.deepStrictEqual(byKey('stage').color, [0.42, 0.9, 0.58, 1], 'D green');
        vehicle.r.gear = { value: 'R' };
        d.tick();
        assert.strictEqual(byKey('stage').text, 'R');
        assert.deepStrictEqual(byKey('stage').color, [1, 0.62, 0.2, 1], 'R orange');
        vehicle.r.gear = { value: 'B' };
        d.tick();
        assert.strictEqual(byKey('stage').text, 'B');
        assert.deepStrictEqual(byKey('stage').color, [0.33, 0.66, 1, 1], 'B blue');
        vehicle.r.gear = { value: 'P' };
        d.tick();
        assert.strictEqual(byKey('stage').text, 'P');
        assert.deepStrictEqual(byKey('stage').color, [1, 0.3, 0.27, 1], 'P red');
        vehicle.r.gear = { value: 'N' };
        d.tick();
        assert.strictEqual(byKey('stage').text, 'N');
        assert.deepStrictEqual(byKey('stage').color, [1, 1, 1, 1], 'N white');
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
        /* live 1 says what need not be drawn: only what the bezel hides,
         * on 4-pixel edges; live 0 says nothing */
        const covers = () => render.received.filter((m) => m.cmd === 'dash').map((m) => m.cover);
        assert.deepStrictEqual(covers(), [COVER_TEXT, COVER_TEXT]);
        /* every rect inside the panel, on 4-pixel edges, none overlapping */
        const { BEZEL } = require('../src/dashboard.js');
        assert.ok(BEZEL.length <= 16);
        BEZEL.forEach((r, i) => {
            assert.ok([r.x, r.y, r.w, r.h].every((v) => v % 4 === 0) && r.w > 0 && r.h > 0 && r.x + r.w <= 1920 && r.y + r.h <= 720);
            BEZEL.slice(i + 1).forEach((o) => assert.ok(o.x >= r.x + r.w || r.x >= o.x + o.w || o.y >= r.y + r.h || r.y >= o.y + o.h));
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
    const p = spawn(bin, [crSock, scenes, '--stdin-clock'], { stdio: ['pipe', 'pipe', 'ignore'] });
    await new Promise((resolve) => p.stdout.once('data', resolve));
    follow(p);
    const render = new FakeRender(RSOCK);
    render.panelLayout = 'full';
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
        assert.strictEqual(d.theme(), 'minimal');
        vehicle.r.powerKw.value = -vehicle.r.powerKw.value;
        await until('power settles in Minimalist', () => d._lastPowerKw === vehicle.r.powerKw.value && !d._powerAnim);
        assert.deepStrictEqual(errors, [], 'the service accepts the fixed Minimalist layout');
        vehicle.r.speed = { value: 0 };
        vehicle.r.gear = { value: 'P' };
        vehicle.parkedForPanelTest = () => true;
        await until('parked panel ready', () => d.canPanelTest(), 3000);
        // Emulate only the map producer's replies. All probe layers and
        // shader uniforms go through the real renderer connection.
        const ack = (probe) => render._broadcast(Object.assign(render._status(), {
            panel_layout: 'stepped', panel_probe: probe, panel_probe_max: 'P', state: ['prepare', 'K'].includes(probe) ? 'off' : 'showing'
        }));
        render.on('command', (msg) => { if (msg.cmd === 'dash') ack(msg.panel_probe || 'off'); });
        ack('off');
        await until('stepped panel ready', () => d.canSceneTest() && d._layout.stepped, 5000);
        await until('stepped heartbeat received', () => render.received.some((m) =>
            m.cmd === 'dash' && m.live === '1' && m.panel_layout === 'stepped'), 3000);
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
        render.panelLayout = 'full';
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
