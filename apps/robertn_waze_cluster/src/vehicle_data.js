// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/**
 * The car's speed, gear, outside temperature, range, battery charge,
 * electric power share, clock and trip average consumption, read over SOME/IP
 * for the readouts drawn over the map when it fills the cluster
 * (dashboard.js).
 *
 *   speed        de.bmw.infotainment.vehicle.Vehicle2 statusCarSpeed2
 *                .speedVehicleCentreOfGravity: km/h = raw x 0.015625,
 *                65535 no value; read again every SPEED_READ_MS, as a car
 *                standing still may notify nothing
 *   gear         de.bmw.infrastructure.VehicleInformation statusGearboxDrive
 *                (.statusActualStageDrive P/R/N/D, .statusActualGearDrive
 *                the gear) or, for cars that never send it, DataPowerTrain2
 *                .statusGearSelectionDrive
 *   temperature  de.bmw.infrastructure.EnvironmentalInformation
 *                ExteriorTemperature.temperatureExterior: C = raw x 0.5 - 40,
 *                255 no value
 *   range        worked out from the battery's charge and what the car
 *                used lately (range_estimate.js); for a car that does not
 *                send its charge de.bmw.infotainment.KombiIF (instance 1)
 *                statusRangeTankStatus.range: km, 0-4094 (4095 no value),
 *                the car's own
 *   battery      the high-voltage battery's charge, 0-100 %: Vehicle2
 *                highVoltageStorageInfoToExternal, the energy in it
 *                (energyDischargeHighVoltageStoragePresentDynamic) as a
 *                share of the most (...MaximalDynamic); an iX3 sent 12243
 *                of 12469 full and 10753 of 12455 after 105 km (its log,
 *                2026-12-22). None for a car without it. CDS
 *                statusBattery2.conditionBatteryChargingCondition is the
 *                12 V battery's
 *   power        de.bmw.infotainment.drivingexcitement.Efficiencytainment2
 *                statusPowerRelativHybrid: the cluster's eDRIVE needle on an
 *                electric car or a plug-in hybrid: the electric drive's and
 *                the recuperation's shares of their most
 *                (displayActualValuePowerRelativeDrivingElectric,
 *                displayActualValuePowerRelativeRecuperation), sent by the
 *                car as they change; kept as one signed share (powerOf),
 *                recuperation negative. The first value is logged as sent.
 *                powerKw: the traction alone, in kW. The needle with the
 *                scale learned from the battery's energy (power_fit.js),
 *                null before; in an electric car whose needle has no value
 *                (an iX3) the battery's current, read about once a second
 *                while driving, times its voltage (LSCDataSink), less what
 *                the car draws standing (battery_power.js)
 *   clock        de.bmw.infotainment.KombiIF (instance 1)
 *                statusShowTimeDate: the cluster's display time, as the
 *                HMI's clock shows it (the head unit's time zone and summer
 *                time); kept as the minutes it is ahead of UTC (clockOffsetOf),
 *                as the Store does
 *   consumption  this drive's average, kWh/100 km: the battery's charge at
 *                the first reading less the one now, over the distance
 *                since (BatteryTrip), from BATTERY_MIN_KM on, none before.
 *                A car that does not send its charge: from TRIP_MIN_KM on
 *                de.bmw.infotainment.KombiIF (instance 1)
 *                statusBordcomputerAverage.consumptionAverage1BC1: the
 *                board computer's average consumption of the trip (the
 *                cluster's BC, reset there) = raw x 0.01, 65535 no value;
 *                kWh/100 km on an electric car (consumptionOf). The SDK's
 *                x 0.1 showed ten times the BC on an iX3 (409,3 for its
 *                40,9; 2026-12-11), so x 0.01; what the car sends is logged
 *                (noteMs) to compare with its BC. An iX3 driving sends 0
 *                there (its log, 2026-12-11), taken as no value.
 *   trip         the distance driven, including a resumed trip, from
 *                the speed summed each poll(); what the
 *                battery got back meanwhile, powerKw while negative and
 *                the car moves (TripEnergy)
 *   tyres        de.bmw.infotainment.vehicle.TPMS statusTyrePressure
 *                .actualValuePressureTyreFLH, FRH, RLH and RRH, and
 *                statusTargetTyrePressure.targetPressureTyreFLH ...: 0.1 of
 *                the car's unit, 65532 and up no value; the unit from
 *                de.bmw.infotainment.vehicle.Vehicle
 *                statusNewCurrentUnitsStatusExt
 *                .unitOfMeasurementAirPressure (1 bar, 2 kPa, 3 psi). As the
 *                Redline app (idrive7-apps) reads them; right on an iX3
 *                (its driver, 2026-12-22).
 *                The manifest names the whole interface: the installer refuses
 *                the app for one field the unit's version lacks.
 *   song         what the HMI shows as playing, from any source:
 *                de.bmw.infotainment.hmi.hmimediastate.HmiMediaState
 *                (instance HMI_CID, the central display's) playerMetadata,
 *                lines of text each with its type (hmiSongOf: on an iX3
 *                with CarPlay, 2026-12-11, the artist and the album, no
 *                title); the title from the phone's player while it plays
 *                the same artist: de.bmw.infotainment.entertainment.
 *                mediaplayer.MediaPlayer currentItemMetadata (instances
 *                CarPlayMedia, AndroidAutoProjected: songOf), with the
 *                file of the album's cover the head unit writes for it
 *                (songWithCover). Each as "first\nsecond\nartist[\ncover]"
 *                (song). Noted for the render's log: those, HmiMediaState's
 *                mainMenuMetadata and, in short (shapeOf), its coverArt
 *                (the album's picture, sent in parts: offset, totalSize;
 *                empty on an iX3 with CarPlay).
 *
 * Each reading is { value, at } (at: Date.now() when it came) or null while
 * none came or its last one had no value. Nothing here throws: a service
 * the car does not have only leaves its reading null, and is logged once.
 * Units are the car's raw ones (km/h, C, km), whatever the car is set to
 * show.
 */
'use strict';

const EventEmitter = require('events');
const { AccTrace } = require('./acc_trace.js');
const { PowerFit } = require('./power_fit.js');
const { DriveState, VERSION } = require('./drive_state.js');
const { RangeEstimate } = require('./range_estimate.js');

const SPEED_READ_MS = 2000;
const SPEED_FRESH_MS = 3000;
/* Keep a bounded confirmation even on notification-only models. Refresh
 * the primary signal with speed where the car exposes getValue. */
const PANEL_PARK_FRESH_MS = 30000;
/* a read not answered in this long no longer holds the next back */
const READ_STALE_MS = 10000;
/* A signal with noteMs: what the car sent goes to note() (the render's log,
 * which Save logs collects) when it changes, at most once in this long. */
const NOTE_MS = 2000;
/* the song's: each change, the head unit's lines coming in steps a song
 * (to see which come when: the phone's player changed from the phone or
 * from the steering wheel) */
const SONG_NOTE_MS = 200;
/* the phone's player not following the head unit's change after this:
 * the head unit's song (another source, or the phone's player naming
 * nothing of a song) */
const SONG_FOLLOW_MS = 1500;
/* a cover the phone's player sends alone this long after its names: the
 * same song's, late */
const SONG_COVER_LATE_MS = 3000;
/* the song's time: sent each second, maybe, so noted seldom */
const PROGRESS_NOTE_MS = 15000;
/* The high-voltage battery's (hvEnergyOf): at most this often,
 * as waze-on-cluster keeps 30 notes a minute (app_note.h). */
const HV_NOTE_MS = 30000;
/* The charge, the consumption and the needle's scale, to compare with
 * the car's own: noted this often. */
const ENERGY_NOTE_MS = 60000;
/* A note's text, at most (app_note.h keeps 300 characters a line): longer
 * ones (noteLen) go as parts, "[1/3]" ... */
const NOTE_PART = 200;
/* A service that is not there yet is asked again this often. */
const RETRY_MS = 15000;

const SPEED_FACTOR = 0.015625;
const SPEED_INVALID = 65535;
const TEMP_INVALID = 255;
const RANGE_MAX = 4094;

function isNum(x) {
    return typeof x === 'number' && isFinite(x);
}

/* statusCarSpeed2 -> km/h, or null */
function speedOf(v) {
    const raw = v && v.speedVehicleCentreOfGravity;
    if (!isNum(raw) || raw < 0 || raw >= SPEED_INVALID) {
        return null;
    }
    return raw * SPEED_FACTOR;
}

/* the gear (statusActualGearDrive): 3..12 gears 1..10, 1 reverse, 2 none
 * (N or P); or its name */
const GEAR_NAMES = { G1: 1, G2: 2, G3: 3, G4: 4, G5: 5, G6: 6, G7: 7, G8: 8, G9: 9, G10: 10, R: -1, N_OR_P: 0 };
function gearOf(x) {
    if (isNum(x)) {
        return x >= 3 && x <= 12 ? x - 2 : x === 1 ? -1 : x === 2 ? 0 : null;
    }
    return typeof x === 'string' && x in GEAR_NAMES ? GEAR_NAMES[x] : null;
}

/* the selector (statusActualStageDrive): names, or P 1, R 2, N 3, D 4; B
 * (the iX3's D with the most recuperation) by its name. Which number the
 * iX3 sends for B is not known yet: the log's notes have what it sends. */
const STAGES = { P: 'P', R: 'R', N: 'N', D: 'D', B: 'B', 1: 'P', 2: 'R', 3: 'N', 4: 'D' };
function stageOf(x) {
    return (isNum(x) || typeof x === 'string') && Object.prototype.hasOwnProperty.call(STAGES, x) ? STAGES[x] : null;
}

/* What the gear readout shows: P, R, N, D, or D and the gear (D3); null
 * when neither says anything. */
function gearText(stage, gear) {
    if (stage === 'D') {
        return gear > 0 ? 'D' + gear : 'D';
    }
    if (stage) {
        return stage;
    }
    if (gear === -1) {
        return 'R';
    }
    return gear > 0 ? 'D' + gear : null;
}

/* statusGearboxDrive -> the readout's text, or null */
function gearboxText(v) {
    if (!v || typeof v !== 'object') {
        return null;
    }
    return gearText(stageOf(v.statusActualStageDrive), gearOf(v.statusActualGearDrive));
}

/* Only the primary gearbox signal may authorize a parked-only cluster test.
 * DataPowerTrain2 can say NP and the display program can say B, neither is
 * sufficient. Both actual fields must independently describe Park. */
function gearboxPark(v) {
    if (!v || typeof v !== 'object') {
        return null;
    }
    const stage = stageOf(v.statusActualStageDrive);
    const gear = gearOf(v.statusActualGearDrive);
    const target = stageOf(v.statusTargetStageDrive);
    const qualifier = v.qualifierStatusActualStageDrive;
    if (stage === null || gear === null || target === null ||
            qualifier !== 1) {
        return null;
    }
    return stage === 'P' && gear === 0 && target === 'P';
}

/* DataPowerTrain2.statusGearSelectionDrive: N 1, R 2, P 3, N or P 4, the
 * gears 1..9 in D 5..13; or its name (_1.._9, N, R, P, NP) */
function selectionText(v) {
    let x = v && v.statusGearSelectionDrive;
    if (typeof x === 'string') {
        const m = /^_?([1-9])$/.exec(x);
        x = m ? Number(m[1]) + 4 : ({ N: 1, R: 2, P: 3, NP: 4 })[x];
    }
    if (!isNum(x)) {
        return null;
    }
    if (x === 1) return 'N';
    if (x === 2) return 'R';
    if (x === 3) return 'P';
    if (x >= 5 && x <= 13) return 'D' + (x - 4);
    return null;   /* 4: N or P, not told apart */
}

/* dataDisplayGearbox.displayProgramGearbox -> 'B' while B is engaged
 * (B_PROGRAMM; DUNKELSCHALTUNG, dark, otherwise), or null */
function programOf(v) {
    return v && v.displayProgramGearbox === 'B_PROGRAMM' ? 'B' : null;
}

/* ExteriorTemperature -> C, or null */
function temperatureOf(v) {
    const raw = v && v.temperatureExterior;
    if (!isNum(raw) || raw < 0 || raw >= TEMP_INVALID) {
        return null;
    }
    return raw * 0.5 - 40;
}

/* statusRangeTankStatus -> km, or null */
function rangeOf(v) {
    const r = v && v.range;
    return isNum(r) && r >= 0 && r <= RANGE_MAX ? r : null;
}

/* statusBattery2 -> the 12 V battery's charge, %, or null (not shown) */
function batteryOf(v) {
    const b = v && v.conditionBatteryChargingCondition;
    return isNum(b) && b >= 0 && b <= 100 ? b : null;
}

/* highVoltageStorageInfoToExternal -> { pct: the high-voltage battery's
 * charge (0-100, not rounded), kwh: what it holds full, now: at the moment } or null. The unit
 * of the energies is not documented: an iX3, 74 kWh usable, sends 12470 for
 * full (2026-12-22), so HV_UNIT_KWH. */
const HV_UNIT_KWH = 74 / 12470;
const HV_RAW_MIN = 500, HV_RAW_INVALID = 65535;
function hvEnergyOf(v) {
    const e = findWith(v, 'energyDischargeHighVoltageStoragePresentDynamic');
    const now = e && e.energyDischargeHighVoltageStoragePresentDynamic;
    const max = e && e.energyDischargeHighVoltageStorageMaximalDynamic;
    if (!isNum(now) || !isNum(max) || now < 0 || now >= HV_RAW_INVALID || max < HV_RAW_MIN || max >= HV_RAW_INVALID || now > max * 1.02) {
        return null;
    }
    return { pct: Math.min(100, now / max * 100), kwh: max * HV_UNIT_KWH, now: now * HV_UNIT_KWH };
}
function hvChargeOf(v) {
    const e = hvEnergyOf(v);
    return e && e.pct;
}

/* statusHighVoltageStorage -> the battery's voltage as sent (0.1 V), or null */
function voltsRawOf(v) {
    const e = findWith(v, 'actualValueVoltageHighVoltageStorage');
    const x = e && e.actualValueVoltageHighVoltageStorage;
    return isNum(x) && x >= 1500 && x <= 10000 ? x : null;
}

/* The object in v (itself, or one nested in a list or struct) that has
 * key, or null. */
function findWith(v, key, depth) {
    if (!v || typeof v !== 'object' || (depth || 0) > 4) {
        return null;
    }
    if (key in v) {
        return v;
    }
    for (const k of Object.keys(v)) {
        const f = findWith(v[k], key, (depth || 0) + 1);
        if (f) {
            return f;
        }
    }
    return null;
}

/* statusPowerRelativHybrid -> the eDRIVE needle as one share: the drive's
 * (0 to 254), or minus the recuperation's while it recuperates; null with
 * either missing or not a value (255), and with both above 0, which the
 * needle cannot be: an iX3 sends 15 and 15 all the time, driven or parked
 * (its log, 2026-12-22), so its power is read from the battery
 * (battery_power.js). */
const SHARE_MAX = 254;
function powerOf(v) {
    const e = findWith(v, 'displayActualValuePowerRelativeDrivingElectric');
    const d = e && e.displayActualValuePowerRelativeDrivingElectric;
    const r = e && e.displayActualValuePowerRelativeRecuperation;
    if (!isNum(d) || !isNum(r) || d < 0 || r < 0 || d > SHARE_MAX || r > SHARE_MAX) {
        return null;
    }
    if (r > 0 && d > 0) {
        return null;
    }
    return r > 0 ? -r : d;
}

/* statusShowTimeDate -> the minutes the HMI's clock is ahead of UTC (-705
 * to 840, in quarter hours; UTC-12 and UTC+12 show the same time of day,
 * and only +12 is lived in), now being Date.now(); null while the HMI shows
 * --:-- (statusDisplayClockTimeDate even); undefined, the reading kept, for
 * 15 (unfilled). As the Store's setClusterTime, signed so the date follows
 * too. */
const CLOCK_UNFILLED = 15;
const DAY_MS = 86400000;
const QUARTER_MS = 900000;
function clockOffsetOf(v, now) {
    const status = v && v.statusDisplayClockTimeDate;
    if (status === CLOCK_UNFILLED) {
        return undefined;
    }
    if (!isNum(status) || status % 2 !== 1 || !isNum(v.displayHour) || !isNum(v.displayMinute) ||
        v.displayHour < 0 || v.displayHour >= 24 || v.displayMinute < 0 || v.displayMinute >= 60 || !isNum(now)) {
        return null;
    }
    const sec = isNum(v.displaySecond) && v.displaySecond >= 0 && v.displaySecond < 60 ? v.displaySecond : 0;
    const diff = ((((v.displayHour * 60 + v.displayMinute) * 60 + sec) * 1000 - now) % DAY_MS + DAY_MS) % DAY_MS;
    let offset = (Math.round(diff / QUARTER_MS) * 15) % 1440;
    if (offset > 840) {
        offset -= 1440;
    }
    return offset;
}

/* statusBordcomputerAverage -> the trip's average consumption (BC1), in
 * the unit the BC shows, or null: with no value (65535), and in a unit that
 * is no consumption per distance (mpg, km/l: statusUnitOfMeasurementConsumptionBC
 * as a name or its number 2-4), as the readout shows kWh/100 km. */
const CONS_INVALID = 65535;
const CONS_DIVISOR = 100;  /* raw x 0.01 */
const CONS_NOT_PER_KM = [2, 3, 4, 'VERBRAUCH_IN_MPG_UK', 'VERBRAUCH_IN_MPG_US', 'VERBRAUCH_IN_KM_S_L'];
function consumptionOf(v) {
    const raw = v && v.consumptionAverage1BC1;
    if (!isNum(raw) || raw <= 0 || raw >= CONS_INVALID || CONS_NOT_PER_KM.indexOf(v.statusUnitOfMeasurementConsumptionBC) >= 0) {
        return null;
    }
    return Math.round(raw / (CONS_DIVISOR / 10)) / 10;   /* one decimal, as the BC */
}

/* This drive's distance and the energy recovered: the speed (km/h) and the
 * traction's power (kW, + driving, - recuperating), summed over each step
 * between two add()s where both are fresh and the step at most
 * TRIP_STEP_MAX_MS. */
const TRIP_MIN_KM = 0.5;
const TRIP_STEP_MAX_MS = 3000;
class TripEnergy {
    constructor() {
        this.driven = 0;        /* km, with or without a power reading */
        this.back = null;       /* kWh recuperated while moving; null before any power reading */
        this._at = null;
        this._drivenAt = null;
    }

    /* kw, kmh: the readings now, or null; now: ms */
    add(kw, kmh, now) {
        const speed = isNum(kmh) && kmh >= 0 && isNum(now);
        const ok = speed && isNum(kw);
        const step = (at) => (at !== null && now > at && now - at <= TRIP_STEP_MAX_MS ? (now - at) / 3600000 : 0);
        if (speed) {
            this.driven += kmh * step(this._drivenAt);
        }
        if (ok) {
            const h = step(this._at);
            /* standing still it charges from a cable, not from the brakes */
            this.back = (this.back || 0) + (kw < 0 && kmh > 0 ? -kw * h : 0);
        }
        this._drivenAt = speed ? now : null;
        this._at = ok ? now : null;
    }

}

/* This drive's average consumption from the battery's charge: what it lost
 * since the first reading, over the distance since. What recuperation gives
 * back counts; what a cable does, a rise of more than CHARGED_PCT while the
 * car stands, does not. */
const BATTERY_MIN_KM = 1;
const CHARGED_PCT = 0.5;
class BatteryTrip {
    constructor() {
        this.used = 0;          /* % */
        this.km = 0;
        this._last = null;
        this._from = 0;
        this._low = null;       /* the least charge since the car stands */
        this._charged = false;
        this._kwh = null;
    }

    /* pct, kwh: the charge now and what the battery holds full, or null;
     * km: driven so far; kmh: the speed now, or null */
    add(pct, kwh, km, kmh) {
        if (!isNum(pct) || !isNum(kwh)) {
            return;
        }
        if (this._last === null) {
            /* A resumed trip already has a measured distance. Count no
             * energy or distance during the gap before this first sample. */
            this._from = km - this.km;
        } else {
            this.used += this._last - pct;
        }
        this._last = pct;
        this._kwh = kwh;
        this.km = km - this._from;
        if (kmh === 0) {
            if (this._low === null || pct < this._low) {
                this._low = pct;
            } else if (this._charged || pct - this._low > CHARGED_PCT) {
                this._charged = true;
                this.used += pct - this._low;
                this._low = pct;
            }
        } else if (kmh > 0) {
            this._low = null;
            this._charged = false;
        }
    }

    /* kWh/100 km, one decimal; null without a charge or below BATTERY_MIN_KM */
    average() {
        return this._last === null || this.km < BATTERY_MIN_KM ? null : Math.round(this.used * this._kwh / this.km * 10) / 10;
    }
}

/* A player's metadata -> "title\nartist\nartist\ncover" (the artist and
 * the cover's file may be empty), "\n\n\ncover" with a cover and no
 * title, or null with neither. The strings in it (at most 6 deep) by their
 * names (title, artist, cover; album's left out), or by the name next to
 * them in a { type|key|name|id, value|text|string } pair, the value also
 * as { stringValue } (CarPlay's on an iX3, 2026-12-11: [{ key: "TITLE",
 * value: { stringValue: "..." } }, ... ARTIST, ALBUM, COVER_FILE]). */
const SONG_MAX = 200;
function songOf(v) {
    const found = {};
    const put = (name, text) => {
        if (typeof text !== 'string' || !text.trim() || typeof name !== 'string') {
            return;
        }
        const n = name.toLowerCase();
        if (/cover|artwork|picture|image/.test(n)) {
            if (!found.cover && /^\/[^\n]*$/.test(text.trim())) {
                found.cover = text.trim().slice(0, SONG_MAX);
            }
            return;
        }
        const kind = /album/.test(n) ? null : /artist|interpret|performer|singer/.test(n) ? 'artist'
            : /title|song|track/.test(n) ? 'title' : n === 'name' ? 'name' : null;
        if (kind && !found[kind]) {
            found[kind] = text.trim().replace(/\s+/g, ' ').slice(0, SONG_MAX);
        }
    };
    const walk = (x, name, depth) => {
        if (depth > 6 || x === null || x === undefined) {
            return;
        }
        if (typeof x === 'string') {
            put(name, x);
            return;
        }
        if (typeof x !== 'object') {
            return;
        }
        if (Array.isArray(x)) {
            x.forEach((y) => walk(y, name, depth + 1));
            return;
        }
        const label = ['type', 'key', 'name', 'id', 'kind'].map((k) => x[k]).find((y) => typeof y === 'string' || typeof y === 'number');
        const inner = (y) => (y && typeof y === 'object' && !Array.isArray(y)
            ? ['stringValue', 'string', 'text', 'value'].map((k) => y[k]).find((z) => typeof z === 'string') : y);
        const val = ['value', 'text', 'string', 'data'].map((k) => inner(x[k])).find((y) => typeof y === 'string');
        if (label !== undefined && val !== undefined) {
            put(String(label), val);
        }
        Object.keys(x).forEach((k) => walk(x[k], k, depth + 1));
    };
    walk(v, '', 0);
    const title = found.title || found.name;   /* a bare "name" only without a title */
    const artist = found.artist || '', cover = found.cover || '';
    return title ? title + '\n' + artist + '\n' + artist + '\n' + cover : cover ? '\n\n\n' + cover : null;
}

/* The phone's song as it is now: what came last ("title\nartist\nartist\n
 * cover"); a cover alone put with the names before it (named) while the
 * head unit still names their artist (hmiArtist: the same song, its cover
 * late: late, not false, within SONG_COVER_LATE_MS of them), else none
 * (another song the player names no more of: on an iX3, 2026-12-11, the
 * head unit then said "Intérprete desconhecido"). */
function songWithCover(named, now, hmiArtist, late) {
    if (!now) {
        return null;
    }
    const p = now.split('\n');
    if (p[0]) {
        return now;
    }
    const b = (named || '').split('\n');
    const same = late !== false && !!b[0] && !!b[2] && !!hmiArtist && b[2].toLowerCase() === String(hmiArtist).toLowerCase();
    return same ? [b[0], b[1] || '', b[2], p[3] || ''].join('\n') : null;
}

/* HmiMediaState playerMetadata: its lines (firstLine..., secondLine...,
 * threeRow...: Text and Type, ARTIST, ALBUM, TITLE...) -> "first\nsecond\n
 * artist": the title over the artist when it has a title, else its first
 * two lines as the HMI shows them; null with no text. */
function hmiSongOf(v) {
    if (!v || typeof v !== 'object') {
        return null;
    }
    const lines = ['firstLine', 'secondLine', 'threeRow', 'thirdLine'].map((k) => ({
        text: typeof v[k + 'Text'] === 'string' ? v[k + 'Text'].trim().replace(/\s+/g, ' ').slice(0, SONG_MAX) : '',
        type: String(v[k + 'Type'] || '').toUpperCase()
    })).filter((l) => l.text);
    if (!lines.length) {
        return null;
    }
    const of = (re) => (lines.find((l) => re.test(l.type)) || {}).text || '';
    const title = of(/TITLE|TRACK|SONG/), artist = of(/ARTIST|INTERPRET/);
    if (title) {
        return title + '\n' + artist + '\n' + artist;
    }
    return lines[0].text + '\n' + (lines[1] ? lines[1].text : '') + '\n' + artist;
}

/* The time into a song and its length, in whole seconds, "pos/total",
 * from what the head unit (HmiMediaState trackProgress) or the phone's
 * player (MediaPlayer currentItemTime) sends; their shapes not known yet
 * (the log's notes have them): numbers (or "m:ss" strings, at most 6 deep)
 * by their names, the length's (total, duration, length, end, max) and
 * the time's (elapsed, position, current, time, progress, played, value);
 * in ms when the length is over 10 h in seconds. Null without both, or
 * past the length, or a length under 5 s or over 10 h. */
const PROGRESS_MAX_S = 36000;
function progressOf(v) {
    const found = {};
    const num = (x) => {
        if (typeof x === 'number' && isFinite(x)) {
            return x;
        }
        if (typeof x === 'string') {
            const m = /^\s*(?:(\d+):)?(\d{1,2}):(\d{2})\s*$/.exec(x);
            if (m) {
                return ((+m[1] || 0) * 3600 + (+m[2]) * 60 + (+m[3])) * 1000;   /* ms, as a length in ms */
            }
            if (/^\s*\d+(\.\d+)?\s*$/.test(x)) {
                return Number(x);
            }
        }
        return null;
    };
    const put = (name, x) => {
        const n = num(x);
        if (n === null || typeof name !== 'string') {
            return;
        }
        const k = name.toLowerCase();
        const kind = /total|duration|length|end|max/.test(k) ? 'total'
            : /elapsed|position|pos$|current|time|progress|played|value/.test(k) ? 'pos' : null;
        if (kind && found[kind] === undefined) {
            found[kind] = n;
        }
    };
    const walk = (x, name, depth) => {
        if (depth > 6 || x === null || x === undefined) {
            return;
        }
        if (typeof x !== 'object') {
            put(name, x);
            return;
        }
        if (Array.isArray(x)) {
            if (x.length <= 16) {
                x.forEach((y) => walk(y, name, depth + 1));
            }
            return;
        }
        Object.keys(x).forEach((k) => walk(x[k], k, depth + 1));
    };
    walk(v, '', 0);
    let pos = found.pos, total = found.total;
    if (pos === undefined || total === undefined || pos < 0 || total <= 0) {
        return null;
    }
    if (total > PROGRESS_MAX_S) {
        pos /= 1000;
        total /= 1000;
    }
    pos = Math.floor(pos);
    total = Math.round(total);
    return total >= 5 && total <= PROGRESS_MAX_S && pos <= total + 2 ? Math.min(pos, total) + '/' + total : null;
}

/* A song's artist ("first\nsecond\nartist"), or ''. */
function songArtist(x) {
    return x ? (x.split('\n')[2] !== undefined ? x.split('\n')[2] : x.split('\n')[1]) || '' : '';
}

/* The song shown: the phone's player's title and artist (songOf) while
 * the HMI's (hmiSongOf) names the same artist, or when the phone's changed
 * after the HMI's (phoneNewer: the HMI late, or naming the artist
 * otherwise), else the HMI's (another source, the radio, names none);
 * either alone; each "first\nsecond\nartist". */
function songShown(hmi, phone, phoneNewer) {
    if (phone && hmi) {
        const a = songArtist(hmi).toLowerCase(), b = songArtist(phone).toLowerCase();
        return (a && a === b) || phoneNewer ? phone : hmi;
    }
    return hmi || phone || null;
}

/* A value in short, for a note: byte arrays and long arrays as their
 * length and first bytes, long strings cut. */
function shapeOf(v, depth) {
    const d = depth || 0;
    if (v === null || v === undefined || typeof v === 'number' || typeof v === 'boolean') {
        return v;
    }
    if (typeof v === 'string') {
        return v.length > 160 ? v.slice(0, 160) + '...(' + v.length + ' chars)' : v;
    }
    if (Buffer.isBuffer(v) || v instanceof Uint8Array) {
        return '<' + v.length + ' bytes ' + Buffer.from(v.slice(0, 16)).toString('hex') + '>';
    }
    if (Array.isArray(v)) {
        if (v.length > 16 && v.every((x) => typeof x === 'number')) {
            return '<' + v.length + ' numbers ' + v.slice(0, 16).join(',') + '>';
        }
        return d > 5 ? '<array>' : v.slice(0, 16).map((x) => shapeOf(x, d + 1)).concat(v.length > 16 ? ['...' + v.length] : []);
    }
    if (typeof v === 'object') {
        if (d > 5) {
            return '<object>';
        }
        const out = {};
        Object.keys(v).slice(0, 40).forEach((k) => { out[k] = shapeOf(v[k], d + 1); });
        return out;
    }
    return String(v);
}

/* What a field's counters (a CRC, an alive counter) change each message:
 * left out when telling whether a value changed (noted). */
const COUNTER_KEY = /^(cRC|aliv)/;
function withoutCounters(v) {
    if (!v || typeof v !== 'object') {
        return v;
    }
    if (Array.isArray(v)) {
        return v.map(withoutCounters);
    }
    const out = {};
    Object.keys(v).forEach((k) => {
        if (!COUNTER_KEY.test(k)) {
            out[k] = withoutCounters(v[k]);
        }
    });
    return out;
}

const MEDIA_STATE = 'de.bmw.infotainment.hmi.hmimediastate.HmiMediaState';
const MEDIA_PLAYER = 'de.bmw.infotainment.entertainment.mediaplayer.MediaPlayer';
/* the driving mode (the driving experience switch's) and the driver
 * assistance's, both in the iX3's interfaces (Save logs, 2026-12-11) */
const FES = 'de.bmw.infotainment.drivingexcitement.FES';
const EFFICIENCY = 'de.bmw.infotainment.drivingexcitement.Efficiencytainment';
const FASUS = 'de.bmw.infotainment.fasus.FASuS';
const HMI_AD = 'de.bmw.dass.HMIControlAD';
const XAD_SPEED = 'de.bmw.dass.driverassistanceapplications.StatusDisplayXADAndSpeed';
const TRAFFIC_SIGNS = 'de.bmw.dass.driverassistanceapplications.TrafficSignDisplayControl';
/* what the driver assistance sends: noted on each change, at most this often */
const ASSIST_NOTE_MS = 5000;
const LIMIT_NOTE_MS = 2000;
const POWERTRAIN = 'de.bmw.powertrain.Powertrain';
const TORQUE_NOTE_MS = 10000, TORQUE_MS = 120000;
/* the cruise control's candidates: each change, at most once a second */
const ACC_NOTE_MS = 1000;
/* the car's total distance (the odometer), both in the iX3's interfaces
 * (Save logs, 2026-12-11), read and noted to learn their shape */
const MILEAGE_SUPREME = 'de.bmw.infrastructure.MileageSupreme';
const SECURE_MILEAGE = 'de.bmw.infrastructure.SecureMileage';
const ODO_NOTE_MS = 60000;
const ODO_MAX_KM = 2000000;

/* The odometer in km from a value: a number, or (at most 4 deep) the first
 * number under a key naming it (mileage, odometer, km, value), else the
 * first number at all; null when none is a plausible one (above 0, under
 * ODO_MAX_KM) or the unit says miles. */
function odometerOf(v) {
    const named = [], any = [];
    let miles = false;
    const walk = (x, key, depth) => {
        if (depth > 4 || x === null || x === undefined) {
            return;
        }
        if (typeof x === 'number') {
            (/mileage|odometer|km|value/i.test(key) ? named : any).push(x);
        } else if (typeof x === 'string') {
            if (/unit/i.test(key) && /MILE|MI$/i.test(x)) {
                miles = true;
            }
        } else if (typeof x === 'object' && !Array.isArray(x)) {
            Object.keys(x).forEach((k) => {
                if (!COUNTER_KEY.test(k)) {
                    walk(x[k], k, depth + 1);
                }
            });
        }
    };
    walk(v, 'value', 0);
    if (miles) {
        return null;
    }
    const ok = named.concat(any).filter((n) => isFinite(n) && n > 0 && n < ODO_MAX_KM);
    return ok.length ? Math.floor(ok[0]) : null;
}

/* MileageSupreme's odometer in km: mileageSupreme is in metres (an iX3,
 * 2026-12-12: 5109921, about 300 more each minute at 20-40 km/h), whole km
 * shown; null without a plausible one or with a qualifier saying it is not
 * valid. */
function odometerSupremeOf(v) {
    const m = v && typeof v === 'object' ? v.mileageSupreme : v;
    if (typeof m !== 'number' || !isFinite(m) || m <= 0) {
        return null;
    }
    const q = v && typeof v === 'object' ? String(v.qualifierMileageSupreme || '') : '';
    if (/INVALID|UNGUELTIG|NICHT|NOT_AVAIL|UNAVAIL/i.test(q)) {
        return null;
    }
    const km = Math.floor(m / 1000);
    return km > 0 && km < ODO_MAX_KM ? km : null;
}

/* The driving mode a value names ("SPORT", "SPORT+", "COMFORT",
 * "COMFORT+", "ECO PRO", "PERSONAL"), its strings (at most 6 deep) read
 * as names; null when none names one (a number: what it means not known
 * yet, the log's notes have it). */
/* The cruise control from FASuS displayDriverAssistenceSystemLongitudinalGuidance,
 * as the car sends it (confirmed on an iX3, 2026-12-20): activeFunction...LDM
 * "XCC_AKTIV" while the cruise control is on; displayRequestSpeed 10 or 11
 * while it regulates, 6 on standby, 2 off. valueRequestSpeed stores the high
 * nibble of the speed in the low byte and the low nibble in the high byte:
 * 0x604 -> 70, 0xc03 -> 60, 0x203 -> 50. Reject a word when either byte has
 * other bits set or the decoded speed is implausible. displayXCC remains flags,
 * never a speed. { state: 'on' | 'standby', speed: km/h or null } or null (off,
 * or unknown); the same object again while nothing changed. */
let lastAcc = null;
function accOf(v) {
    const find = (x, depth) => {
        if (!x || typeof x !== 'object' || depth > 3) {
            return null;
        }
        if ('displayRequestSpeed' in x && 'activeFunctionDriverAssistenceSystemLDM' in x) {
            return x;
        }
        for (const k of Object.keys(x)) {
            const f = find(x[k], depth + 1);
            if (f) {
                return f;
            }
        }
        return null;
    };
    const g = find(v, 0);
    if (!g || g.activeFunctionDriverAssistenceSystemLDM !== 'XCC_AKTIV') {
        lastAcc = null;
        return null;
    }
    const req = Number(g.displayRequestSpeed);
    const state = req === 10 || req === 11 ? 'on' : req === 6 ? 'standby' : null;
    if (!state) {
        lastAcc = null;
        return null;
    }
    const raw = g.valueRequestSpeed;
    const canonical = typeof raw === 'number' && Number.isSafeInteger(raw) && raw >= 0 && raw <= 0x0f0f && (raw & 0xf0f0) === 0;
    const decoded = canonical ? ((raw & 0xff) << 4) + (raw >> 8) : null;
    const speed = decoded >= 5 && decoded <= 250 ? decoded : null;
    if (!lastAcc || lastAcc.state !== state || lastAcc.speed !== speed) {
        lastAcc = { state, speed };
    }
    return lastAcc;
}

/* The longitudinal guidance in short for its note, one line: its fields but
 * the counters and high-frequency valueRequestSpeed (decoded by accOf). */
function accShape(v) {
    if (!v || typeof v !== 'object') {
        return shapeOf(v);
    }
    const g = v.value && typeof v.value === 'object' ? v.value : v;
    const out = {};
    Object.keys(g).forEach((k) => {
        if (!/^(cRC|aliv|cHL)/.test(k) && k !== 'valueRequestSpeed') {
            out[k] = shapeOf(g[k], 1);
        }
    });
    return out;
}

function driveModeOf(v) {
    const names = [];
    const walk = (x, depth) => {
        if (depth > 6 || x === null || x === undefined) {
            return;
        }
        if (typeof x === 'string') {
            names.push(x.toUpperCase().replace(/[\s-]+/g, '_'));
        } else if (typeof x === 'object') {
            (Array.isArray(x) ? x : Object.keys(x).map((k) => x[k])).forEach((y) => walk(y, depth + 1));
        }
    };
    walk(v, 0);
    for (const n of names) {
        if (/NOT|INVALID|UNKNOWN|INACTIVE|NONE/.test(n)) {
            continue;
        }
        if (/ECO_?PRO|ECOPRO|EFFICIEN/.test(n)) return 'ECO PRO';
        if (/SPORT/.test(n)) return /PLUS|\+/.test(n) ? 'SPORT+' : 'SPORT';
        if (/COMFORT/.test(n)) return /PLUS|\+/.test(n) ? 'COMFORT+' : 'COMFORT';
        if (/PERSONAL|INDIVIDUAL/.test(n)) return 'PERSONAL';
    }
    return null;
}

/* The tyres, front left, front right, rear left, rear right. */
const WHEELS = ['FL', 'FR', 'RL', 'RR'];
const TYRE_UNITS = { 1: 'bar', 2: 'kPa', 3: 'psi', BAR: 'bar', KPA: 'kPa', PSI: 'psi' };
const TYRE_PER_BAR = { bar: 1, kPa: 100, psi: 14.5038 };
const TYRE_NOTE_MS = 60000;
const TYRE_STALE_MS = 10 * 60 * 1000;
const TYRE_LOW = 0.93, TYRE_VERY_LOW = 0.85;

/* TPMS's pressures -> "27/27/28/28", as sent (0.1 of the car's unit), a
 * tyre without one empty; null with none at all. A string, so that the same
 * values again are no change. */
function tyresOf(v, prefix) {
    const raw = WHEELS.map((w) => v && v[prefix + w + 'H']).map((x) => (isNum(x) && x > 0 && x < 65532 ? x : ''));
    return raw.some((x) => x !== '') ? raw.join('/') : null;
}

/* The car's unit for them (statusNewCurrentUnitsStatusExt), or null. */
function tyreUnitOf(v) {
    const u = v && v.unitOfMeasurementAirPressure;
    return Object.prototype.hasOwnProperty.call(TYRE_UNITS, u) ? TYRE_UNITS[u] : null;
}

/* "27/27/28/28", the targets likewise (or null) and the car's unit (or null:
 * told from the values, as pressures in bar, psi and kPa do not overlap) ->
 * { unit, wheels: [{ p, low }] }, p in that unit or null, low 0, 1 (under
 * TYRE_LOW of its target) or 2 (under TYRE_VERY_LOW). Null with none that a
 * tyre can have (0.5-6 bar). */
function tyresShown(pressures, targets, unit) {
    const list = (t) => (t ? t.split('/') : []).map((x) => (x === '' ? null : Number(x) / 10));
    const p = list(pressures), want = list(targets);
    const some = p.find((x) => x !== null);
    if (some === undefined) {
        return null;
    }
    const u = unit || (some <= 6 ? 'bar' : some < 60 ? 'psi' : 'kPa');
    const real = (x) => isNum(x) && x / TYRE_PER_BAR[u] >= 0.5 && x / TYRE_PER_BAR[u] <= 6;
    const wheels = WHEELS.map((w, i) => {
        if (!real(p[i])) {
            return { p: null, low: 0 };
        }
        const share = real(want[i]) ? p[i] / want[i] : 1;
        return { p: p[i], low: share < TYRE_VERY_LOW ? 2 : share < TYRE_LOW ? 1 : 0 };
    });
    return wheels.some((w) => w.p !== null) ? { unit: u, wheels } : null;
}

/* Each signal: where it comes from, which reading it gives and how; read:
 * the field may also be read (getValue), not only subscribed to. */
const TPMS = 'de.bmw.infotainment.vehicle.TPMS';
const SIGNALS = [
    { iface: 'de.bmw.infotainment.vehicle.Vehicle2', instance: '1', field: 'statusCarSpeed2', reading: 'speed',
        decode: speedOf, read: true, pollMs: SPEED_READ_MS },
    { iface: 'de.bmw.infrastructure.VehicleInformation', instance: '1', field: 'statusGearboxDrive', reading: 'gear',
        decode: gearboxText, read: true, pollMs: SPEED_READ_MS, noteMs: NOTE_MS, noteLen: 600 },
    { iface: 'de.bmw.infrastructure.VehicleInformation', instance: '1', field: 'DataPowerTrain2', reading: 'gear2',
        decode: selectionText, logFirst: true, noteMs: NOTE_MS, noteLen: 1000, shape: shapeOf },
    /* B: statusGearboxDrive says D for it; the cluster's gear display
     * names its program (an iX3, 2026-12-12) */
    { iface: 'de.bmw.infotainment.misc.MDrive', instance: '1', field: 'dataDisplayGearbox', reading: 'gearProgram',
        decode: programOf, logFirst: true, noteMs: NOTE_MS, noteLen: 1000, shape: shapeOf },
    { iface: 'de.bmw.infrastructure.EnvironmentalInformation', instance: '1', field: 'ExteriorTemperature',
        reading: 'temperature', decode: temperatureOf },
    { iface: 'de.bmw.infotainment.KombiIF', instance: '1', field: 'statusRangeTankStatus', reading: 'range',
        decode: rangeOf, read: true },
    { iface: 'de.bmw.infotainment.vehicle.Vehicle2', instance: '1', field: 'highVoltageStorageInfoToExternal', reading: 'battery',
        decode: hvChargeOf, read: true, logFirst: true, noteMs: HV_NOTE_MS, noteLen: 1000 },
    { iface: 'de.bmw.infotainment.lsc.LSCDataSink', instance: '1', field: 'statusHighVoltageStorage', reading: 'hvStorage',
        /* the unit has no getter for it, only the notifier: subscribed, never read */
        decode: voltsRawOf, logFirst: true, noteMs: HV_NOTE_MS, noteLen: 1000 },
    { iface: 'de.bmw.infotainment.drivingexcitement.Efficiencytainment2', instance: '1', field: 'statusPowerRelativHybrid',
        reading: 'power', decode: powerOf, read: true, logFirst: true, noteMs: NOTE_MS },
    { iface: 'de.bmw.infotainment.KombiIF', instance: '1', field: 'statusShowTimeDate', reading: 'clock',
        decode: clockOffsetOf, read: true },
    { iface: 'de.bmw.infotainment.KombiIF', instance: '1', field: 'statusBordcomputerAverage', reading: 'consumption',
        decode: consumptionOf, read: true, noteMs: NOTE_MS },
    { iface: MEDIA_STATE, instance: 'HMI_CID', field: 'playerMetadata', reading: 'songHmi',
        decode: hmiSongOf, read: true, logFirst: true, noteMs: SONG_NOTE_MS, noteLen: 1000, shape: shapeOf },
    { iface: MEDIA_STATE, instance: 'HMI_CID', field: 'mainMenuMetadata', reading: 'songMenu',
        decode: () => null, traceOnly: true, read: true, logFirst: true, noteMs: SONG_NOTE_MS, noteLen: 1000, shape: shapeOf },
    { iface: MEDIA_STATE, instance: 'HMI_CID', field: 'coverArt', reading: 'cover',
        decode: () => null, traceOnly: true, read: true, logFirst: true, noteMs: NOTE_MS, noteLen: 600, shape: shapeOf },
    { iface: MEDIA_STATE, instance: 'HMI_CID', field: 'trackProgress', reading: 'progressHmi',
        decode: progressOf, read: true, logFirst: true, noteMs: PROGRESS_NOTE_MS, noteLen: 600, shape: shapeOf },
    { iface: MEDIA_PLAYER, instance: 'CarPlayMedia', field: 'currentItemTime', reading: 'progressCarPlay',
        decode: progressOf, read: true, logFirst: true, noteMs: PROGRESS_NOTE_MS, noteLen: 600, shape: shapeOf },
    { iface: MEDIA_PLAYER, instance: 'AndroidAutoProjected', field: 'currentItemTime', reading: 'progressAndroidAuto',
        decode: progressOf, read: true, logFirst: true, noteMs: PROGRESS_NOTE_MS, noteLen: 600, shape: shapeOf },
    /* the FES fields hold each mode's settings, not the mode chosen (an
     * iX3's statusFESDriveStrategy names SPORT__S, Sport's engine setting,
     * in ECO PRO: 2026-12-12): noted only */
    { iface: FES, instance: '1', field: 'statusFESDisplay', reading: 'modeDisplay',
        decode: () => null, traceOnly: true, read: true, logFirst: true, noteMs: SONG_NOTE_MS, noteLen: 600, shape: shapeOf },
    { iface: FES, instance: '1', field: 'statusFESDriveDynamics', reading: 'modeDynamics',
        decode: () => null, traceOnly: true, read: true, logFirst: true, noteMs: SONG_NOTE_MS, noteLen: 600, shape: shapeOf },
    { iface: FES, instance: '1', field: 'statusFESDriveStrategy', reading: 'modeStrategy',
        decode: () => null, traceOnly: true, read: true, logFirst: true, noteMs: SONG_NOTE_MS, noteLen: 600, shape: shapeOf },
    /* the driving experience switch's position: the mode shown */
    { iface: FES, instance: '1', field: 'statusFESVehicleDynamicSwitchHMI', reading: 'modeSwitch',
        decode: driveModeOf, read: true, logFirst: true, noteMs: SONG_NOTE_MS, noteLen: 600, shape: shapeOf },
    /* the driving behaviour and ECO state: noted only, to learn their shape */
    { iface: EFFICIENCY, instance: '1', field: 'statusDrivingBehavior', reading: 'modeBehavior',
        decode: () => null, traceOnly: true, read: true, logFirst: true, noteMs: SONG_NOTE_MS, noteLen: 600, shape: shapeOf },
    { iface: EFFICIENCY, instance: '1', field: 'statusECOState1', reading: 'modeEco',
        decode: () => null, traceOnly: true, read: true, logFirst: true, noteMs: SONG_NOTE_MS, noteLen: 600, shape: shapeOf },
    /* the driver assistance (ACC: its longitudinal guidance): the cruise
     * control's state and set speed (accOf); its mode and the speed XAD
     * shows noted only (subscribed to only, as the unit has them) */
    { iface: FASUS, instance: '1', field: 'displayDriverAssistenceSystemLongitudinalGuidance', reading: 'accGuidance',
        decode: accOf, logFirst: true, noteMs: ACC_NOTE_MS, noteLen: 600, shape: accShape },
    { iface: FASUS, instance: '1', field: 'displayDrivingAssistentSystemsMode', reading: 'assistMode',
        decode: () => null, traceOnly: true, logFirst: true, noteMs: ASSIST_NOTE_MS, noteLen: 1000, shape: shapeOf },
    { iface: XAD_SPEED, instance: '1', field: 'statusDisplaySpeed', reading: 'assistSpeed',
        decode: () => null, traceOnly: true, logFirst: true, noteMs: ACC_NOTE_MS, noteLen: 600, shape: shapeOf },
    /* the speed limit the car's own cluster shows, as the camera and the
     * navigation have it: noted only, to learn how it is coded. Never shown
     * until that is confirmed on the road. */
    { iface: TRAFFIC_SIGNS, instance: '1', field: 'displaySpeedLimitAndNoPassingRestriction', reading: 'speedLimit',
        decode: () => null, noteState: true, logFirst: true, noteMs: LIMIT_NOTE_MS, noteLen: 1000, shape: accShape },
    /* the torque at the wheels, maybe a faster source of the traction's
     * power: noted only, and only over the first TORQUE_MS of driving, as
     * it may come very often */
    { iface: POWERTRAIN, instance: '1', field: 'WheelMomentDrive1', reading: 'torque1',
        decode: () => null, noteState: true, sample: true, logFirst: true, noteMs: TORQUE_NOTE_MS, noteLen: 600, shape: accShape },
    { iface: POWERTRAIN, instance: '1', field: 'WheelMomentDrive4', reading: 'torque4',
        decode: () => null, noteState: true, sample: true, logFirst: true, noteMs: TORQUE_NOTE_MS, noteLen: 600, shape: accShape },
    /* what the cluster shows of the longitudinal assistance (the set speed,
     * maybe): noted only, to find the cruise control's set speed */
    { iface: TRAFFIC_SIGNS, instance: '1', field: 'displayDriverAssistanceLongitudinal', reading: 'assistLongitudinal',
        decode: () => null, traceOnly: true, logFirst: true, noteMs: ACC_NOTE_MS, noteLen: 600, shape: shapeOf },
    /* Separate subscriptions, as the MGU advertises both instances. */
    { iface: HMI_AD, instance: '1', field: 'desiredDisplayedVelocity', reading: 'desired1', decode: () => null, traceOnly: true },
    { iface: HMI_AD, instance: '2', field: 'desiredDisplayedVelocity', reading: 'desired2', decode: () => null, traceOnly: true },
    { iface: MILEAGE_SUPREME, instance: '1', field: 'mileageSupreme', reading: 'odoSupreme',
        decode: odometerSupremeOf, read: true, logFirst: true, noteMs: ODO_NOTE_MS, noteLen: 600, shape: shapeOf },
    { iface: SECURE_MILEAGE, instance: '1', field: 'mileage', reading: 'odoSecure',
        decode: odometerOf, read: true, logFirst: true, noteMs: ODO_NOTE_MS, noteLen: 600, shape: shapeOf },
    { iface: TPMS, instance: '1', field: 'statusTyrePressure', reading: 'tyrePressure',
        decode: (v) => tyresOf(v, 'actualValuePressureTyre'), read: true, logFirst: true, noteMs: TYRE_NOTE_MS, noteLen: 600, shape: shapeOf },
    { iface: TPMS, instance: '1', field: 'statusTargetTyrePressure', reading: 'tyreTarget',
        decode: (v) => tyresOf(v, 'targetPressureTyre'), read: true, logFirst: true, noteMs: TYRE_NOTE_MS, noteLen: 600, shape: shapeOf },
    { iface: 'de.bmw.infotainment.vehicle.Vehicle', instance: '1', field: 'statusNewCurrentUnitsStatusExt', reading: 'tyreUnit',
        decode: tyreUnitOf, read: true, logFirst: true, noteMs: TYRE_NOTE_MS, noteLen: 600, shape: shapeOf },
    { iface: MEDIA_PLAYER, instance: 'CarPlayMedia', field: 'currentItemMetadata', reading: 'songCarPlay',
        decode: songOf, read: true, logFirst: true, noteMs: SONG_NOTE_MS, noteLen: 1000, shape: shapeOf },
    { iface: MEDIA_PLAYER, instance: 'AndroidAutoProjected', field: 'currentItemMetadata', reading: 'songAndroidAuto',
        decode: songOf, read: true, logFirst: true, noteMs: SONG_NOTE_MS, noteLen: 1000, shape: shapeOf }
];

class VehicleData extends EventEmitter {
    /* options: someip (oap-sdk's someipBuilders: buildTypedProxy), log
     * ({info, warn}), note ((line) => ..., the lines a signal with noteMs
     * sends, to the render's log), sendAcc (a dedicated record accepted or queued; none: no ACC trace, nor its own signals), now (() => ms), setTimeout/clearTimeout/setInterval/
     * clearInterval (for the tests). Emits 'change' when a reading does. */
    constructor(options) {
        super();
        const o = options || {};
        this._someip = o.someip;
        this._log = o.log || { info() {}, warn() {} };
        this._note = typeof o.note === 'function' ? o.note : null;
        this._state = o.dataDir ? new DriveState(o.dataDir, this._log, o.fs) : null;
        const saved = this._state ? this._state.saved : {};
        this._fit = o.powerFit || new PowerFit(saved.fit);
        this._range = o.rangeEstimate || new RangeEstimate(saved.range);
        this._batteryPower = o.batteryPower || null;    /* none: the needle alone */
        if (this._batteryPower && this._state) this._batteryPower.restoreDraw(saved.draw);
        this._drivenMs = 0;     /* the torque's sample: how long driven, since when, values come */
        this._sampleAt = null;
        this._samples = {};
        this._trip = new TripEnergy();      /* this drive's distance and energy recovered */
        this._batteryTrip = new BatteryTrip();   /* its average consumption */
        this._fullKwh = null;
        this._energyNoteAt = null;
        this._noted = {};       /* reading -> { same, at } of the last note */
        this._gearNotes = {};
        this._now = o.now || Date.now;
        /* Keep wall timestamps for display. Speed expiry and outstanding
         * reads must keep advancing across head-unit clock corrections. */
        this._elapsed = o.elapsed || o.now || (() => process.uptime() * 1000);
        this._speedAt = null;
        this._panelPark = null;
        this._panelParkAt = null;
        this._accTrace = o.sendAcc ? new AccTrace(o.sendAcc, this._now, this._elapsed, SPEED_FRESH_MS) : null;
        this._timers = {
            setTimeout: o.setTimeout || setTimeout, clearTimeout: o.clearTimeout || clearTimeout,
            setInterval: o.setInterval || setInterval, clearInterval: o.clearInterval || clearInterval
        };
        this._readings = { speed: null, gear: null, gear2: null, gearProgram: null, temperature: null, range: null, battery: null, power: null, clock: null, consumption: null, hvStorage: null,
            songHmi: null, songMenu: null, cover: null, songCarPlay: null, songAndroidAuto: null,
            progressHmi: null, progressCarPlay: null, progressAndroidAuto: null,
            modeDisplay: null, modeDynamics: null, modeStrategy: null, modeSwitch: null, modeBehavior: null, modeEco: null, accGuidance: null, assistMode: null, assistSpeed: null,
            odoSupreme: null, odoSecure: null, tyrePressure: null, tyreTarget: null, tyreUnit: null, speedLimit: null, torque1: null, torque4: null };
        this._logged = {};      /* the readings whose first value was logged (logFirst) */
        this._proxies = {};     /* iface -> Promise<proxy> */
        this._pollers = [];
        this._retries = [];
        this._running = false;
        /* Each start and stop begins a new generation: what an earlier one
         * started (a proxy, a subscription, a read, a retry) and finishes
         * later is dropped, its subscription undone. */
        this._gen = 0;
        this._subs = [];        /* { f, id }: this generation's subscriptions */
        this._sent = new Map(); /* signal -> values taken so far (notified or read): a read
                                 * answering after a value newer than it is dropped */
        this._reading = new Map();   /* signal -> when its read went (one at a time) */
    }

    start() {
        if (this._running) {
            return;
        }
        this._running = true;
        this._gen++;
        /* A value from an earlier service generation cannot authorize a
         * diagnostic test after this start. */
        this._speedAt = null;
        this._panelPark = null;
        this._panelParkAt = null;
        this._gearNotes = {};
        this._drivenMs = 0;
        SIGNALS.forEach((s) => { if (this._accTrace || !s.traceOnly) this._watch(s, this._gen); });
    }

    stop() {
        this._running = false;
        this._gen++;
        this._panelPark = null;
        this._panelParkAt = null;
        this._pollers.forEach((t) => this._timers.clearInterval(t));
        this._retries.forEach((t) => this._timers.clearTimeout(t));
        this._pollers = [];
        this._retries = [];
        this._subs.forEach((sub) => this._unsubscribe(sub));
        this._subs = [];
        this._reading.clear();
        if (this._accTrace) this._accTrace.flush();
    }

    /* Undoes a subscription where the SDK can (unsubscribe(id)); never throws. */
    _unsubscribe(sub) {
        try {
            if (sub.f && typeof sub.f.unsubscribe === 'function' && sub.id !== undefined && sub.id !== null) {
                Promise.resolve(sub.f.unsubscribe(sub.id)).catch(() => {});
            }
        } catch (e) {
            /* gone with its service */
        }
    }

    /* The reading (speed, temperature, range: numbers; gear: text) and when
     * it came, or null. The gear from statusGearboxDrive, else from
     * DataPowerTrain2; B for D while the gear display names B. */
    reading(name) {
        if (name === 'gear') {
            const g = this._readings.gear || this._readings.gear2, b = this._readings.gearProgram;
            return g && b && /^D/.test(String(g.value)) ? Object.assign({}, g, { value: 'B' }) : g;
        }
        if (name === 'battery') {
            return this._readings.battery || null;
        }
        if (name === 'consumption') {
            if (this._readings.battery) {
                const avg = this._batteryTrip.average();
                return avg === null ? null : { value: avg, at: this._now() };
            }
            return this._trip.driven >= TRIP_MIN_KM ? this._readings.consumption || null : null;
        }
        if (name === 'tripKm') {
            return { value: this._trip.driven, at: this._now() };
        }
        if (name === 'recovered') {
            return this._trip.back === null ? null : { value: this._trip.back, at: this._now() };
        }
        if (name === 'tyres') {
            const r = this._readings, p = r.tyrePressure;
            if (!p || this._now() - p.at > TYRE_STALE_MS) {
                return null;
            }
            const t = tyresShown(p.value, r.tyreTarget && r.tyreTarget.value, r.tyreUnit && r.tyreUnit.value);
            return t && { value: t, at: p.at };
        }
        if (name === 'powerKw') {
            const p = this._readings.power;
            if (!p && this._batteryPower) {
                /* in P there is no traction, and nothing is asked */
                const read = stageOf((this.reading('gear') || {}).value) === 'P' ? 0 : this._batteryPower.kw();
                return read === null ? null : { value: read, at: this._now() };
            }
            const kw = p ? this._fit.kw(p.value) : null;
            return kw === null ? null : { value: kw, at: p.at };
        }
        if (name === 'range') {
            return this._range.reading() || this._readings.range || null;
        }
        if (name === 'driveMode') {
            const r = this._readings;
            return r.modeSwitch || null;
        }
        /* the cruise control: { state: 'on' | 'standby', speed: km/h }
         * from the driver assistance's longitudinal guidance (accOf) */
        if (name === 'acc') {
            return this._readings.accGuidance || null;
        }
        if (name === 'odometer') {
            return this._readings.odoSupreme || this._readings.odoSecure || null;
        }
        if (name === 'progress') {
            return this._progress();
        }
        if (name === 'song') {
            const r = this._readings, hmi = r.songHmi, phone = r.songCarPlay || r.songAndroidAuto;
            if (phone && phone.value.split('\n')[0] && phone.value !== this._phoneNamed) {
                this._phoneNamed = phone.value;
                this._phoneNamedAt = phone.since;
            }
            const late = !!phone && phone.since - (this._phoneNamedAt || 0) <= SONG_COVER_LATE_MS;
            let mine = phone ? songWithCover(this._phoneNamed, phone.value, songArtist(hmi && hmi.value), late) : null;
            /* the head unit's changed and the phone's player did not follow
             * (as from the steering wheel, maybe): the head unit's */
            if (mine && hmi && hmi.since > phone.since + SONG_FOLLOW_MS && this._now() - hmi.since >= SONG_FOLLOW_MS) {
                mine = null;
            }
            const v = songShown(hmi && hmi.value, mine, !!mine && !!hmi && phone.since > hmi.since);
            /* which source the song shown came from, noted when it changes */
            const from = !v ? 'none' : v === mine ? 'phone' : 'head unit';
            if (from !== this._songFrom) {
                this._songFrom = from;
                if (this._note) this._note(`vehicle: the song shown from ${from}` + (from === 'head unit' && phone ? ' (the phone\'s player not followed)' : ''));
            }
            return v ? { value: v, at: Math.max(hmi ? hmi.at : 0, phone ? phone.at : 0) } : null;
        }
        return this._readings[name] || null;
    }

    /* The song's time ({ value: { pos, total } (seconds), at }), or null:
     * the head unit's, else the phone's player's; between what comes, on
     * from the last while the last two went on (playing), to its length. */
    _progress() {
        const r = this._readings;
        const p = r.progressHmi || r.progressCarPlay || r.progressAndroidAuto;
        if (!p) {
            this._prog = null;
            return null;
        }
        const now = this._now();
        const [pos, total] = p.value.split('/').map(Number);
        const was = this._prog;
        if (!was || was.raw !== p.value) {
            const playing = !!was && was.total === total && pos > was.pos && pos - was.pos <= (p.at - was.at) / 1000 + 3;
            this._prog = { raw: p.value, pos: pos, total: total, at: p.at, playing: playing };
        }
        const g = this._prog;
        const shown = g.playing ? Math.min(g.total, g.pos + Math.floor((now - g.at) / 1000)) : g.pos;
        return { value: { pos: shown, total: g.total }, at: g.at };
    }

    /* Each dashboard tick; ask: the map is on the whole cluster. */
    poll(ask) {
        const now = this._now();
        const gear = stageOf((this.reading('gear') || {}).value);
        const parked = gear === 'P';
        if (parked) {
            this._fit.parked();
        }
        const sp = this._readings.speed;
        if (this._accTrace && this._running) {
            this._accTrace.flush();
            this._accTrace.record('speed', null, sp, this._speedAt);
        }
        const kmh = this.fresh('speed', SPEED_FRESH_MS) ? sp.value : null, battery = this._readings.battery;
        this._pollBattery(!!ask, parked, kmh);
        this._sampleTorque(kmh);
        if (this._state && this._state.pending) {
            const t = this._state.resume(now, this._elapsed(), gear, kmh);
            if (this._state.pending) return;  /* first signals may arrive in either order */
            if (t) {
                this._trip.driven = t.km;
                this._trip.back = t.back;
                this._batteryTrip.used = t.used;
                this._batteryTrip.km = t.batteryKm;
            }
        }
        const kw = parked && !this._readings.power ? null : this.reading('powerKw');
        this._trip.add(kw ? kw.value : null, kmh, now);
        this._batteryTrip.add(battery ? battery.value : null, this._fullKwh, this._trip.driven, kmh);
        this._range.add(battery ? battery.value : null, this._fullKwh, this._batteryTrip.used, this._batteryTrip.km,
            parked, now);
        if (this._state) this._keepDrive(now, parked, kmh);
        this._noteEnergy(ask);
    }

    _keepDrive(now, parked, kmh) {
        const elapsed = this._elapsed(), trip = this._trip, battery = this._batteryTrip;
        if (!this._state.due(elapsed, parked && kmh === 0, trip.driven)) return;
        this._state.save(elapsed, {
            version: VERSION, at: now, parked,
            range: this._range.snapshot(), fit: this._fit.snapshot(),
            draw: this._batteryPower ? this._batteryPower.savedDraw() : null,
            trip: { km: +trip.driven.toFixed(4), back: trip.back === null ? null : +trip.back.toFixed(5),
                used: +battery.used.toFixed(5), batteryKm: +battery.km.toFixed(4) }
        });
    }

    /* The battery's own power, where the needle has none: its link as the
     * map is shown on the whole cluster, asked for only in a driving gear. */
    _pollBattery(ask, parked, kmh) {
        if (!this._batteryPower) return;
        const gear = !!this.reading('gear');
        this._batteryPower.charge(this._readings.battery ? this._readings.battery.value : null);
        this._batteryPower.poll(ask && this._running && !this._readings.power && !!this._readings.battery,
            gear && !parked && kmh !== null, kmh);
    }

    /* The sampled signals are let go once driven for TORQUE_MS. */
    _sampleTorque(kmh) {
        const now = this._elapsed(), was = this._sampleAt;
        this._sampleAt = now;
        if (this._drivenMs >= TORQUE_MS || !(kmh > 0) || was === null || !(now >= was)) return;
        this._drivenMs += Math.min(now - was, 1000);
        if (this._drivenMs < TORQUE_MS) return;
        this._subs = this._subs.filter((sub) => {
            if (!sub.s.sample) return true;
            this._unsubscribe(sub);
            if (this._note) this._note(`vehicle: ${sub.s.field} sampled, ${this._samples[sub.s.reading] || 0} values`);
            return false;
        });
    }

    _noteEnergy(ask) {
        const at = this._elapsed();
        if (!this._note || !ask || (this._energyNoteAt !== null && at - this._energyNoteAt < ENERGY_NOTE_MS)) {
            return;
        }
        this._energyNoteAt = at;
        const f = (r, d) => (r ? r.value.toFixed(d) : '--'), t = this._batteryTrip;
        try {
            this._note(`vehicle: battery ${f(this._readings.battery, 2)} %, used ${t.used.toFixed(2)} % in ` +
                `${t.km.toFixed(1)} km: ${f(this.reading('consumption'), 1)} kWh/100km; range ${f(this.reading('range'), 0)} km (car ${f(this._readings.range, 0)}); ` +
                (this._batteryPower && !this._readings.power ? this._batteryPower : `needle ${this._fit}`));
        } catch (err) {
            /* a note is never worth an error */
        }
    }

    /* The time now (ms), as the readings are timed. */
    now() {
        return this._now();
    }

    /* True only while this generation has a recent direct P confirmation
     * and the car's separately polled speed is freshly exactly zero. */
    parkedForPanelTest() {
        if (!this._running || this._panelPark !== true || this._panelParkAt === null ||
                !this.fresh('speed', SPEED_FRESH_MS)) {
            return false;
        }
        const age = this._elapsed() - this._panelParkAt;
        const speed = this._readings.speed;
        return age >= 0 && age <= PANEL_PARK_FRESH_MS && !!speed && speed.value === 0;
    }

    /* The speed came within ms. */
    fresh(name, ms) {
        const r = this.reading(name);
        if (!r || (name === 'speed' && this._speedAt === null)) {
            return false;
        }
        const age = name === 'speed' ? this._elapsed() - this._speedAt : this._now() - r.at;
        return age >= 0 && age <= ms;
    }

    _trace(s, raw, event) {
        if (this._accTrace && s.reading !== 'speed') {
            this._accTrace.record(s.reading, raw, this._readings.speed, this._speedAt, event);
        }
    }

    _put(s, raw) {
        this._trace(s, raw);
        if (s.logFirst && !this._logged[s.reading]) {
            this._logged[s.reading] = true;
            let text;
            try {
                text = JSON.stringify(s.shape ? s.shape(raw) : raw);
            } catch (e) {
                text = String(raw);
            }
            this._log.info(`vehicle: ${s.field} first sent: ${String(text).slice(0, Math.max(300, s.noteLen || 0))}`);
        }
        if (s.sample) {
            this._samples[s.reading] = (this._samples[s.reading] || 0) + 1;
        }
        if (s.noteMs && this._note) {
            this._noteRaw(s, raw);
        }
        let value = null;
        try {
            value = s.decode(raw, this._now());
        } catch (e) {
            value = null;
        }
        if (s.field === 'statusGearboxDrive') {
            const wasParked = this._panelPark;
            this._panelPark = gearboxPark(raw);
            this._panelParkAt = this._panelPark === null ? null : this._elapsed();
            // The target can change while the displayed gear is still P.
            if (wasParked && !this._panelPark) this.emit('parkLost');
        }
        if (s.reading === 'battery') {
            const e = hvEnergyOf(raw);
            if (e) {
                this._fullKwh = e.kwh;
                this._fit.energy(e.now, this._now());
            }
        }
        if (s.reading === 'hvStorage' && this._batteryPower && value !== null) {
            this._batteryPower.volts(value);
        }
        if (s.reading === 'power' && value !== undefined) {
            this._fit.needle(value, this._now());
        }
        if (value === undefined) {
            return;     /* nothing new: the reading stays */
        }
        if (s.reading === 'speed') {
            this._speedAt = value === null ? null : this._elapsed();
            if (value !== 0 && this._readings.speed && this._readings.speed.value === 0) this.emit('parkLost');
        }
        const before = this._readings[s.reading];
        /* since: when it changed (0 for the first value) */
        this._readings[s.reading] = value === null ? null : { value: value, at: this._now(),
            since: !before ? 0 : before.value === value ? before.since : this._now() };
        if (!before !== (value === null) || (before && before.value !== value)) {
            this.emit('change', s.reading);
        }
    }

    /* Raw samples are throttled to noteMs. The selector also gets a
     * compact change record so brief intermediate states survive. */
    _noteRaw(s, raw) {
        try {
            const now = this._elapsed();
            if (raw && (s.reading === 'gear' || s.reading === 'gearProgram')) {
                let state;
                if (s.reading === 'gear') {
                    const actual = stageOf(raw.statusActualStageDrive), target = stageOf(raw.statusTargetStageDrive);
                    if (actual && target) state = `actual=${actual} target=${target}`;
                } else {
                    const p = raw.displayProgramGearbox;
                    state = 'program=' + (p === 'B_PROGRAMM' ? 'B' : p === 'DUNKELSCHALTUNG' ? 'dark' : 'unknown');
                }
                if (state !== this._gearNotes[s.reading]) {
                    this._gearNotes[s.reading] = state;
                    if (state) this._note(`vehicle: selector ${state} elapsed_ms=${Math.round(now)}`);
                }
            }
            // Rate-limit the diagnostic work itself. Decoding and change
            // events in _put still see every sample, including skipped notes.
            const last = this._noted[s.reading];
            if (last && now >= last.at && now - last.at < s.noteMs) return;
            const shown = s.shape ? s.shape(raw) : raw;
            const same = JSON.stringify(withoutCounters(shown));
            if (last && last.same === same) return;
            const text = JSON.stringify(shown);
            this._noted[s.reading] = { same, at: now };
            const sp = this._readings.speed;
            const speed = ` speed ${sp ? Math.round(sp.value) : '--'}`;
            const cut = String(text).slice(0, s.noteLen || 220);
            const field = s.field + (s.instance && !/^\d+$/.test(s.instance) ? '@' + s.instance : '');
            if (cut.length <= 220) {
                this._note(`vehicle: ${field} ${cut}${speed}`);
                return;
            }
            const n = Math.ceil(cut.length / NOTE_PART);
            for (let i = 0; i < n; i++) {
                this._note(`vehicle: ${field} [${i + 1}/${n}] ${cut.slice(i * NOTE_PART, (i + 1) * NOTE_PART)}${i === n - 1 ? speed : ''}`);
            }
        } catch (e) {
            /* a note is never worth an error */
        }
    }

    _proxy(s) {
        const key = s.iface + '/' + s.instance;
        if (!this._proxies[key]) {
            let proxy;
            this._proxies[key] = Promise.resolve()
                .then(() => this._someip.buildTypedProxy(s.iface, s.instance))
                .then((p) => { proxy = p; return proxy.init(); })
                .then(() => proxy.waitUntilAvailable())
                .then(() => proxy);
            /* a failure is tried again from the start next time */
            this._proxies[key].catch(() => { delete this._proxies[key]; });
        }
        return this._proxies[key];
    }

    _watch(s, gen) {
        const name = s.iface.split('.').pop() + '.' + s.field;
        const live = () => this._running && gen === this._gen;
        this._proxy(s)
            .then((proxy) => {
                if (!live()) {
                    return null;
                }
                const f = proxy && proxy[s.field];
                if (!f || typeof f.subscribe !== 'function') {
                    const e = new Error('no field ' + s.field + ' on this car');
                    e.permanent = true;
                    throw e;
                }
                return Promise.resolve(f.subscribe((v) => {
                    if (live()) {
                        this._sent.set(s, (this._sent.get(s) || 0) + 1);
                        this._put(s, v);
                    }
                })).then((id) => {
                    const sub = { f, id, s };
                    if (!live()) {
                        this._unsubscribe(sub);   /* stopped meanwhile */
                        return null;
                    }
                    this._subs.push(sub);
                    return f;
                });
            })
            .then((f) => {
                if (!f || !live()) {
                    return;
                }
                this._trace(s, null, 'subscribed');
                this._log.info(`vehicle: ${name} subscribed`);
                if (s.noteState && this._note) this._note(`vehicle: ${name} subscribed`);
                if (s.read && typeof f.getValue === 'function') {
                    /* one read at a time (one that never answers is let go
                     * after READ_STALE_MS); its answer dropped if a
                     * notification came after it went, or the generation ended */
                    const read = () => {
                        const at = this._reading.get(s);
                        if (!live() || (at !== undefined && this._elapsed() - at < READ_STALE_MS)) {
                            return;
                        }
                        const went = this._elapsed(), sent = this._sent.get(s) || 0;
                        this._reading.set(s, went);
                        Promise.resolve()
                            .then(() => f.getValue())
                            .then((v) => {
                                const expired = (s.reading === 'speed' || s.reading === 'gear') &&
                                    this._elapsed() - went > SPEED_FRESH_MS;
                                if (live() && !expired && this._reading.get(s) === went && (this._sent.get(s) || 0) === sent) {
                                    this._sent.set(s, sent + 1);
                                    this._put(s, v);
                                }
                            })
                            .catch(() => { /* the next notification or read */ })
                            .then(() => {
                                if (this._reading.get(s) === went) this._reading.delete(s);
                            });
                    };
                    read();
                    if (s.pollMs) {
                        this._pollers.push(this._timers.setInterval(read, s.pollMs));
                    }
                }
            })
            .catch((err) => {
                if (!live()) {
                    return;
                }
                this._trace(s, null, err && err.permanent ? 'unavailable' : 'error');
                if (s.noteState && this._note && !this._logged[name]) {
                    this._logged[name] = true;
                    this._note(`vehicle: ${name} unavailable: ${String(err && err.message).slice(0, 150)}`);
                }
                if (err && err.permanent) {
                    this._log.warn(`vehicle: ${name} unavailable: ${err.message}`);
                    return;
                }
                this._log.warn(`vehicle: ${name} unavailable: ${err && err.message}; tried again in ${RETRY_MS / 1000} s`);
                const t = this._timers.setTimeout(() => {
                    this._retries = this._retries.filter((x) => x !== t);
                    if (live()) {
                        this._watch(s, gen);
                    }
                }, RETRY_MS);
                this._retries.push(t);
            });
    }
}

module.exports = {
    VehicleData, SIGNALS, WHEELS, tyresOf, tyreUnitOf, tyresShown, TYRE_STALE_MS, SPEED_READ_MS, SPEED_FRESH_MS, PANEL_PARK_FRESH_MS, READ_STALE_MS, RETRY_MS, NOTE_MS, HV_NOTE_MS,
    driveModeOf, accOf, odometerOf, odometerSupremeOf, MILEAGE_SUPREME, SECURE_MILEAGE, FES, EFFICIENCY, FASUS, XAD_SPEED, TRAFFIC_SIGNS, POWERTRAIN, TORQUE_MS, accShape, songOf, hmiSongOf, songShown, songWithCover, songArtist, progressOf, shapeOf, MEDIA_STATE, MEDIA_PLAYER,
    speedOf, gearOf, stageOf, gearText, gearboxText, gearboxPark, selectionText, temperatureOf, rangeOf, batteryOf, hvChargeOf, hvEnergyOf, powerOf, clockOffsetOf, consumptionOf, TripEnergy, BatteryTrip, withoutCounters
};
