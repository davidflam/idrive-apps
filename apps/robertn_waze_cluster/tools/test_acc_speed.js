// SPDX-License-Identifier: GPL-3.0-or-later
'use strict';

const assert = require('assert');
const fs = require('fs');
const path = require('path');
const { accOf } = require('../src/vehicle_data.js');

function guidance(raw, req, displayXCC, active) {
    return {
        displayXCC: displayXCC === undefined ? 40 : displayXCC,
        activeFunctionDriverAssistenceSystemLDM: active || 'XCC_AKTIV',
        displayRequestSpeed: req === undefined ? 10 : req,
        valueRequestSpeed: raw
    };
}

function unit() {
    const cases = [
        [0x304, 67], [0xc03, 60], [0x604, 70], [0x203, 50],
        [0x802, 40], [0xe01, 30], [0x703, 55], [0x602, 38],
        [0x500, 5], [0xa0f, 250]
    ];
    for (const [raw, speed] of cases) {
        assert.deepStrictEqual(accOf(guidance(raw)), { state: 'on', speed }, `0x${raw.toString(16)}`);
    }
    assert.deepStrictEqual(accOf(guidance(0x703, 6)), { state: 'standby', speed: 55 });
    assert.deepStrictEqual(accOf({ value: guidance(0x604, 11, 4095) }), { state: 'on', speed: 70 }, 'displayXCC is not the speed');
    assert.deepStrictEqual(accOf({ value: { activeFunctionDriverAssistenceSystemLDM: 'XCC_AKTIV',
        displayRequestSpeed: 10, valueRequestSpeed: 0xc03 } }), { state: 'on', speed: 60 }, 'displayXCC is optional');

    for (const raw of [0, 0x400, 0xb0f, 0x0f0f, 0x1000, 0x1f02, -1, 1.5, '3075', NaN]) {
        assert.deepStrictEqual(accOf(guidance(raw)), { state: 'on', speed: null }, `invalid raw ${String(raw)}`);
    }
    assert.strictEqual(accOf(guidance(0x604, 2)), null, 'unknown request state');
    assert.strictEqual(accOf(guidance(0x604, 10, 40, 'KEINE_LAENGSDYNAMIKFUNKTION_AKTIV')), null, 'inactive');
    assert.strictEqual(accOf(null), null);

    const same = accOf(guidance(0x604));
    assert.strictEqual(accOf(guidance(0x604)), same, 'stable reading reuses the object');
}

function traceLines(trace) {
    return fs.readFileSync(trace, 'utf8')
        .trim().split('\n').filter(Boolean).map((line) => JSON.parse(line));
}

function replay(trace) {
    const records = traceLines(trace).filter((x) => x.source === 'guidance' && x.raw &&
        x.raw.activeFunctionDriverAssistenceSystemLDM === 'XCC_AKTIV');
    assert.ok(records.length > 0, 'active ACC records');
    const changes = [];
    let previous = null;
    let standby = 0;
    for (const record of records) {
        const decoded = accOf(record.raw);
        assert.ok(decoded && decoded.speed !== null, `decodable active record ${record.seq}`);
        if (decoded.state === 'standby') standby++;
        if (decoded.speed !== previous) {
            changes.push(decoded.speed);
            previous = decoded.speed;
        }
    }
    assert.deepStrictEqual(changes, [67, 60, 70, 60, 59, 50, 60, 50, 40, 30, 31, 40, 41, 50, 60, 38, 40, 50, 60, 55]);
    assert.ok(standby > 0, 'standby records retain their programmed speed');
    const flags = records.find((x) => x.raw.displayXCC === 2088);
    assert.ok(flags && accOf(flags.raw).speed === 38, 'displayXCC flags never become a speed');
    console.log(`ACC speed replay: ${records.length} active records, ${changes.length} decoded transitions, ${standby} standby records`);
}

unit();
if (process.argv[2]) replay(path.resolve(process.argv[2]));
else console.log('ACC speed: nibble decoding, state and invalid-input regression passed');
