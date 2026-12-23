// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/**
 * Minimalist instruments for the 1920x720 full-panel map. Speed, ACC
 * and music sit on the left, the battery, range and odometer under them in the
 * band, clear of the belt warning. Power, the gear and this trip's distance,
 * consumption and recovered energy sit on the right; the tyres take the last one's place as
 * their first pressures come and while one is low. The band's middle is free
 * for the turn card.
 * The segmented band leaves the cluster's own gear and mode visible: covering
 * them makes the iX3's cluster draw a black box over the right instrument.
 * The parked tests G–P keep their own reference geometry, clear of that box.
 *
 * The map covers the gauges only while these readouts are on screen: the
 * render keeps it in the centre, the gauges around it, and fills the panel
 * only while the app sends {"cmd":"dash","live":"1"} at least every 2.5 s
 * (waze-on-cluster's control.h). That goes every HEARTBEAT_MS, and only while
 *   - the render's map is on the panel (status target "panel") and shown
 *     (state "showing"),
 *   - cluster-render has said each readout layer is shown, and
 *   - the speed came within SPEED_FRESH_MS.
 * Anything else, a crash of the app included, and the gauges are back
 * within 2.5 s. A reading with no value shows "--"; the speed missing for
 * longer keeps the map in the centre.
 */
'use strict';

const { interGlyphs } = require('./dash_font.js');
const { SIDE_W, IX3_MASK, sideEffect } = require('./theme_effects.js');
const { DashboardStats } = require('./dashboard_stats.js');
const i18n = require('./i18n.js');

const TICK_MS = 500;
const FAST_TICK_MS = 100;
const HEARTBEAT_MS = 300;
const PANEL_TEST_MS = 60000;
// On the iX3 the native P moves back about 6 s after the map exits,
// beyond the renderer's 3 s linger. Start after a confirmed quiet interval.
const PANEL_RELEASE_MS = 8000;
const BAND_TESTS = ['L', 'M', 'N', 'O', 'P'];
const SCENE_TESTS = ['G', 'H', 'I', 'J', 'K', ...BAND_TESTS];
const SCENE_START_MS = PANEL_RELEASE_MS + 7000;
const { SPEED_FRESH_MS } = require('./vehicle_data.js');
const APP = 'robertn_waze_cluster';

const BIG_CHARS = '0123456789-PRNDMS ';
const BAND = { x: 0, y: 624, w: 1920, h: 96 };
const SEPARATOR = [rect(0, 646, 1196, 16), rect(1196, 646, 228, 12), rect(1424, 646, 496, 16)];
// Create only the individual occupied parts of the band. A full-width
// layer with a transparent hole could still reserve the gear's area.
const LEFT_STRIP = rect(0, 662, 588, 58);
// Meet the 12 px step above ECO PRO without a 4 px seam.
const CENTRE_STRIP = rect(680, 658, 652, 62);
// O left part of the native ECO PRO visible next to our copy. End at
// the separator step and let the cluster draw both mode and selector.
const ODOMETER_STRIP = rect(680, 658, 1196 - 680, 62);
const RIGHT_STRIP = rect(1460, 662, 460, 58);
const CARD_RANGE = rect(1434, 328, 160, 44);
const CARD_CHARGE = rect(1434, 373, 160, 38);
const CARD_BAR = rect(1434, 419, 160, 7);
const BLACK_FS = 'precision mediump float;void main(){gl_FragColor=vec4(0.0,0.0,0.0,1.0);}';
/* The band's texts (of the parked tests; for the panel's own see
 * instruments): on the left, left of the cluster's seat-belt light
 * (from about x 590-600), the range, its bar, the battery's charge and the
 * consumption; on the right, after the cluster's own gear (P, about x
 * 1360-1445), the date and time and the temperature together; this far in
 * from the panel's edges. */
const BAND_IN = 72;
/* The band's texts as tall as the iX3 cluster's own gear (P) at the bottom
 * and on its line: the digits' foot on the P's (on a close photo of the car,
 * 2026-12-11, with the texts at y 668: the P's foot about 4 px higher than
 * the digits', its top about 8 px higher, the P about 32 px high). */
const BAND_TEXT_H = 38, BAND_TEXT_Y = 664;
/* The date starts 13 px after the cluster's own gear. Keep
 * the time on the same baseline as the temperature with either band. */
const WEEKDAY = { x: 1458, y: 652, w: 146, h: 30 };
const DATE = { x: 1458, y: 682, w: 146, h: 27 };
/* 00:00 needs 102.37 px in Inter Small. Keep the right edge at 1710. */
const CLOCK = { x: 1606, y: BAND_TEXT_Y, w: 104, h: 37 };
const TEMPERATURE = { x: 1920 - BAND_IN - 124, y: BAND_TEXT_Y, w: 124, h: BAND_TEXT_H };
const CONS_UNIT = 'kWh/100km';
/* the digits' foot: centred in the line, CAP_SHARE (0.74) of it high
 * (tools/make_dash_font.py) */
const footOf = (y, h) => y + (h + 0.74 * h) / 2;
const SONG = { x: 80, y: 498 };
const SONG_COVER = 64, SONG_COVER_R = 10, SONG_TEXT_H = 37, SONG_ARTIST_H = 33;
const SONG_NOTE = '\u266a', SONG_NOTE_H = 40;
const SONG_TOP_Y = SONG.y, SONG_BOTTOM_Y = SONG.y + 38, SONG_ONE_Y = SONG.y + 14;
const SONG_TITLE_X = SONG.x + SONG_COVER + 12, SONG_RIGHT = 464;
const SONG_ROOM = SONG_RIGHT - SONG_TITLE_X;
const SONG_DIM = [1, 1, 1, 0.78];
const SONG_BAR = rect(SONG.x - 6, SONG.y + 76, SONG_RIGHT - SONG.x + 12, 14);
/* Under the bar's ends: the time played and the song's length. */
const SONG_POS = rect(SONG.x, 588, 130, 33), SONG_TOTAL = rect(SONG_RIGHT - 130, 588, 130, 33);
const MUSIC = { x: SONG.x, y: SONG.y, titleX: SONG_TITLE_X, room: SONG_ROOM,
    title: SONG_TOP_Y, artist: SONG_BOTTOM_Y, one: SONG_ONE_Y, h: SONG_TEXT_H, artistH: SONG_ARTIST_H, bar: SONG_BAR };
/* The odometer in the band's middle: "ODO", small and dim, then the km
 * ("24.318 km"), the group centred on ODO_MID. */
const ODO_MID = 960, ODO_GAP = 10, ODO_LABEL = 'ODO', ODO_LABEL_H = 26, ODO_LABEL_Y = 676, ODO_W = 240;
const ODO_COLOR = [1, 1, 1, 0.85];
/* The cruise control's set speed on the left, between km/h and the
 * song's line: its icon (a car under three lines, ACC_ICON_W x ACC_ICON_H),
 * then the speed ("110", ACC_SPEED_H) and km/h (ACC_UNIT_H, dim) on the
 * speed's foot, the group centred under the speed; green while it regulates,
 * grey while it waits; nothing while it is off or what the car sends is
 * not known (vehicle_data.js reading('acc')). */
const ACC_X = 284, ACC_Y = 406, ACC_ICON_W = 60, ACC_ICON_H = 54, ACC_ICON_GAP = 14, ACC_UNIT_GAP = 8;
const ACC_SPEED_H = 46, ACC_UNIT_H = 26, ACC_SPEED_W = 120, ACC_UNIT_W = 90;
const ACC_ON = [0.42, 0.9, 0.58, 1];
/* the cruise control's icon, its colour u_on (1 green, 0 grey): three
 * lines 4 px thick with round ends, 36, 29 and 22 px long, 9 px apart from
 * y 3, over a car (its body 36 x 16 at y 37, its cabin 24 x 11 at y 30) */
const ACC_ICON_FS = 'precision mediump float;varying vec2 v_uv;uniform float u_on;' +
    'float seg(vec2 p,float y,float w){return length(vec2(p.x-clamp(p.x,30.0-w*0.5,30.0+w*0.5),p.y-y))-2.0;}' +
    'float box(vec2 p,vec2 o,vec2 s,float r){vec2 q=abs(p-o-s*0.5)-(s*0.5-vec2(r));return length(max(q,0.0))+min(max(q.x,q.y),0.0)-r;}' +
    `void main(){vec2 p=v_uv*vec2(${ACC_ICON_W}.0,${ACC_ICON_H}.0);` +
    'float d=min(min(seg(p,3.0,36.0),seg(p,12.0,29.0)),seg(p,21.0,22.0));' +
    'd=min(d,min(box(p,vec2(12.0,37.0),vec2(36.0,16.0),5.0),box(p,vec2(18.0,30.0),vec2(24.0,11.0),4.0)));' +
    'vec4 c=mix(vec4(1.0,1.0,1.0,0.55),vec4(' + ACC_ON.slice(0, 3).map((v) => v.toFixed(2)).join(',') + ',1.0),clamp(u_on,0.0,1.0));' +
    'gl_FragColor=vec4(c.rgb,c.a*clamp(0.5-d,0.0,1.0));}';

/* The cruise control as shown: { speed: "110" or null, on } from its
 * reading ({ state: 'on' | 'standby', speed: km/h 5-250, or null while the
 * car's set speed is not known: the icon alone }), or null. */
function accShown(r) {
    const v = r && r.value;
    if (!v || typeof v !== 'object' || (v.state !== 'on' && v.state !== 'standby')) {
        return null;
    }
    const k = v.speed;
    if (k === null || k === undefined) {
        return { speed: null, on: v.state === 'on' };
    }
    return typeof k === 'number' && isFinite(k) && k >= 5 && k <= 250 ? { speed: String(Math.round(k)), on: v.state === 'on' } : null;
}

/* B (the iX3's D with the most recuperation) after D, as on its selector */
const STAGES = ['P', 'R', 'N', 'D', 'B'];
const WHITE = [1, 1, 1, 1];
/* the stage in use lit in its colour: P red, R orange, D green, B blue; N white */
const STAGE_COLORS = { P: [1, 0.3, 0.27, 1], R: [1, 0.62, 0.2, 1], D: [0.42, 0.9, 0.58, 1], B: [0.33, 0.66, 1, 1] };
/* km/h, the power's scale, ODO and every small word: light enough to be
 * read with the sun on the panel */
const LABEL = [1, 1, 1, 0.78];
/* the power while it recuperates */
const REGEN = [0.42, 0.9, 0.58, 1];

/* The song's time bar: u_level (0-1) of the layer's width long from its
 * left, u_pos (0-1) of it played: a line 4 px thick with round ends, white
 * where played, the rest 30 %, a dot 10 px across where it is; nothing
 * at 0. */
const songBarFs = (w, h) => 'precision mediump float;varying vec2 v_uv;uniform float u_level;uniform float u_pos;' +
    `void main(){if(u_level<=0.0){gl_FragColor=vec4(0.0);return;}vec2 p=v_uv*vec2(${w}.0,${h}.0);float cy=${(h / 2).toFixed(1)};` +
    `float a0=6.0;float a1=max(a0,u_level*${w}.0-6.0);float hx=mix(a0,a1,clamp(u_pos,0.0,1.0));` +
    'float d=length(p-vec2(clamp(p.x,a0,a1),cy))-2.0;float line=clamp(0.5-d,0.0,1.0)*(p.x<=hx?1.0:0.3);' +
    'float dot=clamp(0.5-(length(p-vec2(hx,cy))-5.0),0.0,1.0);gl_FragColor=vec4(1.0,1.0,1.0,max(line,dot));}';

/* Seconds as "1:23", or "1:02:03" from an hour. */
function songTime(s) {
    const t = Math.max(0, Math.floor(s)), two = (n) => String(n).padStart(2, '0');
    const h = Math.floor(t / 3600), m = Math.floor(t / 60) % 60;
    return (h ? `${h}:${two(m)}` : String(m)) + ':' + two(t % 60);
}

function songProgressLayout(l, p) {
    if (!l || !p || !(p.total > 0)) return null;
    return { barLevel: 1, pos: Math.min(1, Math.max(0, p.pos / p.total)) };
}

/* The driving mode (vehicle_data.js driveModeOf) in the band, left of the
 * cluster's own gear (from about x 1420 on a photo of an iX3, 2026-12-11),
 * in the TEXT font, its capitals 20 px on the band's line (SMALL's foot),
 * coloured as the mode; nothing while the car names none. */
const MODE_H = 37;
const MODE = { x: 1330 - 260, y: Math.round(footOf(BAND_TEXT_Y, BAND_TEXT_H) - 30.5 / 40 * MODE_H), w: 260, h: MODE_H };
const MODE_COLORS = { 'SPORT': [1, 0.45, 0.25, 1], 'SPORT+': [1, 0.3, 0.2, 1], 'ECO PRO': [0.42, 0.85, 1, 1],
    'COMFORT': [1, 1, 1, 0.85], 'COMFORT+': [1, 1, 1, 0.85], 'PERSONAL': [1, 1, 1, 0.85] };
function modeText(r) {
    return r && typeof r.value === 'string' && MODE_COLORS[r.value] ? r.value : '';
}

/* The TEXT font's advances (make_dash_font.py), for fitting the song, at
 * its own size (a line SONG_TEXT_H_FONT high). */
const SONG_TEXT_H_FONT = 40;
let textAdvances = null;
function textAdvance(c) {
    if (!textAdvances) {
        textAdvances = new Map(require('./dash_font_inter.js').TEXT.glyphs.map((g) => [g.char, g.advance]));
    }
    return textAdvances.get(c);
}
/* text's width in the TEXT font at its own size */
function songWidth(text) {
    return Array.from(text).reduce((w, c) => w + (textAdvance(c) || 0), 0);
}
/* text with only what the TEXT font has (anything else left out), its
 * spaces one */
function songClean(text) {
    return Array.from(String(text || '')).filter((c) => textAdvance(c) !== undefined).join('').replace(/\s+/g, ' ').trim();
}
/* A line as it is seen, left to right: Hebrew written right to left, the
 * Latin letters and digits among it left to right (a simple bidi: the
 * line's direction its first strong letter's; spaces and punctuation the
 * direction of the letters round them, else the line's; brackets mirrored
 * in Hebrew). A line without Hebrew as it came. */
const SONG_RTL = /[\u0590-\u05ff]/;
const SONG_LTR = /[0-9A-Za-z\u00aa\u00b5\u00ba\u00c0-\u00d6\u00d8-\u00f6\u00f8-\u00ff]/;
const SONG_MIRROR = { '(': ')', ')': '(', '[': ']', ']': '[', '{': '}', '}': '{', '<': '>', '>': '<', '\u00ab': '\u00bb', '\u00bb': '\u00ab' };
function songVisual(text) {
    const c = Array.from(String(text || ''));
    if (!c.some((ch) => SONG_RTL.test(ch))) {
        return c.join('');
    }
    const kind = c.map((ch) => (SONG_RTL.test(ch) ? 'R' : SONG_LTR.test(ch) ? 'L' : 'N'));
    const base = kind.find((k) => k !== 'N');
    for (let i = 0; i < c.length; i++) {
        if (kind[i] !== 'N') {
            continue;
        }
        let j = i;
        while (j < c.length && kind[j] === 'N') {
            j++;
        }
        const before = i > 0 ? kind[i - 1] : base, after = j < c.length ? kind[j] : base;
        kind.fill(before === after ? before : base, i, j);
        i = j - 1;
    }
    const runs = [];
    for (let i = 0; i < c.length;) {
        let j = i;
        while (j < c.length && kind[j] === kind[i]) {
            j++;
        }
        runs.push(kind[i] === 'R' ? c.slice(i, j).reverse().map((ch) => SONG_MIRROR[ch] || ch) : c.slice(i, j));
        i = j;
    }
    return (base === 'R' ? runs.reverse() : runs).map((r) => r.join('')).join('');
}
/* text, cut with "..." to at most w wide */
function songFit(text, w) {
    let width = songWidth(text);
    if (width <= w) {
        return text;
    }
    const t = Array.from(text);
    const room = w - songWidth('\u2026');
    while (t.length && width > room) {
        width -= textAdvance(t.pop()) || 0;
    }
    /* songClean already removed leading spaces. iDrive lacks trimEnd. */
    return t.join('').trim() + '\u2026';
}
/* The song reading ("first\nsecond\nartist\ncover": the title and the
 * artist, or the head unit's two lines, the artist's first) laid out in
 * the music area: { top (the artist, or ''), bottom (the title), song (its
 * two names as they came), cover (its cover's file, or '') }, each line
 * cut with "..." to the room; a song of one line in bottom alone; null
 * with none. */
function songLayout(r, layout = MUSIC) {
    if (!r || typeof r.value !== 'string') {
        return null;
    }
    const parts = r.value.split('\n');
    const first = songClean(parts[0]), second = songClean(parts[1]), artist = songClean(parts[2]);
    let top = artist && first === artist ? first : second, bottom = artist && first === artist ? second : first;
    if (!bottom) {
        bottom = top;
        top = '';
    }
    if (!bottom) {
        return null;
    }
    const room = layout.room * SONG_TEXT_H_FONT;
    top = songVisual(songFit(top, room / layout.artistH));
    bottom = songVisual(songFit(bottom, room / layout.h));
    return { top: top, bottom: bottom, song: parts[0] + '\n' + (parts[1] || ''), cover: parts[3] || '' };
}

/* The range's bar: a slanted strip as the eDrive app's, u_level (0-1)
 * of it filled, none and no mark below 0. */
const stripHead = (w, h) => 'precision mediump float;varying vec2 v_uv;uniform float u_level;' +
    'vec3 blue(float t){return mix(mix(vec3(0.16,0.38,0.95),vec3(0.33,0.66,1.0),smoothstep(0.0,0.55,t)),vec3(0.86,0.33,0.94),smoothstep(0.7,1.0,t));}' +
    `void main(){vec2 s=vec2(${w}.0,${h}.0);vec2 p=v_uv*s;float m=${Math.ceil(h * 0.3)}.0;float L=s.x-2.0*m;` +
    'float u=p.x+(p.y-s.y*0.5)*0.6-m;' +
    'float inside=clamp(u+0.5,0.0,1.0)*clamp(L-u+0.5,0.0,1.0)*clamp(p.y+0.5,0.0,1.0)*clamp(s.y-p.y+0.5,0.0,1.0);' +
    'float e=u_level*L;float mark=u_level<0.0?0.0:clamp(1.5-abs(u-e),0.0,1.0);vec4 c=vec4(vec3(0.6),0.5);';
const stripTail = 'c=mix(c,vec4(1.0),mark);gl_FragColor=vec4(c.rgb,c.a*inside);}';
const rangeBarFs = (w, h) => stripHead(w, h) +
    'float filled=u_level<0.0?0.0:clamp(e-u+0.5,0.0,1.0);' +
    'c=mix(c,vec4(blue(clamp(u/max(e,1.0),0.0,1.0)),1.0),filled);' + stripTail;
// Power arc, with zero a third of the way along and -1 for missing data.
// Each side ends at the iX3's peak on a logarithmic scale: about as much
// detail as before in normal driving, and room left for a hard acceleration.
const ARC_ZERO = 1 / 3, ARC_DRIVE_KNEE = 40, ARC_REGEN_KNEE = 20;
function powerLevel(k) {
    if (typeof k !== 'number' || !isFinite(k)) {
        return -1;
    }
    const share = (kw, peak, knee) => Math.log(1 + Math.min(kw, peak) / knee) / Math.log(1 + peak / knee);
    const level = k < 0 ? ARC_ZERO * (1 - share(-k, POWER_REGEN_KW, ARC_REGEN_KNEE))
        : ARC_ZERO + (1 - ARC_ZERO) * share(k, POWER_DRIVE_KW, ARC_DRIVE_KNEE);
    return Math.round(level * 1000) / 1000;
}

/* How far the range's bar is filled: the battery's charge, 0-1; -1 with
 * none. */
function rangeLevel(r) {
    return r && typeof r.value === 'number' && r.value >= 0 && r.value <= 100 ? Math.round(r.value) / 100 : -1;
}

/* The charge below 20 % in amber and below 10 % in red, its icon
 * (BATTERY_FS) and number alike; white from 20 % up and with none. */
const CHARGE_LOW = 0.2, CHARGE_VERY_LOW = 0.1;
const AMBER = [1, 0.72, 0.2, 1], RED = STAGE_COLORS.P;
function chargeColor(r) {
    const level = rangeLevel(r);
    return level < 0 || level >= CHARGE_LOW ? WHITE : level < CHARGE_VERY_LOW ? RED : AMBER;
}

/* Test P's full band: faint at its top, black from a third of the way down, as the
 * area the iX3's cluster draws right of its own gear at the bottom (about
 * x 1410-1450, y 668-702). */
const BAND_FS = 'precision mediump float;varying vec2 v_uv;' +
    'void main(){gl_FragColor=vec4(0.0,0.0,0.0,clamp(0.15+2.6*v_uv.y,0.0,1.0));}';

/* What the map need not draw: only what the iX3 cluster's bezel hides at
 * the top, as the map shows under both fades: its two upper corners
 * and the driver camera's housing in the middle, in steps, measured on a
 * photo of the car with the map shown (2026-12-12; the boxes' corners as
 * the reference, within 2 px), each 16 px clear of where the map shows,
 * the housing's 24 px (it stands in front of the panel: seen a little from
 * under it). */
const BEZEL = [
    { x: 0, y: 0, w: 96, h: 120 }, { x: 96, y: 0, w: 128, h: 60 }, { x: 224, y: 0, w: 140, h: 28 },
    { x: 776, y: 0, w: 44, h: 72 }, { x: 820, y: 0, w: 304, h: 100 },
    { x: 1604, y: 0, w: 156, h: 36 }, { x: 1760, y: 0, w: 92, h: 80 }, { x: 1852, y: 0, w: 68, h: 132 }
];
const COVER_TEXT = BEZEL.map((r) => [r.x, r.y, r.w, r.h].join(',')).join(';');

/* What each readout shows. */
function speedText(r, previous) {
    if (!r) return '--';
    const rounded = Math.round(r.value);
    // Keep a digit from flickering at the half-km/h boundary. Only the
    // downward threshold moves, by 0.1 km/h, and never on the way to zero.
    if (rounded > 0 && previous === String(rounded + 1) && r.value >= rounded + 0.4) return previous;
    return String(rounded);
}
function gearText(r) {
    return r ? r.value : '-';
}
function temperatureText(r) {
    return (r ? String(Math.round(r.value)) : '--') + ' °C';
}
/* The range in km; none, or 1000 km or more (none on an iX3), "--". */
function rangeText(r) {
    const ok = r && typeof r.value === 'number' && r.value >= 0 && Math.round(r.value) < 1000;
    return (ok ? String(Math.round(r.value)) : '--') + ' km';
}
/* The battery's charge, after the range's bar. */
function batteryText(r) {
    return (r ? String(Math.round(r.value)) : '--') + ' %';
}
/* The traction's power, in kW: the cluster's eDRIVE needle with the scale
 * learned from the battery's energy (vehicle_data.js reading('powerKw'), power_fit.js),
 * else estimated from it (a share of the most, vehicle_data.js powerOf) and
 * the iX3's (G08) most: 210 kW driving (its motor's rating) and 134 kW
 * recuperating (as spec databases give it, not measured). "84 kW" driving,
 * "-40 kW" (green, powerRegen) recuperating; nothing without either. r: the
 * needle's reading; kw: powerKw. */
const POWER_DRIVE_KW = 210;
const POWER_REGEN_KW = 134;
/* The arc's marks of the most power lately: from PEAK_MIN_KW on. */
const PEAK_MIN_KW = 5, PEAK_HOLD_MS = 8000, PEAK_FADE_MS = 2000;
function powerKwExact(r, kw) {
    if (kw && typeof kw.value === 'number' && isFinite(kw.value)) {
        return kw.value;
    }
    if (!r || typeof r.value !== 'number' || !isFinite(r.value)) {
        return null;
    }
    return r.value / 100 * (r.value < 0 ? POWER_REGEN_KW : POWER_DRIVE_KW);
}
function powerKw(r, kw) {
    const k = powerKwExact(r, kw);
    return k === null ? null : Math.round(k);
}
/* whole kW, as it changes up to ten times a second: "35 kW", "-12 kW" */
function powerText(r, kw) {
    return powerLabel(powerKwExact(r, kw));
}
function powerLabel(k, unit = true) {
    return k === null ? ' ' : String(Math.round(k) || 0) + (unit ? ' kW' : '');
}
function powerRegen(r, kw) {
    const k = powerKw(r, kw);
    return k !== null && k < 0;
}

/* The trip's average consumption in kWh per 100 km (vehicle_data.js
 * consumptionOf), its number ("17,8"; its unit, CONS_UNIT, beside it), one
 * decimal, with the decimal mark given ('.' or ','); 100 or more, or -10
 * or less, "--". */
function consumptionText(r, mark) {
    const ok = r && typeof r.value === 'number' && isFinite(r.value) && r.value > -9.95 && r.value < 99.95;
    return ok ? r.value.toFixed(1).replace('.', mark === ',' ? ',' : '.') : '--';
}
/* The decimal mark of a language (i18n.js language()): a point in these,
 * a comma in the rest of the app's. */
const POINT_LANGS = ['en', 'he', 'ja', 'ko', 'th', 'zh-CN', 'zh-TW'];
function decimalMark(lang) {
    return POINT_LANGS.indexOf(lang) >= 0 ? '.' : ',';
}

/* The panel font includes Latin-1. Use the full weekday in Portuguese
 * and English without depending on ICU or the process time zone. */
const WEEKDAYS = {
    pt: ['Domingo', 'Segunda-feira', 'Terça-feira', 'Quarta-feira', 'Quinta-feira', 'Sexta-feira', 'Sábado'],
    en: ['Sunday', 'Monday', 'Tuesday', 'Wednesday', 'Thursday', 'Friday', 'Saturday'],
    de: ['Sonntag', 'Montag', 'Dienstag', 'Mittwoch', 'Donnerstag', 'Freitag', 'Samstag'],
    es: ['Domingo', 'Lunes', 'Martes', 'Miércoles', 'Jueves', 'Viernes', 'Sábado'],
    fr: ['Dimanche', 'Lundi', 'Mardi', 'Mercredi', 'Jeudi', 'Vendredi', 'Samedi'],
    it: ['Domenica', 'Lunedì', 'Martedì', 'Mercoledì', 'Giovedì', 'Venerdì', 'Sabato']
};
/* Take a single sample for all three labels, including at local midnight.
 * clockOffsetOf supplies the HMI's current UTC offset in minutes. */
function clockText(r, now, lang = 'en') {
    const d = new Date(r && Number.isFinite(r.value) && Number.isFinite(now) ? now + r.value * 60000 : NaN);
    if (!Number.isFinite(d.getTime())) return { weekday: '', date: '--/--/----', time: '--:--' };
    const days = WEEKDAYS[String(lang).split('-')[0]] || WEEKDAYS.en;
    const two = (n) => String(n).padStart(2, '0');
    return {
        weekday: days[d.getUTCDay()],
        date: two(d.getUTCDate()) + '/' + two(d.getUTCMonth() + 1) + '/' + d.getUTCFullYear(),
        time: two(d.getUTCHours()) + ':' + two(d.getUTCMinutes())
    };
}

/* The odometer (vehicle_data.js odometerOf), whole km with the thousands
 * grouped by the mark the decimal mark is not ("24.318 km" with a decimal
 * comma); '' with none. */
function odometerText(r, mark) {
    if (!r || typeof r.value !== 'number' || !isFinite(r.value) || r.value <= 0) {
        return '';
    }
    return String(Math.floor(r.value)).replace(/\B(?=(\d{3})+(?!\d))/g, mark === ',' ? '.' : ',') + ' km';
}

/* Stats for nerds in the odometer's place (the app's Map performance
 * page): the map's updates a second and KB an update as the render's
 * status has them ("9,8 fps  214 KB/quadro"); '' while it has none. */
const NERD_W = 440, NERD_H = 30, NERD_Y = 670;
function nerdText(rs, mark) {
    if (!rs || rs.perf_stats !== 1 || typeof rs.map_kb !== 'number' || !isFinite(rs.map_kb)) {
        return '';
    }
    const fps = Number(rs.map_fps);
    if (rs.map_fps === undefined || !isFinite(fps) || fps < 0) {
        return '';
    }
    return i18n.t('{0} fps  {1} KB/frame', fps.toFixed(1).replace('.', mark === ',' ? ',' : '.'), String(Math.round(rs.map_kb)));
}

/* The selector's position the gear readout names (D for D5), or null. */
function stageOf(r) {
    const c = r && String(r.value).charAt(0);
    return STAGES.indexOf(c) >= 0 ? c : null;
}

function rect(x, y, w, h) { return { x, y, w, h }; }

const SPEED_ITEM = { key: 'speed', font: 'big', rect: rect(102, 179, 356, 178),
    text: (v, shown) => speedText(shown ? shown.speed : (v.fresh('speed', SPEED_FRESH_MS) ? v.reading('speed') : null),
        shown && shown.previousSpeed) };

const glsl3 = (c) => `vec3(${c.slice(0, 3).map((x) => x.toFixed(2)).join(',')})`;

/* On the stepped panel the block under the gear, inside the arc, is this
 * trip's: the distance, the average consumption and, in P, the energy
 * recovered.
 * The band's left is the car's: the charge, the range and, in P, the
 * odometer, or with a route the charge expected on arrival. The
 * band's middle stays free for the turn card (the map service's "band"). */
const CHARGE_ICON = rect(82, 667, 54, 28);
const TRIP = rect(1392, 404, 182, 40), TRIP_LABEL = rect(1586, 411, 150, 33);
const CONS = rect(1392, 452, 182, 40), CONS_LABEL = rect(1586, 461, 166, 30);
const RECOVERED = rect(1392, 500, 182, 40), RECOVERED_LABEL = rect(1586, 507, 150, 33);
/* the odometer after the range, smaller to end clear of the belt warning */
const TOTAL = rect(392, 666, 150, 33), TOTAL_WORD_GAP = 8, BELT_X = 588;
/* the charge expected on arrival, nearly as large as the charge now */
const ARRIVAL = rect(398, 665, 100, 34), ARRIVAL_WORD_Y = 667, ARRIVAL_WORD_H = 33;
/* the performance statistics, between the song and the band */
const NERD_LEFT = rect(74, 621, 440, 25);
/* the tyres, under the trip and below the arc's end: the car from above, a
 * pressure beside each wheel and, while one is low, a warning sign */
const TYRE_CAR = rect(1594, 552, 52, 86);
const TYRES = [rect(1508, 551, 78, 42), rect(1654, 551, 98, 42), rect(1508, 597, 78, 42), rect(1654, 597, 98, 42)];
const TYRE_WARN = rect(1450, 570, 56, 50);
/* a triangle with round corners and a "!", amber, or red with u_red 1 */
const TYRE_WARN_FS = 'precision mediump float;varying vec2 v_uv;uniform float u_red;' +
    'float seg(vec2 p,vec2 a,vec2 b){vec2 d=b-a;return length(p-a-d*clamp(dot(p-a,d)/dot(d,d),0.0,1.0));}' +
    'void main(){vec2 p=v_uv*vec2(56.0,50.0);vec2 a=vec2(28.0,6.0),b=vec2(51.0,44.0),c=vec2(5.0,44.0);' +
    'float d=min(seg(p,a,b),min(seg(p,b,c),seg(p,c,a)))-2.5;' +
    'd=min(d,seg(p,vec2(28.0,20.0),vec2(28.0,30.0))-2.5);d=min(d,length(p-vec2(28.0,37.5))-2.7);' +
    `gl_FragColor=vec4(mix(${glsl3(AMBER)},${glsl3(RED)},u_red),clamp(0.5-d,0.0,1.0));}`;
/* Shown this long when the first pressures come, then only while one is low. */
const TYRE_INTRO_MS = 10000;
const TYRE_CAR_FS = 'precision mediump float;varying vec2 v_uv;uniform vec4 u_low;' +
    'float box(vec2 p,vec2 b,float r){vec2 q=abs(p)-b+r;return length(max(q,0.0))+min(max(q.x,q.y),0.0)-r;}' +
    'void main(){vec2 p=v_uv*vec2(44.0,72.0)-vec2(22.0,36.0);' +
    'float body=1.0-smoothstep(0.6,1.8,abs(box(p,vec2(13.0,32.0),9.0)));' +
    'float glass=1.0-smoothstep(0.0,1.2,min(box(p-vec2(0.0,-12.0),vec2(8.5,4.0),2.0),box(p-vec2(0.0,19.0),vec2(8.0,3.0),2.0)));' +
    'float wheel=1.0-smoothstep(0.0,1.2,box(vec2(abs(p.x)-17.0,abs(p.y)-18.0),vec2(2.6,7.0),2.0));' +
    'float low=p.y<0.0?(p.x<0.0?u_low.x:u_low.y):(p.x<0.0?u_low.z:u_low.w);' +
    `vec3 warn=mix(${glsl3(AMBER)},${glsl3(RED)},step(1.5,low));` +
    'vec3 c=mix(vec3(0.70),mix(vec3(0.9),warn,step(0.5,low)),wheel);' +
    'gl_FragColor=vec4(c,max(wheel,max(body*0.85,glass*0.45)));}';

/* The panel's words, as the weekday: English where a language has none. */
const WORDS = {
    pt: ['viagem', 'odo', 'recuperados', 'chegada'],
    en: ['trip', 'odo', 'recovered', 'arrival'],
    de: ['Fahrt', 'odo', 'rekuperiert', 'Ziel'],
    es: ['viaje', 'odo', 'recuperados', 'llegada'],
    fr: ['trajet', 'odo', 'récupérés', 'arrivée'],
    it: ['viaggio', 'odo', 'recuperati', 'arrivo']
};
function panelWords(lang) {
    return WORDS[String(lang).split('-')[0]] || WORDS.en;
}

/* "24,6 km" or "1,8 kWh": one decimal, whole from 100 on; '' with none. */
/* The charge on reaching the destination, %: the car's own range says how
 * far the charge goes, so the route takes its share of it. Rounded down, and
 * 0 for a route longer than the range; previous stands until the value is a
 * quarter clear of it, so it does not flicker. null with no route or a
 * reading missing. */
function arrivalCharge(battery, range, routeM, previous) {
    const ok = (r) => r && Number.isFinite(r.value);
    if (!ok(battery) || !ok(range) || range.value <= 0 || !Number.isFinite(routeM) || routeM < 0) return null;
    const x = Math.max(0, battery.value * (1 - routeM / 1000 / range.value));
    if (Number.isFinite(previous) && x > previous - 0.25 && x < previous + 1.25) return previous;
    return Math.floor(x);
}

function amountText(r, unit, mark) {
    if (!r || typeof r.value !== 'number' || !isFinite(r.value) || r.value < 0) {
        return '';
    }
    const t = r.value >= 99.95 ? String(Math.round(r.value)) : r.value.toFixed(1);
    return t.replace('.', mark === ',' ? ',' : '.') + ' ' + unit;
}

function turnNearM(kmh) {
    if (typeof kmh !== 'number' || !isFinite(kmh)) return 300;
    return Math.min(TURN_NEAR_MAX_M, Math.max(TURN_NEAR_MIN_M, Math.round(kmh / 3.6 * TURN_NEAR_S / 25) * 25));
}

/* One tyre's pressure ({ p, low }) in the car's unit: "2,7" bar, "39" psi. */
function tyreText(w, unit, mark) {
    return w.p === null ? '--' : unit === 'bar' ? w.p.toFixed(1).replace('.', mark === ',' ? ',' : '.') : String(Math.round(w.p));
}

const TURN_NEAR_S = 12, TURN_NEAR_MIN_M = 150, TURN_NEAR_MAX_M = 500;

function instruments(stepped) {
    const items = [
        SPEED_ITEM,
        { key: 'speedUnit', font: 'small', rect: rect(220, 353, 120, 38), text: () => 'km/h', color: () => LABEL },
        { key: 'power', font: 'small', rect: stepped ? rect(1475, 188, 290, 82) : rect(1420, 189, 310, 80),
            /* an electric car's not read: "--", never a 0 */
            text: (v, shown) => (shown.kw === null && v.reading('battery') ? '--' : powerLabel(shown.kw, false)),
            color: (v, shown) => (shown ? Math.round(shown.kw) < 0 : powerRegen(v.reading('power'), v.reading('powerKw'))) ? REGEN : WHITE },
        { key: 'powerUnit', font: 'small', rect: stepped ? rect(1580, 272, 80, 32) : rect(1535, 277, 80, 30),
            text: (v, shown) => shown.kw === null ? ' ' : 'kW', color: () => LABEL },
        { key: 'range', font: 'small', align: 'left', rect: rect(256, 663, 126, 36), text: (v) => rangeText(v.reading('range')),
            color: (v) => chargeColor(v.reading('battery')) },
        { key: 'battery', font: 'small', align: 'left', rect: rect(148, 663, 102, 36), text: (v) => batteryText(v.reading('battery')),
            color: (v) => chargeColor(v.reading('battery')) },
        { key: 'consumption', font: 'small', align: 'right', rect: stepped ? CONS : rect(382, 663, 76, 36),
            text: (v, d) => consumptionText(v.reading('consumption'), d.decimal) },
        { key: 'consumptionUnit', font: 'small', align: 'left', rect: stepped ? CONS_LABEL : rect(466, 675, 118, 21),
            text: () => CONS_UNIT, color: () => (stepped ? LABEL : WHITE) },
        { key: 'date', font: 'small', rect: DATE, text: (v, shown) => shown.clock.date },
        { key: 'clock', font: 'small', align: 'right', rect: CLOCK, text: (v, shown) => shown.clock.time },
        { key: 'temperature', font: 'small', align: 'right', rect: TEMPERATURE, text: (v) => temperatureText(v.reading('temperature')) },
        // Under the power, or beside the iX3 mask in the parked tests.
        { key: 'stage', font: 'small', rect: stepped ? rect(1560, 316, 120, 72)
            : rect(IX3_MASK.x + IX3_MASK.w + 36, IX3_MASK.y + (IX3_MASK.h - 68) / 2, 96, 68),
            text: (v) => stageOf(v.reading('gear')) || '-',
            color: (v) => STAGE_COLORS[stageOf(v.reading('gear'))] || WHITE }
    ];
    return items;
}

const ITEMS = instruments(true);
// Half a percent below each limit: u_level holds whole percents.
const BATTERY_FS = 'precision mediump float;varying vec2 v_uv;uniform float u_level;' +
    'void main(){vec2 p=v_uv*vec2(54.0,28.0);vec2 q=abs(p-vec2(24.0,14.0));' +
    'float d=max(q.x-23.0,q.y-13.0);float outline=1.0-smoothstep(0.6,1.6,abs(d));' +
    'float tip=step(49.0,p.x)*step(q.y,6.0);float fill=step(d,-3.0)*step(p.x,4.0+40.0*u_level);' +
    `float low=step(0.0,u_level)*step(u_level,${(CHARGE_LOW - 0.005).toFixed(3)});` +
    `vec3 warn=mix(${glsl3(AMBER)},${glsl3(RED)},step(u_level,${(CHARGE_VERY_LOW - 0.005).toFixed(3)}));` +
    'gl_FragColor=vec4(mix(mix(vec3(0.78),vec3(0.92),fill),warn,low),max(fill,max(tip,outline)));}';

// Drives use the stepped layout; only the parked tests take the other.
function panelLayout(stepped = true) {
    const items = stepped ? ITEMS : instruments(false);
    const power = items.find((it) => it.key === 'power');
    const unit = items.find((it) => it.key === 'powerUnit');
    const gear = items.find((it) => it.key === 'stage');
    return {
        stepped, items, power, unit, gear, song: MUSIC,
        slow: items.filter((it) => it !== SPEED_ITEM && it !== power && it !== unit && it !== gear),
        sides: [false, true].map((right) => sideEffect(right, stepped ? 646 : 660, stepped))
    };
}

class Dashboard {
    /* options: control (WazeClusterControl: renderStatus, holdRender,
     * sendDash), vehicle (VehicleData), makeRender (() => a
     * ClusterRender), makeFont ('BIG' | 'SMALL' => a Font), makeText ((cr,
     * font, fontRef, opts) => a Text), language (() => the HMI's
     * language, i18n.js language(), for the decimal mark), cover (a
     * CoverArt, cover_art.js), log, now, setInterval, clearInterval. */
    constructor(options) {
        const o = options || {};
        this._layout = panelLayout();
        this._test = 'off';
        this._testUntil = 0;
        this._sceneTest = null;
        this._parkLost = () => {
            if (this._test !== 'off') this.setPanelTest('off', 'park lost');
        };
        this._control = o.control;
        this._vehicle = o.vehicle;
        this._log = o.log || { info() {}, warn() {} };
        this._now = o.now || (() => process.uptime() * 1000);
        this._setInterval = o.setInterval || setInterval;
        this._clearInterval = o.clearInterval || clearInterval;
        this._language = typeof o.language === 'function' ? o.language : () => 'en';
        this._cover = o.cover || new (require('./cover_art.js').CoverArt)({ size: SONG_COVER, radius: SONG_COVER_R,
            note: (line) => this._control && this._control.sendNote(line) });
        this._makeRender = o.makeRender || (() => {
            const { ClusterRender } = require('./cluster_render_client.js');
            return new ClusterRender(APP);
        });
        this._makeFont = o.makeFont || ((which) => {
            const f = interGlyphs(which);
            return require('./cluster_render_text.js').Font.fromGlyphs(f.line, f.glyphs);
        });
        this._makeText = o.makeText || ((cr, font, ref, opts) => {
            const { Text } = require('./cluster_render_text.js');
            return new Text(cr, font, ref, opts);
        });
        this._timer = null;
        this._pulse = null;
        this._stats = null;
        this._refreshAt = null;
        this._heartbeatAt = null;
        this._cr = null;
        this._fonts = {};
        this._required = [];    /* all layers required for full-screen permission */
        this._bars = {};        /* 'range' and 'power' -> their bar's layer */
        this._levels = {};      /* each bar's u_level as last set */
        this._texts = {};       /* item key -> its Text */
        this._weekday = null;
        this._mode = null;      /* the driving mode's layer: { text, shown, value } */
        this._song = null;      /* the song's layers: { note, title, artist, cover, bar }, its layout as last set, shown */
        this._acc = null;       /* the cruise control's layers: { icon, speed, unit, key, shown } */
        this._odo = null;       /* the odometer's layers: { label, number, value, x, shown } */
        this._nerd = null;      /* stats for nerds in its place, or under the song: { text, value, shown } */
        this._way = null;       /* the trip and the odometer: { trip, total, key } */
        this._energy = null;    /* the recovered energy and the tyres */
        this._tyresAt = null;   /* when the first pressures were shown */
        this._peaks = null;     /* the arc's recent peaks: { drive, regen: { kw, at }, key } */
        this._colors = {};      /* item key -> its colour as last set */
        this._labels = {};
        this._states = {};      /* layer ref -> its state, as cluster-render says */
        this._shown = null;     /* the layers asked visible */
        this.live = false;      /* the last word to the render */
        this._why = '';
    }

    theme() { return 'minimal'; }

    panelTest() { return this._test; }

    canPanelTest() {
        const cr = this._cr;
        return !!(!this._sceneTest && this.live && cr && !cr.quarantine &&
            this._control.connectedRender() && !this._unavailable(this._control.renderStatus) &&
            this._vehicle.parkedForPanelTest && this._vehicle.parkedForPanelTest());
    }

    preparingPanelTest() { return !!this._sceneTest && !this._sceneTest.shown; }

    canSceneTest(mode) {
        const rs = this._control.connectedRender() && this._control.renderStatus;
        if (!rs || rs.target !== 'panel' || rs.bmw_route || rs.cluster === 0) return false;
        if (BAND_TESTS.includes(mode) && rs.panel_probe_max !== 'P') return false;
        if (!this._sceneTest) return rs.panel_probe === 'off' && this.canPanelTest();
        return this._sceneTest.shown && rs.panel_probe === this._test && this._vehicle.parkedForPanelTest();
    }

    // G–P have their own short lease. No normal dashboard heartbeat or
    // full-height layer may slip between releasing and creating the scene.
    _startSceneTest(mode) {
        if (!this.canSceneTest(mode)) return this._test;
        const old = this._test;
        const now = this._now();
        this._sceneTest = { phase: 'prepare', started: now, sent: null, released: null, shown: false };
        this._test = mode;
        this._testUntil = now + PANEL_TEST_MS;
        this.live = false;
        this._stats = null;
        this._heartbeatAt = this._refreshAt = null;
        this._dropLayers();
        this._layout = panelLayout(false);
        this._sayNote(`panel test: ${old} -> ${mode} theme=${this.theme()} prepare`);
        this._sceneTick(false);
        return this._test;
    }

    _stopSceneTest(why) {
        const mode = this._test;
        this._test = 'off';
        this._sceneTest = null;
        this._testUntil = 0;
        this._dropLayers();
        this._layout = panelLayout();
        this._refreshAt = null;
        try { this._control.sendDash(false, ''); } catch (e) { /* owner loss also releases the map */ }
        this._sayNote(`panel test: ${mode} -> off ${why || 'selection'}`);
    }

    _sceneTick(full) {
        const s = this._sceneTest;
        try {
            if (full) this._poll(false, true, s.shown);
            else if (s.shown) this._poll(true);
            if (this._sceneTest !== s) return;  // vehicle notification during poll
            const now = this._now();
            const rs = this._control.connectedRender() && this._control.renderStatus;
            if (now >= this._testUntil || (s.sent !== null && now - s.sent >= 1500))
                return this._stopSceneTest('timeout');
            if (!rs || rs.target !== 'panel' || !rs.panel_probe || rs.bmw_route || rs.cluster === 0 ||
                (BAND_TESTS.includes(this._test) && rs.panel_probe_max !== 'P') ||
                rs.state === 'error' || rs.state === 'frozen' || !this._vehicle.parkedForPanelTest())
                return this._stopSceneTest('park or panel unavailable');
            if (!s.shown && now - s.started > SCENE_START_MS)
                return this._stopSceneTest('scene not confirmed');
            if (s.phase === 'prepare') {
                if (rs.panel_probe === 'prepare' && rs.state === 'off') {
                    if (s.released === null) s.released = now;
                    if (now - s.released >= PANEL_RELEASE_MS) {
                        s.phase = this._test;
                        s.sent = null;
                    }
                } else if (s.released !== null) return this._stopSceneTest('release lost');
            }
            if (s.phase !== 'prepare') {
                if (rs.panel_probe === this._test) {
                    if (!this._cr) this._draw();
                    const cr = this._cr;
                    const mapReady = this._test === 'K' ? rs.state === 'off' : rs.state === 'showing';
                    if (cr.quarantine || (s.shown && (!mapReady || !cr.ready || !cr.texts)))
                        return this._stopSceneTest('render lost');
                    if (cr.ready && cr.texts && mapReady) {
                        if (full || !this._shown) this._write(false);
                        else this._writePower(this._writeSpeed(), true);
                        this._visible(true);
                        const shown = this._required.length && this._required.every((r) => r && this._states[r] === 'shown');
                        if (s.shown && !shown) return this._stopSceneTest('layers lost');
                        if (shown && !s.shown) {
                            s.shown = true;
                            this._sayNote(`panel test: ${this._test} shown theme=${this.theme()} delay_ms=${Math.round(now - s.started)}`);
                        }
                    }
                } else if (this._cr || rs.panel_probe !== 'prepare') return this._stopSceneTest('probe lost');
            }
            if (s.sent === null || now - s.sent >= HEARTBEAT_MS) {
                if (this._control.sendDash(true, '', undefined, this.theme(), s.phase) === false)
                    return this._stopSceneTest('heartbeat failed');
                s.sent = now;
            }
        } catch (e) {
            this._stopSceneTest('scene failed: ' + e.message);
        }
    }

    setPanelTest(mode, reason) {
        if (SCENE_TESTS.includes(mode)) return mode === this._test ? mode : this._startSceneTest(mode);
        if (this._sceneTest) this._stopSceneTest(reason);
        return 'off';
    }

    start() {
        if (this._timer) {
            return;
        }
        this._control.holdRender(true);
        if (this._vehicle.on) this._vehicle.on('parkLost', this._parkLost);
        this._vehicle.start();
        // Speed and gear come from notifications. Only every fifth tick handles
        // trip integration and media. Count actual timer delays separately.
        let elapsed = 0;
        this._timer = this._setInterval(() => {
            const start = this._now();
            const stats = this._stats;
            if (stats) stats.tick(start, FAST_TICK_MS);
            elapsed += FAST_TICK_MS;
            if (elapsed >= TICK_MS) {
                elapsed = 0;
                this.tick();
            } else {
                this._tickFast();
            }
            if (stats) {
                const key = elapsed ? 'fast' : 'full';
                stats[key] = Math.max(stats[key], this._now() - start);
            }
        }, FAST_TICK_MS);
        this._pulse = this._setInterval(() => this._heartbeat(), HEARTBEAT_MS);
        this.tick();
    }

    stop() {
        if (this._timer) {
            this._clearInterval(this._timer);
            this._timer = null;
            this._clearInterval(this._pulse);
            this._pulse = null;
        }
        this._say(false, 'the app stops');
        this._undraw();
        if (this._vehicle.removeListener) this._vehicle.removeListener('parkLost', this._parkLost);
        this._vehicle.stop();
        this._control.holdRender(false);
    }

    _poll(fast, panel, showing) {
        const start = this._now();
        if (fast) {
            if (this._vehicle.pollPower) this._vehicle.pollPower();
        } else if (this._vehicle.poll) {
            this._vehicle.poll(panel, showing);
        }
        if (this._stats) this._stats.poll = Math.max(this._stats.poll, this._now() - start);
    }

    _tickFast() {
        if (this._sceneTest) return this._sceneTick(false);
        if (!this._shown || !this._cr || !this._cr.ready || !this._cr.texts) {
            return;
        }
        try {
            const rs = this._control.connectedRender() && this._control.renderStatus;
            if (rs && rs.target === 'panel' && rs.state === 'showing') {
                // Speed is notification-backed and safety-relevant. Put it
                // on screen before a possibly delayed synchronous power read.
                const write = this._writeSpeed();
                this._poll(true);
                write.powerStart = this._now();
                this._writePower(write, true);
                this._finishWrite(write, true);
            }
        } catch (err) {
            this._say(false, 'fast update failed: ' + (err && err.message));
        }
    }

    /* The full tick owns entry into full-screen mode. Any tick may revoke it. */
    tick() {
        if (this._sceneTest) return this._sceneTick(true);
        let why = '';
        try {
            const rs = this._control.connectedRender() ? this._control.renderStatus : null;
            const panel = !!rs && rs.target === 'panel';
            this._poll(false, panel, panel && rs.state === 'showing');
            // An older map service only fills the whole panel, the cluster's
            // own gear included: the map stays in the centre with it.
            const segmented = panel && !!rs.panel_layout;
            if (segmented && !this._cr) {
                this._draw();
            } else if (!segmented && this._cr) {
                this._undraw();
            }
            if (!this._cr) {
                why = !rs ? 'no word from the render' : panel ? 'the map service cannot leave the gear visible'
                    : 'the map is not on the whole cluster';
            } else {
                const showing = rs.state === 'showing';
                this._visible(showing);
                this._write();
                why = this._unavailable(rs);
            }
        } catch (err) {
            why = 'failed: ' + (err && err.message);
        }
        if (why || !this.live) this._say(!why, why);
    }

    _unavailable(rs) {
        if (!rs || rs.target !== 'panel' || rs.state !== 'showing') return 'the map is not shown';
        const cr = this._cr;
        if (!this._shown) return 'the map is not shown';
        if (!cr || !cr.ready) return 'cluster-render not connected';
        if (!cr.texts) return 'cluster-render draws no text';
        if (!(this._required.length > 0 && this._required.every((r) => r && this._states[r] === 'shown'))) return 'the readouts are not on screen yet';
        if (!this._vehicle.fresh('speed', SPEED_FRESH_MS)) return 'no speed from the car';
        return '';
    }

    // A timer on the same event loop cannot hide a hung app. Renew only
    // after another successful instrument update, never from a cached live bit.
    _heartbeat() {
        if (!this.live) return;
        try {
            const why = this._unavailable(this._control.connectedRender() && this._control.renderStatus);
            if (why) return this._say(false, why);
            if (this._refreshAt !== null && this._now() - this._refreshAt <= TICK_MS) this._say(true, '');
        } catch (err) {
            this._say(false, 'heartbeat failed: ' + (err && err.message));
        }
    }

    _say(live, why) {
        this._refreshAt = null;
        if (!live) this.setPanelTest('off', 'dashboard released');
        if (!live) this._heartbeatAt = null;
        if (!live) this._stats = null;
        else if (!this._stats) this._stats = new DashboardStats(this._now());
        let sent = true;
        if (live || this.live) {
            try {
                const accepted = this._control.sendDash(live, live ? COVER_TEXT : '',
                    live ? this._stats.heartbeat(this._now()) : undefined, this.theme(), undefined, live ? this._turnNear() : undefined);
                if (accepted === false) sent = false;
                else if (live) this._heartbeatAt = this._now();
            } catch (e) {
                sent = false;
                /* the render's own timeout puts the gauges back */
            }
        }
        if (live !== this.live || why !== this._why) {
            this._log.info(live ? 'readouts: on screen; panel layout stepped'
                : `readouts: the map stays in the centre (${why})`);
        }
        this.live = live;
        this._why = why;
        return sent;
    }

    /* From how far a turn stands out on the turn card, in metres: some 12
     * seconds at the speed now, in steps of 25. */
    _turnNear() {
        const r = this._vehicle.reading('speed');
        return turnNearM(r && r.value);
    }

    /* The song's pill: its text and width from the reading now, shown
     * while the readouts are and there is a song. Never throws. */
    _writeSong() {
        const s = this._song;
        if (!s) {
            return;
        }
        try {
            const m = this._layout.song;
            const l = songLayout(this._vehicle.reading('song'), m);
            this._cover.want(l ? l.cover : null, l ? l.song : null);
            const art = l && s.cover ? this._cover.current() : null;
            if (art && art.version !== s.coverVersion && this._cr.pixels(s.cover, null, art.rgba)) {
                s.coverVersion = art.version;
            }
            const pic = !!art && art.version === s.coverVersion;
            const key = l ? l.top + '\n' + l.bottom : '';
            if (key !== s.key) {
                s.key = key;
                this._sayNote(`readouts: song shown: ${l ? JSON.stringify(l.top + ' / ' + l.bottom) : 'none'}`);
                if (l) {
                    s.artist.set(l.top);
                    s.title.set(l.bottom);
                    this._cr.set(s.title.ref, { y: l.top ? m.title : m.one });
                }
            }
            const p = l ? this._progress() : null;
            const g = s.bar ? songProgressLayout(l, p) : null;
            if (g) {
                const bar = Math.round(g.barLevel * 10000) / 10000 + ' ' + Math.round(g.pos * 1000) / 1000;
                if (bar !== s.barKey) {
                    s.barKey = bar;
                    this._cr.uniform(s.bar, 'u_level', [g.barLevel]);
                    this._cr.uniform(s.bar, 'u_pos', [g.pos]);
                }
                const times = [songTime(Math.min(p.pos, p.total)), songTime(p.total)];
                s.times.forEach((t, i) => {
                    if (times[i] !== s.timesShown[i]) t.set(times[i]);
                });
                s.timesShown = times;
            }
            const on = !!this._shown && !!l;
            if (on !== s.shown) {
                s.shown = on;
                [s.title.ref, s.artist.ref].forEach((r) => { if (r) this._cr.set(r, { visible: on }); });
            }
            const rowOn = on && !!g;
            if (rowOn !== s.rowOn) {
                s.rowOn = rowOn;
                [s.bar].concat(s.times.map((t) => t.ref)).forEach((r) => this._cr.set(r, { visible: rowOn }));
            }
            const showPic = on && pic;
            if (showPic !== s.pic || on !== s.noteOn) {
                s.pic = showPic;
                s.noteOn = on;
                this._cr.set(s.note.ref, { visible: on && !showPic });
                if (s.cover) {
                    this._cr.set(s.cover, { visible: showPic });
                }
            }
        } catch (e) {
            /* the song is never worth the readouts: noted, once per reason */
            const why = String(e && e.message);
            if (why !== s.failed) {
                s.failed = why;
                this._log.warn(`readouts: the song not updated: ${why}`);
                this._sayNote(`readouts: the song not updated: ${why}`);
            }
        }
    }

    /* A line for the render's log (the app's notes). Never throws. */
    _sayNote(line) {
        try {
            if (this._control && this._control.sendNote) this._control.sendNote(line);
        } catch (e) {
            /* never worth the readouts */
        }
    }

    /* Optional band labels use the same TEXT atlas as the song. */
    _writeBandLabel(m, t, color) {
        if (!m) {
            return;
        }
        try {
            if (t !== m.value) {
                m.value = t;
                if (t) {
                    m.text.set(t);
                    if (color) m.text.color(color);
                }
            }
            const on = !!this._shown && !!t;
            if (on !== m.shown) {
                m.shown = on;
                this._cr.set(m.text.ref, { visible: on });
            }
        } catch (e) {
            /* never worth the readouts */
        }
    }

    /* The odometer in the band's middle, the label and the km centred
     * together, shown while the readouts are and the car gives it. Never
     * throws. */
    _writeOdo() {
        const o = this._odo;
        if (!o && !this._way) {
            return;
        }
        try {
            const mark = decimalMark(this._language());
            const rs = this._control && this._control.connectedRender() ? this._control.renderStatus : null;
            const nerd = this._nerd ? nerdText(rs, mark) : '';
            if (this._nerd) {
                if (nerd && nerd !== this._nerd.value) {
                    this._nerd.value = nerd;
                    this._nerd.text.set(nerd);
                }
                const on = !!this._shown && !!nerd;
                if (on !== this._nerd.shown) {
                    this._nerd.shown = on;
                    this._cr.set(this._nerd.text.ref, { visible: on });
                }
            }
            if (this._way) {
                this._writeWay(mark);
                return;
            }
            /* the odometer, or none while the stats take its place */
            const t = nerd ? '' : odometerText(this._vehicle.reading('odometer'), mark);
            if (t !== o.value) {
                o.value = t;
                if (t) {
                    o.number.set(t);
                    const lw = o.labelFont.measure(ODO_LABEL, ODO_LABEL_H, 0).width;
                    const nw = o.numberFont.measure(t, BAND_TEXT_H, 0).width;
                    const x = Math.round(ODO_MID - (lw + ODO_GAP + nw) / 2);
                    if (x !== o.x) {
                        o.x = x;
                        this._cr.set(o.label.ref, { x: x });
                        this._cr.set(o.number.ref, { x: Math.round(x + lw + ODO_GAP) });
                    }
                }
            }
            const on = !!this._shown && !!t;
            if (on !== o.shown) {
                o.shown = on;
                this._cr.set(o.label.ref, { visible: on });
                this._cr.set(o.number.ref, { visible: on });
            }
        } catch (e) {
            /* never worth the readouts */
        }
    }

    /* The distance driven this trip, under the gear, and in P the odometer in
     * the band, each with its word. With a route, the charge expected on
     * arrival takes the odometer's place, in any gear. */
    _writeWay(mark) {
        const w = this._way, v = this._vehicle;
        const all = panelWords(this._language());
        const rs = this._control && this._control.connectedRender() ? this._control.renderStatus : null;
        const battery = v.reading('battery');
        w.arrival = arrivalCharge(battery, v.reading('range'), rs ? rs.route_m : null, w.arrival);
        const routed = w.arrival !== null, words = [all[0], routed ? all[3] : all[1]];
        const texts = [amountText(v.reading('tripKm'), 'km', mark), routed ? `${w.arrival} %`
            : stageOf(v.reading('gear')) === 'P' ? odometerText(v.reading('odometer'), mark) : ''];
        const key = texts.concat(words).join('|');
        if (key !== w.key) {
            w.key = key;
            const far = routed ? w.goal : w.total;
            [w.trip, far].forEach((p, i) => {
                if (!texts[i]) return;
                p.number.set(texts[i]);
                p.word.set(words[i]);
            });
            /* the odometer's word follows its number */
            const place = (ref, font, text, h, x) => {
                const width = Math.ceil(font.measure(text, h, 0).width);
                this._cr.set(ref, { x: x, w: width });
                return x + width;
            };
            if (routed) this._cr.set(w.goal.number.ref, { color: chargeColor({ value: w.arrival }) });
            if (texts[1]) {
                const x = place(far.number.ref, routed ? this._fonts.small : w.font, texts[1], routed ? ARRIVAL.h : TOTAL.h, routed ? ARRIVAL.x : TOTAL.x);
                place(far.word.ref, w.font, words[1], routed ? ARRIVAL_WORD_H : TOTAL.h, x + TOTAL_WORD_GAP);
            }
        }
        [w.trip, w.total, w.goal].forEach((p, i) => {
            const on = !!this._shown && !!texts[Math.min(i, 1)] && (i === 0 || routed === (i === 2));
            if (on !== p.shown) {
                p.shown = on;
                [p.number.ref, p.word.ref].forEach((ref) => this._cr.set(ref, { visible: on }));
            }
        });
    }

    /* In P the energy recovered this trip; under it the tyres when their first
     * pressures come and while one is low, then with a warning. In P only: under way the block
     * keeps what is read at a glance. Never throws. */
    _writeEnergy(shown) {
        const e = this._energy;
        if (!e) {
            return;
        }
        try {
            const r = this._vehicle.reading('tyres'), tyres = r && r.value;
            const now = this._now();
            if (tyres && this._shown && this._tyresAt === null) this._tyresAt = now;
            const tyresOn = !!this._shown && !!tyres &&
                (tyres.wheels.some((w) => w.low > 0) || (this._tyresAt !== null && now - this._tyresAt < TYRE_INTRO_MS));
            const worst = tyresOn ? Math.max(...tyres.wheels.map((w) => w.low)) : 0;
            const back = amountText(this._vehicle.reading('recovered'), 'kWh', shown.decimal);
            const backOn = !!this._shown && !!back && stageOf(this._vehicle.reading('gear')) === 'P';
            if (backOn) {
                const word = panelWords(shown.language)[2];
                if (back !== e.back) {
                    e.back = back;
                    e.number.set(back);
                }
                if (word !== e.said) {
                    e.said = word;
                    e.word.set(word);
                }
            }
            if (tyresOn) {
                const key = JSON.stringify([tyres, shown.decimal]);
                if (key !== e.key) {
                    e.key = key;
                    tyres.wheels.forEach((w, i) => {
                        e.tyres[i].set(tyreText(w, tyres.unit, shown.decimal));
                        e.tyres[i].color(w.low > 1 ? RED : w.low ? AMBER : WHITE);
                    });
                    this._cr.uniform(e.car, 'u_low', tyres.wheels.map((w) => w.low));
                    if (worst) this._cr.uniform(e.warn, 'u_red', [worst > 1 ? 1 : 0]);
                }
            }
            if (backOn !== e.backOn) {
                e.backOn = backOn;
                [e.number.ref, e.word.ref].forEach((ref) => this._cr.set(ref, { visible: backOn }));
            }
            if (tyresOn !== e.tyresOn) {
                e.tyresOn = tyresOn;
                e.tyres.map((t) => t.ref).concat(e.car).forEach((ref) => this._cr.set(ref, { visible: tyresOn }));
            }
            if (!!worst !== e.warnOn) {
                e.warnOn = !!worst;
                this._cr.set(e.warn, { visible: e.warnOn });
            }
        } catch (err) {
            /* never worth the readouts */
        }
    }

    /* The cruise control's set speed on the left: its icon, the speed
     * and km/h centred together, green or grey, shown while the readouts
     * are and the car gives it. Never throws. */
    _writeAcc() {
        const a = this._acc;
        if (!a) {
            return;
        }
        try {
            const s = accShown(this._vehicle.reading('acc'));
            const key = s ? s.speed + (s.on ? ' on' : ' standby') : '';
            if (key !== a.key) {
                a.key = key;
                if (s) {
                    this._cr.uniform(a.icon, 'u_on', [s.on ? 1 : 0]);
                    if (s.speed === null) {
                        /* the icon alone, centred */
                        this._cr.set(a.icon, { x: Math.round(ACC_X - ACC_ICON_W / 2) });
                    } else {
                        a.speed.set(s.speed);
                        a.speed.color(s.on ? ACC_ON : LABEL);
                        const sw = a.font.measure(s.speed, ACC_SPEED_H, 0).width;
                        const uw = a.font.measure('km/h', ACC_UNIT_H, 0).width;
                        const x = Math.round(ACC_X - (ACC_ICON_W + ACC_ICON_GAP + sw + ACC_UNIT_GAP + uw) / 2);
                        this._cr.set(a.icon, { x: x });
                        this._cr.set(a.speed.ref, { x: x + ACC_ICON_W + ACC_ICON_GAP });
                        this._cr.set(a.unit.ref, { x: Math.round(x + ACC_ICON_W + ACC_ICON_GAP + sw + ACC_UNIT_GAP) });
                    }
                }
            }
            const on = !!this._shown && !!s;
            const number = on && s.speed !== null;
            if (on !== a.shown || number !== a.number) {
                a.shown = on;
                a.number = number;
                this._cr.set(a.icon, { visible: on });
                [a.speed.ref, a.unit.ref].forEach((r) => this._cr.set(r, { visible: number }));
            }
        } catch (e) {
            /* never worth the readouts */
        }
    }

    /* the song's time now ({ pos, total }, seconds), or null */
    _progress() {
        const r = this._vehicle.reading('progress');
        return r && r.value && typeof r.value === 'object' ? r.value : null;
    }

    _writeBar(key, level) {
        if (this._levels[key] !== level) {
            this._levels[key] = level;
            this._cr.uniform(this._bars[key], 'u_level', [level]);
        }
    }

    _holdPowerBar(level) {
        if (this._powerAnim) {
            this._cr.stop(this._bars.power, this._powerAnim);
            this._powerAnim = 0;
            // stop restores the last static uniform, possibly an older level.
            delete this._levels.power;
        }
        this._writeBar('power', level);
    }

    /* A three-tap triangular filter on display samples only. A step
     * reaches 25%, 75%, then 100%. Never carry the old sign into a
     * reversal. Missing data and source changes start a new history. */
    _displayPower(reading, direct, now) {
        const raw = direct ? reading.value : powerKwExact(reading, null);
        const prev = this._powerHistory;
        const active = this._shown && this._cr.ready && this._cr.texts && raw !== null;
        const smooth = active && prev && prev.direct === direct && now >= prev.at &&
            now - prev.at <= 2.5 * FAST_TICK_MS;
        this._powerHistory = active ? { raw, older: smooth ? prev.raw : raw, at: now, direct } : null;
        let value = raw;
        if (smooth) {
            value = (prev.older + 2 * prev.raw + raw) / 4;
            if (value * raw < 0 || this._lastPowerKw * raw < 0) value = 0;
        }
        const kw = value === null ? null : Math.round(value * 10) / 10;
        const level = powerLevel(kw), from = this._levels.power;
        // The renderer interpolates the fill between ticks. Replacing
        // the same animation keeps one track even during rapid changes.
        if (smooth && from >= 0 && from !== level && !this._powerStatic && this._cr.animate) {
            const anim = this._cr.animate(this._bars.power, { anim: this._powerAnim, property: 'uniform',
                name: 'u_level', keys: [[0, from], [FAST_TICK_MS, level]] });
            if (anim) {
                this._powerAnim = anim;
                this._levels.power = level;
                return kw;
            }
        }
        this._holdPowerBar(level);
        return kw;
    }

    _writeItem(it, shown) {
        const t = this._texts[it.key];
        if (!t) return false;
        const text = it.text(this._vehicle, shown);
        const changed = this._labels[it.key] !== text;
        if (changed) {
            if (t.set(text) === false && it.key === 'speed') throw new Error('speed text rejected');
            this._labels[it.key] = text;
        }
        // The gear colour can change even when its label stays the same.
        const c = it.color ? it.color(this._vehicle, shown) : WHITE;
        if (this._colors[it.key] !== c) {
            this._colors[it.key] = c;
            t.color(c);
        }
        return changed;
    }

    _writeSpeed() {
        const v = this._vehicle, start = this._now();
        const speed = v.fresh('speed', SPEED_FRESH_MS) ? v.reading('speed') : null;
        if (!speed && this.live) this._say(false, 'no speed from the car');
        const stats = this._stats;
        const wall = stats ? (v.now ? v.now() : Date.now()) : 0;
        const shown = { speed, previousSpeed: this._lastSpeed };
        const changed = this._writeItem(SPEED_ITEM, shown);
        const visible = this._shown && this._cr.ready && this._cr.texts;
        this._lastSpeed = visible ? this._labels.speed : undefined;
        // The gear also comes from notifications. Keep it ahead of the
        // power read, and send it only when its letter or colour changes.
        this._writeItem(this._layout.gear, shown);
        this._writeAcc();
        const powerStart = this._now();
        if (stats) stats.speed.record(speed, wall, powerStart - start, changed);
        return { v, start, speed, stats, wall, shown, visible, powerStart };
    }

    _writePower(write, fastOnly) {
        const { v, start, stats, wall, shown, powerStart } = write;
        const battery = v.reading('powerKw');
        const direct = !!battery && Number.isFinite(battery.value);
        const power = direct ? battery : v.reading('power');
        shown.kw = this._displayPower(power, direct, powerStart);
        let written = false;
        if (!fastOnly || shown.kw !== this._lastPowerKw) {
            shown.language = this._language();
            shown.decimal = decimalMark(shown.language);
            written = this._writeItem(this._layout.power, shown);
            this._writeItem(this._layout.unit, shown);
        }
        this._writePeaks(shown.kw, powerStart);
        this._lastPowerKw = shown.kw;
        if (stats) stats.power.record(power, wall + powerStart - start, this._now() - powerStart, written);
    }

    /* A mark outside the arc at the most power driven and recuperated
     * lately: for PEAK_HOLD_MS, then fading. Never throws. */
    _writePeaks(kw, now) {
        try {
            const p = this._peaks || (this._peaks = { drive: null, regen: null, key: '' });
            const side = (was, x) => {
                if (x >= PEAK_MIN_KW && (!was || x >= was.kw || now < was.at)) return { kw: x, at: now };
                return was && now - was.at < PEAK_HOLD_MS + PEAK_FADE_MS ? was : null;
            };
            const lit = !!this._shown && kw !== null;
            p.drive = lit ? side(p.drive, kw) : null;
            p.regen = lit ? side(p.regen, -kw) : null;
            const mark = (x, sign) => (x ? [powerLevel(sign * x.kw),
                Math.round(Math.min(1, 1 - (now - x.at - PEAK_HOLD_MS) / PEAK_FADE_MS) * 10) / 10] : [0, 0]);
            const u = mark(p.drive, 1).concat(mark(p.regen, -1));
            const key = u.join(' ');
            if (key !== p.key) {
                p.key = key;
                this._cr.uniform(this._bars.power, 'u_peak', u);
            }
        } catch (e) {
            /* never worth the readouts */
        }
    }

    _finishWrite(write, renew = true) {
        const { visible, speed, start } = write;
        this._refreshAt = visible && speed ? start : null;
        // A completed instrument update is also a safe opportunity to renew
        // the native lease when CPU contention delays the pulse timer.
        if (renew && this.live && this._refreshAt !== null &&
            (this._heartbeatAt === null || this._now() - this._heartbeatAt >= HEARTBEAT_MS)) {
            this._heartbeat();
        }
    }

    _write(renew = true) {
        const write = this._writeSpeed();
        this._writePower(write, false);
        const { v, shown } = write;
        shown.clock = clockText(v.reading('clock'), v.now ? v.now() : Date.now(), shown.language);
        this._layout.slow.forEach((it) => this._writeItem(it, shown));
        if (this._bars.range) this._writeBar('range', rangeLevel(v.reading('battery')));
        const mode = modeText(v.reading('driveMode'));
        this._writeBandLabel(this._mode, mode, MODE_COLORS[mode]);
        this._writeBandLabel(this._weekday, shown.clock.weekday);
        this._writeOdo();
        this._writeEnergy(shown);
        this._writeSong();
        this._finishWrite(write, renew);
    }

    _draw() {
        const cr = this._makeRender();
        this._cr = cr;
        this._states = {};
        this._shown = null;
        this._colors = {};
        this._labels = {};
        cr.on('layer', (ref, state) => {
            if (this._cr === cr) this._states[ref] = state;
        });
        cr.on('disconnected', () => {
            if (this._cr !== cr) return;
            this.setPanelTest('off', 'renderer disconnected');
            if (this._cr !== cr) return;
            this._states = {};
            this._labels = {};
            this._lastSpeed = undefined;
            this._lastPowerKw = undefined;
            this._refreshAt = null;
            this._powerHistory = null;
            if (this._powerAnim) this._holdPowerBar(this._levels.power);
        });
        cr.on('refused', (op, ref) => {
            if (this._cr === cr && this._sceneTest) {
                this.setPanelTest('off', 'renderer refused ' + op);
                return;
            }
            if (this._cr === cr && op === 'animate' && ref === this._bars.power) {
                this._powerStatic = true;
                this._holdPowerBar(this._levels.power);
            }
        });
        this._fonts = { big: this._makeFont('BIG'), small: this._makeFont('SMALL') };
        const refs = { big: this._fonts.big.asset(cr, 'panel'), small: this._fonts.small.asset(cr, 'panel') };
        this._song = null;
        this._weekday = null;
        this._mode = null;
        this._odo = null;
        this._nerd = null;
        this._way = null;
        this._energy = null;
        this._peaks = null;
        this._acc = null;
        const layout = this._layout;
        const effect = (r, fs, z) => cr.effect(Object.assign({ target: 'panel', klass: 'overlay',
            visible: false, fs, z }, r));
        const mode = this._test;
        const stepped = layout.stepped;
        const chargeBar = mode === 'L' ? CARD_BAR : null;
        const fullBand = mode === 'P';
        const centre = fullBand || stepped || mode === 'O';
        const right = centre || mode === 'N';
        const left = right || mode === 'M';
        const limit = mode === 'I' ? 624 : 646;
        const sides = !stepped && !fullBand
            ? [sideEffect(false, limit), sideEffect(true, limit)] : layout.sides;
        const required = sides.map((b) => effect(b, b.fs, 0));
        if (this._sceneTest && mode !== 'L') cr.uniform(required[1], 'u_panelProbe', [2]);
        if (fullBand) {
            required.push(effect(BAND, BAND_FS, 0));
        } else {
            const black = (r) => required.push(effect(r, BLACK_FS, 0));
            if (stepped || mode === 'H' || BAND_TESTS.includes(mode)) SEPARATOR.forEach(black);
            if (left) black(LEFT_STRIP);
            if (right) black(RIGHT_STRIP);
            if (centre) black(stepped ? ODOMETER_STRIP : CENTRE_STRIP);
        }
        let range = null;
        if (chargeBar) range = effect(chargeBar, rangeBarFs(chargeBar.w, chargeBar.h), 1);
        else if (left) range = effect(CHARGE_ICON, BATTERY_FS, 1);
        this._bars = { range, power: required[1] };
        this._levels = {};
        this._lastPowerKw = undefined;
        this._lastSpeed = undefined;
        this._powerHistory = null;
        this._powerAnim = 0;
        this._powerStatic = false;
        if (range) required.push(range);
        this._texts = {};
        const items = layout.items.filter((it) => fullBand || it.rect.y + it.rect.h <= limit ||
            (left && it.rect.x + it.rect.w <= LEFT_STRIP.w) || (right && it.rect.x >= DATE.x) ||
            (mode === 'L' && (it.key === 'range' || it.key === 'battery')));
        items.forEach((it) => {
            let bounds = it.rect, align = it.align || 'center';
            if (mode === 'L' && (it.key === 'range' || it.key === 'battery')) {
                bounds = it.key === 'range' ? CARD_RANGE : CARD_CHARGE;
                align = 'center';
            }
            if (!fullBand && it.key === 'date') bounds = Object.assign({}, DATE, { x: RIGHT_STRIP.x });
            const c = it.color ? it.color(this._vehicle) : WHITE;
            this._colors[it.key] = c;
            this._texts[it.key] = this._makeText(cr, this._fonts[it.font], refs[it.font], Object.assign({ target: 'panel',
                klass: 'overlay', z: 1, align, maxGlyphs: it.maxGlyphs || 16, color: c, visible: false }, bounds));
        });
        this._required = required.concat(items.map((it) => this._texts[it.key] && this._texts[it.key].ref));
        this._drawSong(cr, refs, { right, centre, fullBand, stepped });
        if (stepped) this._drawEnergy(cr, refs);
        this._drawAcc(cr, refs.small);
        cr.connect();
        this._log.info('readouts: drawn on the panel');
    }

    /* The song's, the driving mode's and the odometer's layers, after
     * every readout's; none (and the readouts as they are) when the TEXT
     * font fails. refs: the fonts' assets. */
    _drawSong(cr, refs, { right, centre, fullBand, stepped }) {
        try {
            const font = this._fonts.text = this._makeFont('TEXT');
            const ref = refs.text = font.asset(cr, 'panel');
            const m = this._layout.song;
            const text = (y, color, h) => this._makeText(cr, font, ref, { target: 'panel', klass: 'overlay', z: 2,
                align: 'left', maxGlyphs: 64, color: color, visible: false, x: m.titleX, y: y, w: m.room, h: h });
            const note = this._makeText(cr, font, ref, { target: 'panel', klass: 'overlay', z: 2, align: 'center', maxGlyphs: 1,
                color: SONG_DIM, visible: false, x: m.x, y: m.y + (SONG_COVER - SONG_NOTE_H) / 2, w: SONG_COVER, h: SONG_NOTE_H });
            note.set(SONG_NOTE);
            let cover = null;
            try {
                cover = cr.image({ target: 'panel', klass: 'overlay', z: 2, x: m.x, y: m.y,
                    w: SONG_COVER, h: SONG_COVER, iw: SONG_COVER, ih: SONG_COVER, visible: false });
            } catch (e) {
                this._log.warn(`readouts: no cover: ${e && e.message}`);
            }
            this._song = { note: note, artist: text(m.artist, [1, 1, 1, 0.84], m.artistH), title: text(m.title, WHITE, m.h),
                cover: cover, coverVersion: 0,
                bar: cr.effect(Object.assign({ target: 'panel', klass: 'overlay', z: 2, fs: songBarFs(m.bar.w, m.bar.h),
                    visible: false }, m.bar)),
                times: !stepped ? [] : [[SONG_POS, 'left', ODO_COLOR], [SONG_TOTAL, 'right', LABEL]].map(([r, align, color]) =>
                    this._makeText(cr, font, ref, Object.assign({ target: 'panel', klass: 'overlay', z: 2, align, maxGlyphs: 10,
                        color, visible: false }, r))),
                timesShown: [],
                barKey: null, rowOn: false,
                key: null, shown: false, pic: false, noteOn: false };
            cr.uniform(this._song.bar, 'u_level', [0]);
            cr.uniform(this._song.bar, 'u_pos', [0]);
            if (!right) return;
            if (centre && !stepped) {
                this._mode = { text: this._makeText(cr, font, ref, Object.assign({ target: 'panel', klass: 'overlay', z: 1, align: 'right',
                    maxGlyphs: 10, color: WHITE, visible: false }, MODE)), shown: false, value: null };
            }
            if (stepped) {
                const over = { target: 'panel', klass: 'overlay', z: 1, visible: false, maxGlyphs: 16 };
                const text = (r, color, align) => this._makeText(cr, font, ref, Object.assign({ align: align || 'left', color }, over, r));
                this._way = { font: font, key: null, arrival: null,
                    trip: { number: this._makeText(cr, this._fonts.small, refs.small, Object.assign({ align: 'right', color: WHITE }, over, TRIP)),
                        word: text(TRIP_LABEL, LABEL), shown: false },
                    total: { number: text(TOTAL, ODO_COLOR), word: text(TOTAL, LABEL), shown: false },
                    goal: { number: this._makeText(cr, this._fonts.small, refs.small, Object.assign({ align: 'left', color: WHITE }, over, ARRIVAL)),
                        word: text(Object.assign({}, TOTAL, { y: ARRIVAL_WORD_Y, h: ARRIVAL_WORD_H }), LABEL), shown: false } };
            } else if (centre) {
                const label = this._makeText(cr, font, ref, { target: 'panel', klass: 'overlay', z: 1, align: 'left', maxGlyphs: 4,
                    color: LABEL, visible: false, x: ODO_MID - ODO_W / 2, y: ODO_LABEL_Y, w: 60, h: ODO_LABEL_H });
                label.set(ODO_LABEL);
                this._odo = { label: label, labelFont: font, numberFont: this._fonts.small,
                    number: this._makeText(cr, this._fonts.small, refs.small, { target: 'panel', klass: 'overlay', z: 1, align: 'left',
                        maxGlyphs: 16, color: ODO_COLOR, visible: false, x: ODO_MID - ODO_W / 2 + 60, y: BAND_TEXT_Y, w: ODO_W, h: BAND_TEXT_H }),
                    value: null, x: null, shown: false };
            }
            if (centre) {
                this._nerd = { text: this._makeText(cr, font, ref, { target: 'panel', klass: 'overlay', z: 1, align: stepped ? 'left' : 'center',
                    maxGlyphs: 32, color: ODO_COLOR, visible: false, x: stepped ? NERD_LEFT.x : ODO_MID - NERD_W / 2, y: stepped ? NERD_LEFT.y : NERD_Y, w: NERD_W, h: NERD_H }),
                    value: null, shown: false };
            }
            const day = fullBand ? WEEKDAY : Object.assign({}, WEEKDAY, { x: RIGHT_STRIP.x });
            this._weekday = { text: this._makeText(cr, font, ref, Object.assign({ target: 'panel', klass: 'overlay', z: 1,
                align: 'center', maxGlyphs: 16, color: LABEL, visible: false }, day)), value: null, shown: false };
        } catch (e) {
            this._song = null;
            this._weekday = null;
            this._mode = null;
            this._odo = null;
            this._nerd = null;
            this._way = null;
            this._log.warn(`readouts: no song: ${e && e.message}`);
        }
    }
    /* The recovered energy's and the tyres' layers; none (and the readouts
     * as they are) if one fails. refs: the fonts' assets. */
    _drawEnergy(cr, refs) {
        try {
            const over = { target: 'panel', klass: 'overlay', z: 1, visible: false };
            const small = (r, align, color) => this._makeText(cr, this._fonts.small, refs.small,
                Object.assign({ align, maxGlyphs: 10, color }, over, r));
            this._energy = {
                number: small(RECOVERED, 'right', REGEN),
                word: this._makeText(cr, this._fonts.text, refs.text,
                    Object.assign({ align: 'left', maxGlyphs: 16, color: LABEL }, over, RECOVERED_LABEL)),
                tyres: TYRES.map((r, i) => small(r, i % 2 ? 'left' : 'right', WHITE)),
                car: cr.effect(Object.assign({ fs: TYRE_CAR_FS }, over, TYRE_CAR)),
                warn: cr.effect(Object.assign({ fs: TYRE_WARN_FS }, over, TYRE_WARN)),
                back: null, said: null, key: null, backOn: false, tyresOn: false, warnOn: false
            };
            cr.uniform(this._energy.car, 'u_low', [0, 0, 0, 0]);
        } catch (e) {
            this._energy = null;
            this._log.warn(`readouts: no recovered energy or tyres: ${e && e.message}`);
        }
    }

    /* The cruise control's layers, after every other; none (and the
     * readouts as they are) if one fails. smallRef: the SMALL font's asset. */
    _drawAcc(cr, smallRef) {
        try {
            const font = this._fonts.small;
            const text = (x, y, w, h, color) => this._makeText(cr, font, smallRef, { target: 'panel', klass: 'overlay', z: 2,
                align: 'left', maxGlyphs: 4, color: color, visible: false, x: x, y: y, w: w, h: h });
            const icon = cr.effect({ target: 'panel', klass: 'overlay', z: 2, x: ACC_X, y: ACC_Y - 3, w: ACC_ICON_W, h: ACC_ICON_H,
                fs: ACC_ICON_FS, visible: false });
            cr.uniform(icon, 'u_on', [0]);
            const unit = text(ACC_X, ACC_Y + 16, ACC_UNIT_W, ACC_UNIT_H, LABEL);
            unit.set('km/h');
            this._acc = { icon: icon, font: font, speed: text(ACC_X, ACC_Y - 2, ACC_SPEED_W, ACC_SPEED_H, LABEL), unit: unit,
                key: null, shown: false, number: false };
        } catch (e) {
            this._acc = null;
            this._log.warn(`readouts: no cruise control: ${e && e.message}`);
        }
    }

    _undraw() {
        this.setPanelTest('off', 'layers removed');
        this._dropLayers();
    }

    _dropLayers() {
        if (!this._cr) {
            return;
        }
        try {
            this._cr.close();
        } catch (e) {
            /* its layers go with its connection */
        }
        this._cr = null;
        this._fonts = {};
        this._required = [];
        this._bars = {};
        this._levels = {};
        this._texts = {};
        this._song = null;
        this._weekday = null;
        this._mode = null;
        this._odo = null;
        this._nerd = null;
        this._way = null;
        this._energy = null;
        this._peaks = null;
        this._acc = null;
        this._colors = {};
        this._labels = {};
        this._states = {};
        this._shown = null;
    }

    _visible(on) {
        if (this._shown === on) {
            return;
        }
        this._shown = on;
        this._required.forEach((r) => { if (r) this._cr.set(r, { visible: on }); });
    }
}

module.exports = { panelWords, WORDS, arrivalCharge, amountText, tyreText, TYRES, TYRE_CAR, TYRE_WARN, turnNearM, TYRE_INTRO_MS, RECOVERED, RECOVERED_LABEL, TRIP, TRIP_LABEL, CONS, CONS_LABEL, ARRIVAL, TOTAL, TOTAL_WORD_GAP, BELT_X, NERD_LEFT, CHARGE_ICON,
    PEAK_HOLD_MS, PEAK_FADE_MS, nerdText, NERD_W, NERD_Y, NERD_H, songVisual, accShown, ACC_X, ACC_Y, ACC_ICON_W, ACC_ICON_H, ACC_ICON_FS, ACC_ON, MODE, MODE_COLORS, modeText, odometerText, ODO_MID, ODO_GAP, ODO_LABEL, ODO_LABEL_H, ODO_LABEL_Y,
    SONG_BAR, SONG_POS, SONG_TOTAL, songTime, SONG_RIGHT, songBarFs, songProgressLayout, SONG, SONG_COVER, SONG_COVER_R,
    SONG_TOP_Y, SONG_BOTTOM_Y, SONG_ONE_Y, SONG_TEXT_H, SONG_ARTIST_H, SONG_TITLE_X, SONG_ROOM, songLayout, songWidth,
    Dashboard, TICK_MS, SPEED_FRESH_MS, ITEMS, BEZEL, COVER_TEXT, SIDE_W, BAND, CONS_UNIT, rangeLevel, rangeBarFs,
    powerLevel, chargeColor, AMBER, RED, BIG_CHARS,
    speedText, gearText, temperatureText, rangeText, batteryText, clockText, powerText, powerRegen, powerKw, consumptionText, decimalMark,
    POWER_DRIVE_KW, POWER_REGEN_KW, stageOf, REGEN, LABEL };
