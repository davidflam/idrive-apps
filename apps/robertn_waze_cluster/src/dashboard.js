// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/**
 * The readouts over the map when it fills the whole cluster ("Map on the
 * whole cluster", the render's cluster_target = panel), drawn through
 * cluster-render (cluster_render_client.js, text and effect layers) on the
 * 1920x720 panel. The original layout is described here. The optional
 * themes in panelLayout share its data, visibility checks and timing.
 *   - in a black rounded box on the left: the speed, large, km/h under
 *     it, and, under a faint line, the song playing, as the head unit
 *     shows it (HmiMediaState), with the phone's title (vehicle_data.js):
 *     the album's cover (cover_art.js) or a note, then the artist, dimmer,
 *     above the title, each cut with "..." to fit, and the song's time
 *     under them (a bar as a video player's and "1:23 / 3:45"). It never
 *     holds the map back;
 *   - in a box as high on the right, round the cluster's own black area:
 *     the electric power in kW, estimated from the eDRIVE needle
 *     (recuperating negative, in green), on an electric car or hybrid,
 *     over a level bar as the eDrive app's (-50 to 100 kW), and P R N D B
 *     under the black area, the selector's position lit;
 *   - in a dark band at the bottom, on the left: the range and the
 *     battery's charge over a bar as the eDrive app's, this drive's average consumption
 *     (eDrive's power over the distance, else the board computer's, kWh
 *     per 100 km); in the middle, the odometer; left of the cluster's own
 *     gear, the driving mode; on the right, together: the date and time
 *     and the outside temperature.
 *
 * The map covers the gauges only while these readouts are on screen: the
 * render keeps it in the centre, the gauges around it, and fills the panel
 * only while the app sends {"cmd":"dash","live":"1"} at least every 1.5 s
 * (waze-on-cluster's control.h). That goes every HEARTBEAT_MS, and only while
 *   - the render's map is on the panel (status target "panel") and shown
 *     (state "showing"),
 *   - cluster-render has said each readout layer is shown, and
 *   - the speed came within SPEED_FRESH_MS.
 * Anything else, a crash of the app included, and the gauges are back
 * within 1.5 s. A reading with no value shows "--"; the speed missing for
 * longer keeps the map in the centre.
 */
'use strict';

const { interGlyphs } = require('./dash_font.js');
const { THEMES, IX3_MASK, sideEffect, sideMain } = require('./theme_effects.js');
const { DashboardStats } = require('./dashboard_stats.js');
const i18n = require('./i18n.js');

const TICK_MS = 500;
const FAST_TICK_MS = 100;
const HEARTBEAT_MS = 300;
const THEME_HANDOFF_MS = 1000;
const PANEL_TEST_MS = 60000;
// On the iX3 the native P moves back about 6 s after the map exits,
// beyond the renderer's 3 s linger. Start after a confirmed quiet interval.
const PANEL_RELEASE_MS = 8000;
const BAND_TESTS = ['L', 'M', 'N', 'O', 'P'];
const SCENE_TESTS = ['G', 'H', 'I', 'J', 'K', ...BAND_TESTS];
const SCENE_START_MS = PANEL_RELEASE_MS + 7000;
const TEST_CUT = 113;
// F reproduces M Track's default gear window. B extends it left to the
// end of the drive mode and up to the top of our band.
const GEAR_WINDOW = rect(1380, 660, 80, 60);
const { SPEED_FRESH_MS } = require('./vehicle_data.js');
const APP = 'robertn_waze_cluster';

/* The two fonts, Inter Display: the speed's and the gear's, large, of the
 * characters they show; everything else's (dash_font.js). */
const BIG = 120;
const BIG_CHARS = '0123456789-PRNDMS ';
const SMALL = 60;

/* The boxes, the band and where each readout goes on the 1920x720 panel. */
/* The iX3 covers IX3_MASK in Park. A brief gap during gear changes
 * was reported on the car, so keep a black backing even then. */
/* Two boxes as high, from y 124 to 520: the right one round the cluster's
 * black area (x 1388-1730), the left one as far in from the panel's left
 * (x 190-532), clear of the bezel's top left corner (above y 97 at x 117,
 * y 66 at x 280, on a photo of the car, 2026-12-11). The left box: the
 * speed and km/h; under them the cruise control's set speed (ACC_Y),
 * then the song. The right box:
 * the power and its bar above the black area, the stages under it. */
const BOX_R = 26;
const LEFT = { x: 190, y: 124, w: 342, h: 396 };
const RIGHT = { x: 1388, y: 124, w: 342, h: 396 };
const BOXES = [LEFT, RIGHT];
const SPEED_Y = 146, UNIT_Y = 262, STAGE_Y = 452;
/* the faint line over the song */
const SONG_LINE = { x: LEFT.x + 24, y: 400, w: LEFT.w - 48, h: 2 };
const BAND = { x: 0, y: 624, w: 1920, h: 96 };
const WIDE_GEAR_WINDOW = rect(1332, BAND.y, 128, BAND.h);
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
/* The band's texts: on the left, left of the cluster's seat-belt light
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
/* The date column starts 13 px after the cluster's own gear. Keep
 * the time on the same baseline as the temperature in every theme. */
const WEEKDAY = { x: 1458, y: 652, w: 146, h: 29 };
const DATE = { x: WEEKDAY.x, y: 682, w: WEEKDAY.w, h: 27 };
/* 00:00 needs 102.37 px in Inter Small. Keep the right edge at 1710. */
const CLOCK = { x: 1606, y: BAND_TEXT_Y, w: 104, h: 37 };
const TEMPERATURE = { x: 1920 - BAND_IN - 124, y: BAND_TEXT_Y, w: 124, h: BAND_TEXT_H };
/* the left texts' places, to x 584: the range (to "999 km"), the
 * battery's charge ("100 %"), the consumption's number right-aligned
 * ("99,9", "-9,9") and its unit, smaller, on the digits' foot, as km/h
 * under the speed */
const BATT_X = 217, CONS_X = 341, CONS_W = 80;
const CONS_UNIT = 'kWh/100km', CONS_UNIT_H = 28;
/* the digits' foot: centred in the line, CAP_SHARE (0.74) of it high
 * (tools/make_dash_font.py) */
const footOf = (y, h) => y + (h + 0.74 * h) / 2;
const CONS_UNIT_RECT = { x: CONS_X + CONS_W + 5, y: Math.round(footOf(BAND_TEXT_Y, BAND_TEXT_H) - (CONS_UNIT_H + 0.74 * CONS_UNIT_H) / 2),
    w: 156, h: CONS_UNIT_H };
/* The range's bar, as the eDrive app's (its "Range" page, the range above
 * its bar): under the range and the battery's charge, from the range's
 * start to the charge's widest end, 6 px under the digits' foot; filled
 * as far as the charge, blue to magenta, grey after it, a white mark at
 * its end. */
const RANGE_BAR = { x: BAND_IN, y: Math.round(footOf(BAND_TEXT_Y, BAND_TEXT_H)) + 6, w: BATT_X + 104 - BAND_IN, h: 7 };
/* The power's bar, as the eDrive app's "Live battery usage" and on its
 * scale (-50 to 100 kW, beyond clamped), level in the right box, 28 px in
 * from its sides, under the power: a rounded bar 18 px high, its middle at
 * y 238, a white mark across it at 0 (a third of the way along); filled
 * from 0 right to the power driving (blue, magenta near 100 kW) or left to
 * it recuperating (green), darker at 0, brighter at the power, with a
 * glow; its track grey, faintly blue in its right part. The scale's ends
 * and 0 under it, small and dim. The power in kW above it, centred. */
const POWER_BAR_MIN = -50, POWER_BAR_MAX = 100;
const POWER_BAR_H = 18, POWER_BAR_X0 = RIGHT.x + 28, POWER_BAR_X1 = RIGHT.x + RIGHT.w - 28, POWER_BAR_MID = 238;
const POWER_BAR_ZERO = Math.round(POWER_BAR_X0 + (POWER_BAR_X1 - POWER_BAR_X0) / 3);
const POWER_TEXT = { x: RIGHT.x, y: 154, w: RIGHT.w, h: 52 };
const POWER_SCALE_Y = 258, POWER_SCALE_H = 24;
/* its layer 12 px longer each end (the glow), 20 px each side of its middle (the 0 mark) */
const POWER_BAR = { x: POWER_BAR_X0 - 12, y: POWER_BAR_MID - 20, w: POWER_BAR_X1 - POWER_BAR_X0 + 24, h: 40 };
/* The song in the left box, under its line: the album's cover (SONG_COVER
 * square, its corners rounded SONG_COVER_R; cover_art.js) or, with none,
 * the note in its place, 20 px in from the box's left; then two lines, the
 * artist above, dimmer, the title below, in the TEXT font (SONG_TEXT_H
 * high, its capitals from 9/40 to 31/40 of it down, make_dash_font.py), to
 * 20 px from the box's right; a song of one line (the radio's station) in
 * the cover's middle. */
const SONG = { x: LEFT.x + 20, y: 414 };
const SONG_COVER = 64, SONG_COVER_R = 10, SONG_COVER_GAP = 12, SONG_TEXT_H = 25;
const SONG_NOTE = '\u266a', SONG_NOTE_H = 40;
const SONG_TOP_Y = SONG.y + 6, SONG_BOTTOM_Y = SONG.y + 31, SONG_ONE_Y = SONG.y + 19;
const SONG_TITLE_X = SONG.x + SONG_COVER + SONG_COVER_GAP;
const SONG_RIGHT = LEFT.x + LEFT.w - 20;
const SONG_ROOM = SONG_RIGHT - SONG_TITLE_X;
const SONG_DIM = [1, 1, 1, 0.6];
/* With the song's time: a row under the cover, a bar as a video player's
 * (played white, the rest dim, a dot where it is) from the cover's left,
 * then the time and the length ("1:23 / 3:45", the TEXT font at
 * SONG_TIME_H, dimmer) ending at the lines' right; the bar's layer 6 px
 * longer each end (its round ends, the dot). */
const SONG_TIME_H = 22, SONG_TIME_Y = 483, SONG_TIME_W = 220;
const SONG_BAR = { x: SONG.x - 6, y: 494 - 7, w: SONG_RIGHT - SONG.x + 12, h: 14 };
const SONG_BAR_GAP = 12;
/* The odometer in the band's middle: "ODO", small and dim, then the km
 * ("24.318 km"), the group centred on ODO_MID. */
const ODO_MID = 960, ODO_GAP = 10, ODO_LABEL = 'ODO', ODO_LABEL_H = 26, ODO_LABEL_Y = 676, ODO_W = 240;
const ODO_COLOR = [1, 1, 1, 0.85];
/* The cruise control's set speed in the left box, between km/h and the
 * song's line: its icon (a car under three lines, ACC_ICON_W x ACC_ICON_H),
 * then the speed ("110", ACC_SPEED_H) and km/h (ACC_UNIT_H, dim) on the
 * speed's foot, the group centred in the box; green while it regulates,
 * grey while it waits; nothing while it is off or what the car sends is
 * not known (vehicle_data.js reading('acc')). */
const ACC_Y = 330, ACC_ICON_W = 60, ACC_ICON_H = 54, ACC_ICON_GAP = 14, ACC_UNIT_GAP = 8;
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
const STAGE_W = 52;
const WHITE = [1, 1, 1, 1], DIM = [1, 1, 1, 0.3];
/* the stage in use lit in its colour: P red, R orange, D green, B blue; N white */
const STAGE_COLORS = { P: [1, 0.3, 0.27, 1], R: [1, 0.62, 0.2, 1], D: [0.42, 0.9, 0.58, 1], B: [0.33, 0.66, 1, 1] };
/* km/h, the power's scale, ODO */
const LABEL = [1, 1, 1, 0.55];
/* the power while it recuperates */
const REGEN = [0.42, 0.9, 0.58, 1];

/* A box of w x h: rounded, black as the cluster's own areas (above), a
 * faint light edge. */
const boxFs = ({ x, y, w, h }) => 'precision mediump float;varying vec2 v_uv;' +
    sideMain(x > 960, x, y, w, h) +
    `vec2 s=vec2(${w}.0,${h}.0);float r=${BOX_R}.0;vec2 p=v_uv*s;` +
    'vec2 q=abs(p-s*0.5)-(s*0.5-vec2(r));float d=length(max(q,0.0))+min(max(q.x,q.y),0.0)-r;' +
    'float inside=clamp(0.5-d,0.0,1.0);float edge=clamp(1.0-abs(d+1.5)/1.5,0.0,1.0);' +
    'gl_FragColor=vec4(vec3(edge),inside+edge*0.25);}';
/* A faint line: white, 12 %. */
const LINE_FS = 'precision mediump float;varying vec2 v_uv;void main(){gl_FragColor=vec4(1.0,1.0,1.0,0.12);}';

/* The song's time bar: u_level (0-1) of the layer's width long from its
 * left, u_pos (0-1) of it played: a line 4 px thick with round ends, white
 * where played, the rest 30 %, a dot 10 px across where it is; nothing
 * at 0. */
const songBarFs = (w, h) => 'precision mediump float;varying vec2 v_uv;uniform float u_level;uniform float u_pos;' +
    `void main(){if(u_level<=0.0){gl_FragColor=vec4(0.0);return;}vec2 p=v_uv*vec2(${w}.0,${h}.0);float cy=${(h / 2).toFixed(1)};` +
    `float a0=6.0;float a1=max(a0,u_level*${w}.0-6.0);float hx=mix(a0,a1,clamp(u_pos,0.0,1.0));` +
    'float d=length(p-vec2(clamp(p.x,a0,a1),cy))-2.0;float line=clamp(0.5-d,0.0,1.0)*(p.x<=hx?1.0:0.3);' +
    'float dot=clamp(0.5-(length(p-vec2(hx,cy))-5.0),0.0,1.0);gl_FragColor=vec4(1.0,1.0,1.0,max(line,dot));}';

/* seconds as "m:ss", "h:mm:ss" from an hour */
function songTime(sec) {
    const t = Math.max(0, Math.floor(sec)), h = Math.floor(t / 3600), m = Math.floor(t / 60) % 60, ss = t % 60;
    const two = (n) => (n < 10 ? '0' : '') + n;
    return h ? h + ':' + two(m) + ':' + two(ss) : m + ':' + two(ss);
}

/* The song's time row for a song laid out (songLayout) and the song's
 * time ({ pos, total }, seconds): { text, barLevel (the bar's length over
 * its layer's), pos (0-1) }, or null with no time. The bar's room kept for
 * the longest time of the song, the text not moving it each second. */
function songProgressLayout(l, p) {
    if (!l || !p || !(p.total > 0)) {
        return null;
    }
    const scale = SONG_TIME_H / SONG_TEXT_H_FONT;
    const text = songTime(Math.min(p.pos, p.total)) + ' / ' + songTime(p.total);
    const keep = Math.ceil(songWidth(songTime(p.total) + ' / ' + songTime(p.total)) * scale) + 2;
    const end = SONG_RIGHT - keep - SONG_BAR_GAP;
    return { text: text, barLevel: Math.round((end - SONG_BAR.x + 6) / SONG_BAR.w * 10000) / 10000,
        pos: Math.min(1, Math.max(0, p.pos / p.total)) };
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
 * the left box: { top (the artist, or ''), bottom (the title), song (its
 * two names as they came), cover (its cover's file, or '') }, each line
 * cut with "..." to the room; a song of one line in bottom alone; null
 * with none. */
function songLayout(r, layout = ORIGINAL_SONG) {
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
/* The power's bar in its layer (12 px in at each end, centred across): a
 * capsule; u from its left, 0 a third of the way along (-50 to 100),
 * u_level the power's place (0-1), none below 0. */
const powerBarFs = (w, h) => 'precision mediump float;varying vec2 v_uv;uniform float u_level;' +
    'vec3 blue(float t){return mix(mix(vec3(0.16,0.38,0.95),vec3(0.33,0.66,1.0),smoothstep(0.0,0.55,t)),vec3(0.86,0.33,0.94),smoothstep(0.7,1.0,t));}' +
    /* the distance to a capsule along y = cy from x a to b (a < b), r high */
    'float cap(vec2 p,float cy,float a,float b,float r){return length(vec2(p.x-clamp(p.x,a,b),p.y-cy))-r;}' +
    `void main(){vec2 s=vec2(${w}.0,${h}.0);vec2 p=v_uv*s;float r=${(POWER_BAR_H / 2).toFixed(1)};float cy=s.y*0.5;` +
    'float left=12.0,right=s.x-12.0;float L=right-left;float u=p.x-left;' +
    'float d=cap(p,cy,left+r,right-r,r);float inside=clamp(0.5-d,0.0,1.0);' +
    'float z=L/3.0;float e=clamp(u_level,0.0,1.0)*L;bool on=u_level>=0.0;' +
    /* the track: grey, faintly blue in its right part */
    'float hue=exp(-pow((u/L-0.62)/0.17,2.0));' +
    'vec3 track=mix(vec3(0.19),vec3(0.16,0.19,0.33),hue);' +
    /* the filled part, from 0 to the power: darker at 0, brighter at the power */
    'float lo=min(z,e),hi=max(z,e);' +
    'float filled=on?clamp(u-lo+0.5,0.0,1.0)*clamp(hi-u+0.5,0.0,1.0):0.0;' +
    'float t=clamp(abs(u-z)/max(abs(e-z),1.0),0.0,1.0);' +
    `vec3 fill=e<z?mix(vec3(0.08,0.21,0.14),vec3(0.33,0.88,0.50),t):blue(clamp((u-z)/(L-z),0.0,1.0))*(0.45+0.55*t);` +
    'vec3 tip=e<z?vec3(' + REGEN.slice(0, 3).map((v) => v.toFixed(2)).join(',') + '):blue(clamp((e-z)/(L-z),0.0,1.0));' +
    /* its glow round the filled part, outside the bar */
    'float gd=cap(p,cy,left+lo,left+hi,r);' +
    'float glow=on&&abs(e-z)>1.0?0.4*exp(-max(gd,0.0)/3.0)*(1.0-inside):0.0;' +
    'vec4 c=vec4(tip,glow);' +
    'c=mix(c,vec4(track,1.0),inside);c=mix(c,vec4(fill,1.0),filled*inside);' +
    /* the white mark at 0, 3 px wide, 30 px high */
    'float zero=clamp(2.0-abs(u-z),0.0,1.0)*clamp(15.5-abs(p.y-cy),0.0,1.0);' +
    'c=mix(c,vec4(1.0),zero);gl_FragColor=c;}';

/* Where the power's bar puts the power: 0-1 along it (0 kW a third of the
 * way), -1 with none. */
function powerLevel(k) {
    if (typeof k !== 'number' || !isFinite(k)) {
        return -1;
    }
    const c = Math.min(POWER_BAR_MAX, Math.max(POWER_BAR_MIN, k));
    return Math.round((c - POWER_BAR_MIN) / (POWER_BAR_MAX - POWER_BAR_MIN) * 1000) / 1000;
}

/* How far the range's bar is filled: the battery's charge, 0-1; -1 with
 * none. */
function rangeLevel(r) {
    return r && typeof r.value === 'number' && r.value >= 0 && r.value <= 100 ? Math.round(r.value) / 100 : -1;
}

/* The band: faint at its top, black from a third of the way down, as the
 * area the iX3's cluster draws right of its own gear at the bottom (about
 * x 1410-1450, y 668-702). */
const BAND_FS = 'precision mediump float;varying vec2 v_uv;' +
    'void main(){gl_FragColor=vec4(0.0,0.0,0.0,clamp(0.15+2.6*v_uv.y,0.0,1.0));}';

/* What of the panel the readouts hide whole while they show: the boxes'
 * insides clear of their round corners (BOX_R's arc is at most 8 px in
 * from a side at a 45 degree corner) and the band's rows from 4 px under
 * where its alpha (0.15 + 2.6 v) is 1, each edge in to a multiple of 4
 * (the map's blocks): at least 4 px of the readouts' black round each,
 * so the map's 4x4 blocks blending with their neighbours never show it. Sent with "dash" live 1, so waze-on-cluster sends the map
 * black and unchanging there, and nothing for it. */
const COVER_IN = 8;
const in4 = (v) => Math.ceil(v / 4) * 4, out4 = (v) => Math.floor(v / 4) * 4;
const coverOf = (x0, y0, x1, y1) => ({ x: in4(x0), y: in4(y0), w: out4(x1) - in4(x0), h: out4(y1) - in4(y0) });
/* And what the iX3 cluster's bezel hides at the top: its two upper corners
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
const COVER = BOXES.map((b) => coverOf(b.x + COVER_IN, b.y + COVER_IN, b.x + b.w - COVER_IN, b.y + b.h - COVER_IN))
    .concat([coverOf(BAND.x, BAND.y + BAND.h * (1 - 0.15) / 2.6 + 4, BAND.x + BAND.w, BAND.y + BAND.h)], BEZEL);
const coverText = (areas) => areas.map((r) => [r.x, r.y, r.w, r.h].join(',')).join(';');
const COVER_TEXT = coverText(COVER);
// Keep the left card, band and bezel optimizations in D. Removing the
// right background alone would still leave black pixels in the map feed.
const withoutRight = (sides) => coverText(sides.filter((r) => r.x < 960).concat(COVER.slice(BOXES.length)));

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
/* The electric power: the battery's own, in kW, as the eDrive app shares
 * it (vehicle_data.js reading('powerKw'), edrive_share.js), else estimated
 * from the cluster's eDRIVE needle (a share of the most, vehicle_data.js
 * powerOf) and the iX3's (G08) most: 210 kW driving (its motor's rating)
 * and 134 kW recuperating (as spec databases give it, not measured). "84 kW"
 * driving, "-40 kW" (green, powerRegen) recuperating; nothing without
 * either. r: the needle's reading; kw: eDrive's. */
const POWER_DRIVE_KW = 210;
const POWER_REGEN_KW = 134;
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
/* one decimal, with the decimal mark given ('.' or ','): "1,2 kW",
 * "-12,5 kW"; under 0.05 either way "0,0 kW" */
function powerTenths(r, kw) {
    const k = powerKwExact(r, kw);
    return k === null ? null : Math.round(k * 10) / 10;
}
function powerText(r, kw, mark) {
    return powerLabel(powerTenths(r, kw), mark);
}
function powerLabel(k, mark, unit = true) {
    return k === null ? ' ' : (k < 0 ? '-' : '') + Math.abs(k).toFixed(1).replace('.', mark === '.' ? '.' : ',') + (unit ? ' kW' : '');
}
function powerRegen(r, kw) {
    const k = powerTenths(r, kw);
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

/* Every text layer: its font, rect and alignment, and what it shows and in
 * what colour (each from the vehicle's readings). */
function centred(box, y, h) {
    return { x: box.x, y: y, w: box.w, h: h };
}
const ITEMS = [
    { key: 'speed', font: 'big', rect: centred(LEFT, SPEED_Y, BIG),
        text: (v, shown) => speedText(shown ? shown.speed : (v.fresh('speed', SPEED_FRESH_MS) ? v.reading('speed') : null),
            shown && shown.previousSpeed) },
    { key: 'speedUnit', font: 'small', rect: centred(LEFT, UNIT_Y, 36), text: () => 'km/h', color: () => LABEL },
    { key: 'power', font: 'small', rect: POWER_TEXT, text: (v, shown) => powerLabel(shown.kw, shown.decimal),
        color: (v, shown) => (shown ? shown.kw < 0 : powerRegen(v.reading('power'), v.reading('powerKw'))) ? REGEN : WHITE },
    /* the power's scale under its bar: its ends and 0 */
    { key: 'powerMin', font: 'small', align: 'left', rect: { x: POWER_BAR_X0 - 6, y: POWER_SCALE_Y, w: 60, h: POWER_SCALE_H },
        text: () => String(POWER_BAR_MIN), color: () => LABEL },
    { key: 'powerZero', font: 'small', rect: { x: POWER_BAR_ZERO - 20, y: POWER_SCALE_Y, w: 40, h: POWER_SCALE_H },
        text: () => '0', color: () => LABEL },
    { key: 'powerMax', font: 'small', align: 'right', rect: { x: POWER_BAR_X1 + 6 - 60, y: POWER_SCALE_Y, w: 60, h: POWER_SCALE_H },
        text: () => String(POWER_BAR_MAX), color: () => LABEL }
].concat(STAGES.map((st, i) => ({
    key: 'stage' + st, font: 'small',
    rect: { x: RIGHT.x + (RIGHT.w - STAGES.length * STAGE_W) / 2 + i * STAGE_W, y: STAGE_Y, w: STAGE_W, h: 48 },
    text: () => st, color: (v) => (stageOf(v.reading('gear')) === st ? STAGE_COLORS[st] || WHITE : DIM)
}))).concat([
    { key: 'battery', font: 'small', align: 'left', rect: { x: BATT_X, y: BAND_TEXT_Y, w: 112, h: BAND_TEXT_H }, text: (v) => batteryText(v.reading('battery')) },
    { key: 'range', font: 'small', align: 'left', rect: { x: BAND_IN, y: BAND_TEXT_Y, w: 140, h: BAND_TEXT_H }, text: (v) => rangeText(v.reading('range')) },
    /* left of the seat-belt light the iX3's cluster shows at the bottom (from about x 590) */
    { key: 'consumption', font: 'small', align: 'right', rect: { x: CONS_X, y: BAND_TEXT_Y, w: CONS_W, h: BAND_TEXT_H },
        text: (v, d) => consumptionText(v.reading('consumption'), d.decimal) },
    { key: 'consumptionUnit', font: 'small', align: 'left', rect: CONS_UNIT_RECT, text: () => CONS_UNIT },
    /* right of the cluster's own gear (P) at the bottom, about x 1360-1445 on the iX3, near the temperature */
    { key: 'date', font: 'small', rect: DATE, text: (v, shown) => shown.clock.date },
    { key: 'clock', font: 'small', align: 'right', rect: CLOCK, text: (v, shown) => shown.clock.time },
    { key: 'temperature', font: 'small', align: 'right', rect: TEMPERATURE, text: (v) => temperatureText(v.reading('temperature')) }
]);

const SPEED_ITEM = ITEMS.find((it) => it.key === 'speed');
const CHARGE_COLOR = [0.76, 0.88, 1, 1];

/* A theme changes geometry, never the source or freshness of a reading.
 * Keep the centre clear for the map and turn card. Only the stepped
 * layout and test L put live readings inside the iX3 mask. */
const ORIGINAL_SONG = { x: SONG.x, y: SONG.y, titleX: SONG_TITLE_X, room: SONG_ROOM,
    artist: SONG_TOP_Y, title: SONG_BOTTOM_Y, one: SONG_ONE_Y, h: SONG_TEXT_H, artistH: SONG_TEXT_H, bar: SONG_BAR };
function compactSong(x, y, w) {
    const gap = SONG_COVER + SONG_COVER_GAP;
    return { x, y, titleX: x + gap, room: w - gap, artist: y + 34, title: y, one: y + 16, h: 32, artistH: 26,
        bar: { x: x - 6, y: y + 70, w: w + 12, h: 14 } };
}
function boxLayer(b) {
    return Object.assign({ fs: boxFs(b) }, b);
}
function rect(x, y, w, h) { return { x, y, w, h }; }

const BATTERY_FS = 'precision mediump float;varying vec2 v_uv;uniform float u_level;' +
    'void main(){vec2 p=v_uv*vec2(54.0,28.0);vec2 q=abs(p-vec2(24.0,14.0));' +
    'float d=max(q.x-23.0,q.y-13.0);float outline=1.0-smoothstep(0.6,1.6,abs(d));' +
    'float tip=step(49.0,p.x)*step(q.y,6.0);float fill=step(d,-3.0)*step(p.x,4.0+40.0*u_level);' +
    'gl_FragColor=vec4(mix(vec3(0.78),vec3(0.3,0.78,1.0),fill),max(fill,max(tip,outline)));}';

// Segmented mode leaves the selector to the cluster. Use the freed
// space for range and charge, aligned to the gauge in each theme.
function panelLayout(theme, stepped = false) {
    const layout = instrumentLayout(theme, stepped);
    if (stepped) arrangeSegmented(layout);
    layout.power = layout.items.find((it) => it.key === 'power');
    layout.unit = layout.items.find((it) => it.key === 'powerUnit');
    layout.slow = layout.items.filter((it) => it.key !== 'speed' && it !== layout.power && it !== layout.unit);
    return layout;
}

function arrangeSegmented(layout) {
    const theme = layout.theme;
    const positions = {};
    if (theme === 'original') {
        positions.power = rect(1396, 148, 326, 64);
        positions.range = rect(1410, 329, 298, 54);
        positions.battery = rect(1410, 396, 298, 38);
        layout.lines.push(rect(1412, 305, 294, 2));
        layout.chargeBar = rect(1416, 457, 286, 10);
    } else if (theme === 'classic') {
        positions.speed = rect(256, 148, 268, 132);
        positions.speedUnit = rect(330, 277, 120, 36);
        layout.accX = 390;
        layout.song = compactSong(248, 415, 284);
        layout.lines = [rect(248, 393, 284, 2), rect(1388, 319, 284, 2)];
        positions.power = rect(1380, 166, 300, 60);
        layout.bar = rect(1380, 238, 300, 40);
        positions.powerZero = rect(1464, 277, 40, 24);
        positions.powerMax = rect(1608, 277, 60, 24);
        positions.range = rect(1392, 341, 276, 48);
        positions.battery = rect(1392, 399, 276, 36);
        layout.chargeBar = rect(1392, 463, 276, 8);
    } else if (theme === 'premium') {
        layout.song = compactSong(240, 420, 260);
        positions.power = rect(1426, 205, 234, 70);
        positions.range = rect(1413, 343, 260, 52);
        positions.battery = rect(1413, 402, 260, 36);
        layout.chargeBar = rect(1433, 464, 220, 9);
    } else {
        layout.song = compactSong(94, 502, 356);
        positions.power = rect(1475, 188, 290, 82);
        positions.powerUnit = rect(1580, 272, 80, 32);
        positions.range = rect(1490, 346, 260, 56);
        positions.battery = rect(1490, 413, 260, 40);
        layout.chargeBar = rect(1510, 476, 220, 8);
    }
    layout.items = layout.items.filter((it) => !it.key.startsWith('stage')).map((it) => {
        if (!positions[it.key]) return it;
        const item = Object.assign({}, it, { rect: positions[it.key] });
        if (it.key === 'range' || it.key === 'battery') item.align = 'center';
        if (it.key === 'battery') item.color = () => CHARGE_COLOR;
        return item;
    });
}

function instrumentLayout(theme, stepped) {
    if (theme === 'original') {
        return { theme, stepped, sides: BOXES.map(boxLayer), lines: [SONG_LINE],
            cover: stepped ? coverText(COVER.slice(0, BOXES.length).concat(BEZEL)) : COVER_TEXT,
            probeCover: withoutRight(COVER.slice(0, BOXES.length)),
            items: ITEMS, bar: POWER_BAR,
            song: ORIGINAL_SONG, accX: LEFT.x + LEFT.w / 2, accY: ACC_Y };
    }
    const classic = theme === 'classic', premium = theme === 'premium';
    const width = stepped ? 320 : 280;
    const sides = classic ? [550 - width, 1370].map((x) => boxLayer(rect(x, 132, width, 389)))
        : [false, true].map((right) => sideEffect(theme, right, stepped ? 646 : 660, stepped));
    // Skip map blocks only well inside opaque pixels. The minimal fades
    // need the map behind them, except where the cluster itself is black.
    const opaque = classic ? sides.map((b) => coverOf(b.x + 12, b.y + 12, b.x + b.w - 12, b.y + b.h - 12))
        : premium ? sides.map((b) => coverOf(b.x + 60, b.y + 75, b.x + 317, b.y + 355))
            : stepped ? [] : [coverOf(IX3_MASK.x, IX3_MASK.y, IX3_MASK.x + IX3_MASK.w, IX3_MASK.y + IX3_MASK.h)];
    const cover = coverText(opaque.concat(stepped ? BEZEL : COVER.slice(BOXES.length)));
    const positions = {
        speed: classic ? rect(276, 148, 268, 132) : premium ? rect(257, 195, 240, 119) : rect(102, 179, 356, 178),
        speedUnit: classic ? rect(350, 277, 120, 36) : premium ? rect(317, 314, 120, 32) : rect(220, 353, 120, 38),
        power: classic ? rect(1374, 174, 272, 53) : premium ? rect(1426, 206, 234, 68) : rect(1420, 189, 310, 80),
        battery: rect(148, 663, 102, 36), range: rect(256, 663, 128, 36),
        consumption: rect(382, 663, 76, 36), consumptionUnit: rect(466, 675, 118, 21),
        date: DATE, clock: CLOCK, temperature: TEMPERATURE
    };
    if (classic || premium) {
        positions.powerMin = classic ? rect(1392, 277, 60, 24) : rect(1422, 282, 55, 22);
        positions.powerMax = classic ? rect(1568, 277, 60, 24) : rect(1609, 282, 55, 22);
        if (classic) positions.powerZero = rect(1453, 277, 40, 24);
        STAGES.forEach((st, i) => {
            positions['stage' + st] = rect((classic ? 1510 : 1543) + (i - 2) * 48 - 24, classic ? 459 : 456, 48, 48);
        });
    }
    const items = ITEMS.filter((it) => positions[it.key]).map((it) => Object.assign({}, it, { rect: positions[it.key] }));
    if (!classic) {
        const power = items.find((it) => it.key === 'power');
        power.text = (v, shown) => powerLabel(shown.kw, shown.decimal, false);
        const unit = { key: 'powerUnit', font: 'small', rect: rect(premium ? 1503 : 1535, 277, 80, 30),
            text: (v, shown) => shown.kw === null ? ' ' : 'kW', color: () => LABEL };
        items.push(unit);
    }
    if (theme === 'minimal') {
        items.push({ key: 'stage', font: 'small', rect: rect(IX3_MASK.x + IX3_MASK.w + 36, IX3_MASK.y + (IX3_MASK.h - 68) / 2, 96, 68),
            text: (v) => stageOf(v.reading('gear')) || '-',
            color: (v) => STAGE_COLORS[stageOf(v.reading('gear'))] || WHITE });
    }
    return { theme, stepped, sides, cover, probeCover: withoutRight(opaque), items,
        lines: classic ? [rect(298, 393, 224, 2), rect(1398, 453, 224, 2)] : [],
        bar: classic ? rect(1386, 238, 248, 40) : null,
        song: classic ? compactSong(296, 417, 228) : premium ? compactSong(260, 426, 236) : compactSong(169, 516, 235),
        accX: classic ? 410 : premium ? 377 : 284, accY: classic ? 331 : premium ? 362 : 406 };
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
        this._layout = panelLayout('original');
        this._requestedStepped = false;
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
        this._transition = null;
        this._cr = null;
        this._fonts = {};
        this._required = [];    /* all layers required for full-screen permission */
        this._bars = {};        /* 'range' and 'power' -> their bar's layer */
        this._levels = {};      /* each bar's u_level as last set */
        this._texts = {};       /* item key -> its Text */
        this._weekday = null;
        this._mode = null;      /* the driving mode's layer: { text, shown, value } */
        this._song = null;      /* the song's layers: { note, title, artist, cover, bar, time }, its layout as last set, shown */
        this._acc = null;       /* the cruise control's layers: { icon, speed, unit, key, shown } */
        this._odo = null;       /* the odometer's layers: { label, number, value, x, shown } */
        this._nerd = null;      /* stats for nerds in its place: { text, value, shown } */
        this._colors = {};      /* item key -> its colour as last set */
        this._labels = {};
        this._states = {};      /* layer ref -> its state, as cluster-render says */
        this._shown = null;     /* the layers asked visible */
        this.live = false;      /* the last word to the render */
        this._why = '';
    }

    theme() { return this._layout.theme; }

    panelTest() { return this._test; }

    canPanelTest() {
        const cr = this._cr;
        return !!(!this._sceneTest && this.live && !this._transition && cr && cr.cuts && !cr.quarantine &&
            this._control.connectedRender() && !this._viewUnavailable(this, this._control.renderStatus) &&
            this._vehicle.parkedForPanelTest && this._vehicle.parkedForPanelTest());
    }

    preparingPanelTest() { return !!this._sceneTest && !this._sceneTest.shown; }

    // A–F modify the continuous band in place. The live battery and
    // range would obscure their patterns on the segmented layout.
    canLegacyPanelTest() { return !this._layout.stepped && this.canPanelTest(); }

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
        // G–P use the same reference geometry regardless of the saved band.
        if (this._layout.stepped) this._layout = panelLayout(this.theme());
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

    // A single, temporary cut-out belongs to this connection. The client
    // caches both cut-outs and uniforms for replay even when disconnected,
    // so clear both on every exit, including a lost renderer.
    setPanelTest(mode, reason) {
        if (SCENE_TESTS.includes(mode)) return mode === this._test ? mode : this._startSceneTest(mode);
        if (this._sceneTest) {
            this._stopSceneTest(reason);
            return 'off';
        }
        if (!['A', 'B', 'C', 'D', 'E', 'F'].includes(mode) || !this.canLegacyPanelTest()) mode = 'off';
        if (mode === this._test) return mode;
        const old = this._test;
        this._test = mode;
        this._testUntil = mode === 'off' ? 0 : this._now() + PANEL_TEST_MS;
        // Compare E -> F -> B -> C with only the lower opening changing.
        // A black background in B/C would conceal a successful result.
        const windowFor = (m) => m === 'C' ? BAND : m === 'B' ? WIDE_GEAR_WINDOW : m === 'F' ? GEAR_WINDOW : null;
        const probeFor = (m) => m === 'D' ? 1 : (m === 'off' || m === 'A' ? 0 : 2);
        const cr = this._cr;
        try {
            if (cr && windowFor(old) !== windowFor(mode)) cr.cutout('panel', windowFor(mode), TEST_CUT);
            if (cr && probeFor(old) !== probeFor(mode)) cr.uniform(this._required[1], 'u_panelProbe', [probeFor(mode)]);
        } catch (err) {
            // A partial write cannot be trusted. Closing the connection
            // also removes its cut-outs and discards cached test uniforms.
            this._test = 'off';
            this._undraw();
            this._say(false, 'panel test renderer failed');
            return 'off';
        }
        const cut = windowFor(mode);
        const note = `panel test: ${old} -> ${mode} theme=${this.theme()} probe=${probeFor(mode)} ` +
            `cut=${cut ? coverText([cut]) : 'none'} ${reason || 'selection'}`;
        this._log.info(note);
        this._sayNote(note);
        return mode;
    }

    _checkPanelTest() {
        if (this._test === 'off') return;
        if (this._now() >= this._testUntil) this.setPanelTest('off', 'timeout');
        else if (!this.canPanelTest()) this.setPanelTest('off', 'park or panel unavailable');
    }

    setTheme(value) {
        const theme = THEMES.includes(value) ? value : 'original';
        this._changeLayout(theme, this._layout.stepped);
        if (this._timer) this.tick();
    }

    _changeLayout(theme, stepped) {
        const matches = (layout) => layout.theme === theme && layout.stepped === stepped;
        if (matches(this._layout)) return;
        if (this._transition) {
            this._abortThemeChange();
            if (matches(this._layout)) return;
        }
        this.setPanelTest('off', 'layout change');
        const layout = panelLayout(theme, stepped);
        const rs = this._control.connectedRender && this._control.connectedRender() && this._control.renderStatus;
        if (this.live && this._cr && rs && rs.target === 'panel' && rs.state === 'showing') {
            // Build the new theme on a second connection. The current
            // instruments and their native lease stay intact until every
            // candidate layer is confirmed and its cover has been sent.
            const old = this._captureRender();
            this._layout = layout;
            this._transition = { old, started: this._now() };
            try {
                this._draw();
            } catch (err) {
                this._abortThemeChange(err && err.message || 'new renderer failed');
                return;
            }
            return;
        }
        this._undraw();
        this._layout = layout;
    }

    start() {
        if (this._timer) {
            return;
        }
        this._control.holdRender(true);
        if (this._vehicle.on) this._vehicle.on('parkLost', this._parkLost);
        this._vehicle.start();
        // Speed comes from notifications. Only every fifth tick handles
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
        this._checkPanelTest();
        const active = this._transition ? this._transition.old : null;
        const shown = active ? active._shown : this._shown;
        const cr = active ? active._cr : this._cr;
        if (!shown || !cr || !cr.ready || !cr.texts) {
            return;
        }
        try {
            const rs = this._control.connectedRender() && this._control.renderStatus;
            if (rs && rs.target === 'panel' && rs.state === 'showing') {
                // Speed is notification-backed and safety-relevant. Put it
                // on screen before a possibly delayed synchronous power read.
                const oldWrite = this._transition ? this._withOldRender(() => this._writeSpeed()) : null;
                let write;
                if (!oldWrite || (this._cr && this._cr.ready && this._cr.texts)) {
                    try {
                        write = oldWrite ? this._withoutStats(() => this._writeSpeed()) : this._writeSpeed();
                    } catch (err) {
                        if (!oldWrite) throw err;
                        this._abortThemeChange(err && err.message || 'candidate update failed');
                        return;
                    }
                }
                this._poll(true);
                if (oldWrite) this._writeOldPower(oldWrite);
                if (write) {
                    write.powerStart = this._now();
                    try {
                        const finish = () => { this._writePower(write, true); this._finishWrite(write, !oldWrite); };
                        if (oldWrite) this._withoutStats(finish); else finish();
                    } catch (err) {
                        if (!oldWrite) throw err;
                        this._abortThemeChange(err && err.message || 'candidate update failed');
                        return;
                    }
                }
                if (oldWrite && this.live && this._refreshAt !== null &&
                    (this._heartbeatAt === null || this._now() - this._heartbeatAt >= HEARTBEAT_MS)) this._heartbeat();
                this._finishThemeChange(rs);
            }
        } catch (err) {
            this._say(false, 'fast update failed: ' + (err && err.message));
        }
    }

    /* The full tick owns entry into full-screen mode. Any tick may revoke it. */
    tick() {
        if (this._sceneTest) return this._sceneTick(true);
        this._checkPanelTest();
        let why = '';
        try {
            const rs = this._control.connectedRender() ? this._control.renderStatus : null;
            const panel = !!rs && rs.target === 'panel';
            this._poll(false, panel, panel && rs.state === 'showing');
            if (panel) {
                // The first live heartbeat already carries the geometry.
                // Retry a refused change on reconnect or a new selection,
                // never on every refresh of the same profile.
                const stepped = (rs.panel_layout === 'full' || rs.panel_layout === 'stepped') &&
                    !!this._control.panelLayout && this._control.panelLayout() === 'stepped';
                if (!this._cr || stepped !== this._requestedStepped) {
                    this._requestedStepped = stepped;
                    this._changeLayout(this.theme(), stepped);
                }
            }
            if (panel && !this._cr) {
                this._draw();
            } else if (!panel && this._cr) {
                this._undraw();
            }
            if (!this._cr) {
                why = rs ? 'the map is not on the whole cluster' : 'no word from the render';
            } else {
                const showing = rs.state === 'showing';
                this._visible(showing);
                if (this._transition) {
                    this._withOldRender(() => this._write(false));
                    try {
                        this._withoutStats(() => this._write(false));
                    } catch (err) {
                        this._abortThemeChange(err && err.message || 'candidate update failed');
                    }
                    if (this.live && this._refreshAt !== null &&
                        (this._heartbeatAt === null || this._now() - this._heartbeatAt >= HEARTBEAT_MS)) this._heartbeat();
                } else {
                    this._write();
                }
                why = this._unavailable(rs);
            }
        } catch (err) {
            why = 'failed: ' + (err && err.message);
        }
        if (why || !this.live) this._say(!why, why);
    }

    _unavailable(rs) {
        if (this._transition && this._finishThemeChange(rs)) return '';
        return this._viewUnavailable(this._transition ? this._transition.old : this, rs);
    }

    _viewUnavailable(view, rs) {
        if (!rs || rs.target !== 'panel' || rs.state !== 'showing') return 'the map is not shown';
        const { _cr: cr, _shown: shown, _required: required, _states: states } = view;
        if (!shown) return 'the map is not shown';
        if (!cr || !cr.ready) return 'cluster-render not connected';
        if (!cr.texts) return 'cluster-render draws no text';
        if (!(required.length > 0 && required.every((r) => r && states[r] === 'shown'))) return 'the readouts are not on screen yet';
        if (!this._vehicle.fresh('speed', SPEED_FRESH_MS)) return 'no speed from the car';
        return '';
    }

    // A timer on the same event loop cannot hide a hung app. Renew only
    // after another successful instrument update, never from a cached live bit.
    _heartbeat() {
        if (!this.live) return;
        this._checkPanelTest();
        try {
            const why = this._unavailable(this._control.connectedRender() && this._control.renderStatus);
            if (why) return this._say(false, why);
            if (this._refreshAt !== null && this._now() - this._refreshAt <= TICK_MS) this._say(true, '');
        } catch (err) {
            this._say(false, 'heartbeat failed: ' + (err && err.message));
        }
    }

    _say(live, why, layout = this._transition ? this._transition.old._layout : this._layout) {
        this._refreshAt = null;
        if (!live) this.setPanelTest('off', 'dashboard released');
        if (!live) this._heartbeatAt = null;
        if (!live) this._stats = null;
        else if (!this._stats) this._stats = new DashboardStats(this._now());
        let sent = true;
        if (live || this.live) {
            try {
                const cover = this._test === 'D' ? layout.probeCover : layout.cover;
                const accepted = this._control.sendDash(live, live ? cover : '',
                    live ? this._stats.heartbeat(this._now()) : undefined, layout.theme, undefined,
                    layout.stepped ? 'stepped' : 'full');
                if (accepted === false) sent = false;
                else if (live) this._heartbeatAt = this._now();
            } catch (e) {
                sent = false;
                /* the render's own timeout puts the gauges back */
            }
        }
        if (!sent) this.setPanelTest('off', 'heartbeat failed');
        if (live !== this.live || why !== this._why) {
            this._log.info(live ? `readouts: on screen; panel layout ${layout.stepped ? 'stepped' : 'full'}`
                : `readouts: the map stays in the centre (${why})`);
        }
        this.live = live;
        this._why = why;
        return sent;
    }

    _captureRender() {
        const fields = ['_layout', '_cr', '_fonts', '_required', '_bars', '_levels', '_texts', '_weekday', '_mode', '_song',
            '_acc', '_odo', '_nerd', '_colors', '_labels', '_states', '_shown', '_lastPowerKw', '_lastSpeed', '_powerHistory',
            '_powerAnim', '_powerStatic'];
        const view = {};
        fields.forEach((key) => { view[key] = this[key]; });
        return view;
    }

    _withoutStats(fn) {
        const stats = this._stats;
        this._stats = null;
        try { return fn(); } finally { this._stats = stats; }
    }

    _restoreRender(view) {
        Object.keys(view).forEach((key) => { this[key] = view[key]; });
    }

    _abortThemeChange(why) {
        const transition = this._transition;
        if (!transition) return;
        const candidate = this._cr;
        this._transition = null;
        this._restoreRender(transition.old);
        try { if (candidate && candidate !== transition.old._cr) candidate.close(); } catch (e) { /* its layers go with its connection */ }
        if (why) this._log.warn(`readouts: theme change abandoned: ${why}`);
    }

    _finishThemeChange(rs) {
        const transition = this._transition;
        if (!transition) return false;
        if (this._now() - transition.started > THEME_HANDOFF_MS) {
            this._abortThemeChange('new layers were not confirmed');
            return false;
        }
        if (this._viewUnavailable(this, rs)) return false;
        // A successful socket write queues the new cover. A disconnected
        // control socket must leave the current instruments in place.
        if (!this._say(true, '', this._layout)) return false;
        this._transition = null;
        try { transition.old._cr.close(); } catch (e) { /* the candidate is already complete */ }
        this._log.info(`readouts: ${this._layout.theme} layout ${this._layout.stepped ? 'stepped' : 'full'}`);
        return true;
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
            const g = s.bar ? songProgressLayout(l, l ? this._progress() : null) : null;
            if (g) {
                if (!s.time) g.barLevel = 1;
                const bar = Math.round(g.barLevel * 10000) / 10000 + ' ' + Math.round(g.pos * 1000) / 1000;
                if (bar !== s.barKey) {
                    s.barKey = bar;
                    this._cr.uniform(s.bar, 'u_level', [g.barLevel]);
                    this._cr.uniform(s.bar, 'u_pos', [g.pos]);
                }
                if (s.time && g.text !== s.timeText) {
                    s.timeText = g.text;
                    s.time.set(g.text);
                }
            }
            const on = !!this._shown && !!l;
            if (on !== s.shown) {
                s.shown = on;
                [s.title.ref, s.artist.ref].forEach((r) => { if (r) this._cr.set(r, { visible: on }); });
            }
            const rowOn = on && !!g;
            if (rowOn !== s.rowOn) {
                s.rowOn = rowOn;
                [s.bar, s.time && s.time.ref].forEach((r) => { if (r) this._cr.set(r, { visible: rowOn }); });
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
        if (!o) {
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

    /* The cruise control's set speed in the left box: its icon, the speed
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
                        this._cr.set(a.icon, { x: Math.round(this._layout.accX - ACC_ICON_W / 2) });
                    } else {
                        a.speed.set(s.speed);
                        a.speed.color(s.on ? ACC_ON : LABEL);
                        const sw = a.font.measure(s.speed, ACC_SPEED_H, 0).width;
                        const uw = a.font.measure('km/h', ACC_UNIT_H, 0).width;
                        const x = Math.round(this._layout.accX - (ACC_ICON_W + ACC_ICON_GAP + sw + ACC_UNIT_GAP + uw) / 2);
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
        if (this._bars.speed) {
            this._writeBar('speed', speed ? Math.min(1, Math.max(0, Number(this._labels.speed) / 240)) : -1);
        }
        const visible = this._shown && this._cr.ready && this._cr.texts;
        this._lastSpeed = visible ? this._labels.speed : undefined;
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
            if (this._layout.unit) this._writeItem(this._layout.unit, shown);
        }
        this._lastPowerKw = shown.kw;
        if (stats) stats.power.record(power, wall + powerStart - start, this._now() - powerStart, written);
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
        this._writeSong();
        this._finishWrite(write, renew);
    }

    _writeOldPower(write) {
        this._withOldRender(() => {
            write.powerStart = this._now();
            this._writePower(write, true);
            this._finishWrite(write, false);
        });
    }

    _withOldRender(fn) {
        const transition = this._transition;
        const candidate = this._captureRender();
        this._restoreRender(transition.old);
        try {
            return fn();
        } finally {
            transition.old = this._captureRender();
            this._restoreRender(candidate);
        }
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
            else if (this._transition && this._transition.old._cr === cr) this._transition.old._states[ref] = state;
        });
        cr.on('disconnected', () => {
            if (this._transition && this._transition.old._cr === cr) {
                this._transition.old._states = {};
                return;
            }
            if (this._cr !== cr) return;
            this.setPanelTest('off', 'renderer disconnected');
            if (this._cr !== cr) return;
            if (this._transition) {
                this._abortThemeChange('new renderer disconnected');
                return;
            }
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
            if (this._cr === cr && (op === 'cutout' || (op === 'uniform' && ref === this._required[1]))) {
                this.setPanelTest('off', 'renderer refused ' + op);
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
        this._acc = null;
        const layout = this._layout;
        const effect = (r, fs, z) => cr.effect(Object.assign({ target: 'panel', klass: 'overlay',
            visible: false, fs, z }, r));
        const mode = this._test;
        const stepped = !this._sceneTest && layout.stepped;
        const chargeBar = stepped ? layout.chargeBar : mode === 'L' ? CARD_BAR : null;
        const fullBand = (!this._sceneTest && !stepped) || mode === 'P';
        const centre = fullBand || stepped || mode === 'O';
        const right = centre || mode === 'N';
        const left = right || mode === 'M';
        const limit = mode === 'I' ? 624 : 646;
        const sides = !stepped && !fullBand && layout.theme === 'minimal'
            ? [sideEffect('minimal', false, limit), sideEffect('minimal', true, limit)] : layout.sides;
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
        layout.lines.forEach((line) => required.push(effect(line, LINE_FS, 1)));
        let range = null;
        if (chargeBar) range = effect(chargeBar, rangeBarFs(chargeBar.w, chargeBar.h), 1);
        else if (left) range = layout.theme === 'original' ? effect(RANGE_BAR, rangeBarFs(RANGE_BAR.w, RANGE_BAR.h), 1)
            : effect(rect(82, 667, 54, 28), BATTERY_FS, 1);
        this._bars = {
            range,
            power: layout.bar ? effect(layout.bar, powerBarFs(layout.bar.w, layout.bar.h), 1) : required[1]
        };
        if (layout.theme === 'premium') this._bars.speed = required[0];
        this._levels = {};
        this._lastPowerKw = undefined;
        this._lastSpeed = undefined;
        this._powerHistory = null;
        this._powerAnim = 0;
        this._powerStatic = false;
        if (range) required.push(range);
        if (layout.bar) required.push(this._bars.power);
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
            if (stepped && (it.key === 'consumption' || it.key === 'consumptionUnit')) {
                // Centre the trip average on the left now that the two
                // battery readings have moved into the right card.
                bounds = Object.assign({}, it.rect, { x: it.key === 'consumption' ? 192 : 192 + CONS_W + 5 });
            }
            if (!fullBand && it.key === 'date') bounds = Object.assign({}, DATE, { x: RIGHT_STRIP.x });
            const c = it.color ? it.color(this._vehicle) : WHITE;
            this._colors[it.key] = c;
            this._texts[it.key] = this._makeText(cr, this._fonts[it.font], refs[it.font], Object.assign({ target: 'panel',
                klass: 'overlay', z: 1, align, maxGlyphs: it.maxGlyphs || 16, color: c, visible: false }, bounds));
        });
        this._required = required.concat(items.map((it) => this._texts[it.key] && this._texts[it.key].ref));
        this._drawSong(cr, refs.small, { right, centre, fullBand, stepped });
        this._drawAcc(cr, refs.small);
        cr.connect();
        this._log.info('readouts: drawn on the panel');
    }

    /* The song's, the driving mode's and the odometer's layers, after
     * every readout's; none (and the readouts as they are) when the TEXT
     * font fails. smallRef: the SMALL font's asset. */
    _drawSong(cr, smallRef, { right, centre, fullBand, stepped }) {
        try {
            const font = this._makeFont('TEXT');
            const ref = font.asset(cr, 'panel');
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
            this._song = { note: note, artist: text(m.artist, stepped ? [1, 1, 1, 0.8] : SONG_DIM, m.artistH), title: text(m.title, WHITE, m.h),
                cover: cover, coverVersion: 0,
                bar: cr.effect(Object.assign({ target: 'panel', klass: 'overlay', z: 2, fs: songBarFs(m.bar.w, m.bar.h),
                    visible: false }, m.bar)),
                time: m !== ORIGINAL_SONG ? null : this._makeText(cr, font, ref, { target: 'panel', klass: 'overlay', z: 2, align: 'right', maxGlyphs: 24,
                    color: SONG_DIM, visible: false, x: SONG_RIGHT - SONG_TIME_W, y: SONG_TIME_Y, w: SONG_TIME_W, h: SONG_TIME_H }),
                barKey: null, timeText: null, rowOn: false,
                key: null, shown: false, pic: false, noteOn: false };
            cr.uniform(this._song.bar, 'u_level', [0]);
            cr.uniform(this._song.bar, 'u_pos', [0]);
            if (!right) return;
            if (centre && !stepped) {
                this._mode = { text: this._makeText(cr, font, ref, Object.assign({ target: 'panel', klass: 'overlay', z: 1, align: 'right',
                    maxGlyphs: 10, color: WHITE, visible: false }, MODE)), shown: false, value: null };
            }
            if (centre) {
                const label = this._makeText(cr, font, ref, { target: 'panel', klass: 'overlay', z: 1, align: 'left', maxGlyphs: 4,
                    color: LABEL, visible: false, x: ODO_MID - ODO_W / 2, y: ODO_LABEL_Y, w: 60, h: ODO_LABEL_H });
                label.set(ODO_LABEL);
                this._odo = { label: label, labelFont: font, numberFont: this._fonts.small,
                    number: this._makeText(cr, this._fonts.small, smallRef, { target: 'panel', klass: 'overlay', z: 1, align: 'left',
                        maxGlyphs: 16, color: ODO_COLOR, visible: false, x: ODO_MID - ODO_W / 2 + 60, y: BAND_TEXT_Y, w: ODO_W, h: BAND_TEXT_H }),
                    value: null, x: null, shown: false };
                this._nerd = { text: this._makeText(cr, font, ref, { target: 'panel', klass: 'overlay', z: 1, align: 'center',
                    maxGlyphs: 32, color: ODO_COLOR, visible: false, x: ODO_MID - NERD_W / 2, y: NERD_Y, w: NERD_W, h: NERD_H }),
                    value: null, shown: false };
            }
            const day = fullBand ? WEEKDAY : Object.assign({}, WEEKDAY, { x: RIGHT_STRIP.x });
            this._weekday = { text: this._makeText(cr, font, ref, Object.assign({ target: 'panel', klass: 'overlay', z: 1,
                align: 'center', maxGlyphs: 16, color: SONG_DIM, visible: false }, day)), value: null, shown: false };
        } catch (e) {
            this._song = null;
            this._weekday = null;
            this._mode = null;
            this._odo = null;
            this._nerd = null;
            this._log.warn(`readouts: no song: ${e && e.message}`);
        }
    }
    /* The cruise control's layers, after every other; none (and the
     * readouts as they are) if one fails. smallRef: the SMALL font's asset. */
    _drawAcc(cr, smallRef) {
        try {
            const font = this._fonts.small;
            const text = (x, y, w, h, color) => this._makeText(cr, font, smallRef, { target: 'panel', klass: 'overlay', z: 2,
                align: 'left', maxGlyphs: 4, color: color, visible: false, x: x, y: y, w: w, h: h });
            const icon = cr.effect({ target: 'panel', klass: 'overlay', z: 2, x: LEFT.x, y: this._layout.accY - 3, w: ACC_ICON_W, h: ACC_ICON_H,
                fs: ACC_ICON_FS, visible: false });
            cr.uniform(icon, 'u_on', [0]);
            const unit = text(LEFT.x, this._layout.accY + 16, ACC_UNIT_W, ACC_UNIT_H, LABEL);
            unit.set('km/h');
            this._acc = { icon: icon, font: font, speed: text(LEFT.x, this._layout.accY - 2, ACC_SPEED_W, ACC_SPEED_H, LABEL), unit: unit,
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
        if (!this._cr && !this._transition) {
            return;
        }
        const old = this._transition && this._transition.old._cr;
        this._transition = null;
        try {
            if (this._cr) this._cr.close();
        } catch (e) {
            /* its layers go with its connection */
        }
        try {
            if (old && old !== this._cr) old.close();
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
        if (this._transition) {
            const old = this._transition.old;
            old._shown = on;
            old._required.forEach((r) => { if (r) old._cr.set(r, { visible: on }); });
        }
    }
}

module.exports = { nerdText, NERD_W, NERD_Y, NERD_H, songVisual, accShown, ACC_Y, ACC_ICON_W, ACC_ICON_H, ACC_ICON_FS, ACC_ON, MODE, MODE_COLORS, modeText, odometerText, ODO_MID, ODO_GAP, ODO_LABEL, ODO_LABEL_H, ODO_LABEL_Y,
    SONG_TIME_H, SONG_TIME_Y, SONG_TIME_W, SONG_BAR, SONG_RIGHT, songBarFs, songTime, songProgressLayout, SONG,
    SONG_COVER, SONG_COVER_R, SONG_TOP_Y, SONG_BOTTOM_Y, SONG_ONE_Y, SONG_TEXT_H, SONG_TITLE_X, SONG_ROOM, SONG_LINE, songLayout, songWidth,
    Dashboard, TICK_MS, SPEED_FRESH_MS, ITEMS, COVER, COVER_TEXT, BOXES, LEFT, RIGHT, BAND, RANGE_BAR, CONS_UNIT, rangeLevel, rangeBarFs,
    POWER_BAR, POWER_BAR_H, POWER_BAR_X0, POWER_BAR_X1, POWER_BAR_MID, POWER_BAR_ZERO, POWER_TEXT, powerLevel, powerBarFs, BIG_CHARS,
    speedText, gearText, temperatureText, rangeText, batteryText, clockText, powerText, powerRegen, powerKw, consumptionText, decimalMark,
    POWER_DRIVE_KW, POWER_REGEN_KW, stageOf, REGEN, LABEL, STAGE_W };
