// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/**
 * The readouts over the map when it fills the whole cluster ("Map on the
 * whole cluster", the render's cluster_target = panel), drawn through
 * cluster-render (cluster_render_client.js, text and effect layers) on the
 * 1920x720 panel:
 *   - the speed, large, in a translucent rounded box on the left, km/h
 *     under it;
 *   - the gear, large, in the same box on the right, P R N D under it with
 *     the selector's position lit;
 *   - the electric power in kW, estimated from the eDRIVE needle
 *     (recuperating negative, in green), on an electric car or hybrid,
 *     small, at the stages' foot, centred under a bar as the eDrive app's
 *     upright on the box's right;
 *   - in a dark band at the bottom, on the left: the range and the
 *     battery's charge over a bar as the eDrive app's, this drive's average consumption
 *     (eDrive's power over the distance, else the board computer's, kWh
 *     per 100 km); on the right, together: the date and time and the
 *     outside temperature;
 *   - the song playing, as the head unit shows it (HmiMediaState), with
 *     the phone's title (vehicle_data.js), at the top left in a dark
 *     rounded box as wide as it: the album's cover (cover_art.js) or a
 *     note, then the artist, dimmer, above the title; each cut with "..."
 *     to fit; no box with no song. It never holds the map back.
 *
 * The map covers the gauges only while these readouts are on screen: the
 * render keeps it in the centre, the gauges around it, and fills the panel
 * only while the app sends {"cmd":"dash","live":"1"} at least every 1.5 s
 * (waze-on-cluster's control.h). That goes every TICK_MS, and only while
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

const TICK_MS = 500;
const SPEED_FRESH_MS = 3000;
const APP = 'robertn_waze_cluster';

/* The two fonts, Inter Display: the speed's and the gear's, large, of the
 * characters they show; everything else's (dash_font.js). */
const BIG = 120;
const BIG_CHARS = '0123456789-PRNDMS ';
const SMALL = 60;

/* The boxes, the band and where each readout goes on the 1920x720 panel. */
/* The iX3's cluster draws a black area of its own over the panel (about
 * x 1410-1605, y 320-440, seen on the car; it goes for a moment at each
 * change of gear), which nothing drawn here can cover. One black box is
 * built round it, black as it is, so they read as one: the speed and km/h
 * above it, the selector's stages (the one in use lit) and the power below
 * it. */
/* The readouts centred on the cluster's black area (CONTENT); the box
 * further right for the power's bar and the power above it, centred
 * between that area (to x 1605) and the box's edge; from y 124 for the
 * power, down to just under the stages */
const CONTENT = { x: 1388, w: 240 };
const BOX_R = 26;
const BOXES = [{ x: 1388, y: 124, w: 342, h: 396 }];
const BOX = BOXES[0];
const SPEED_Y = 160, UNIT_Y = 280, STAGE_Y = 452;
const BAND = { x: 0, y: 624, w: 1920, h: 96 };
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
/* the date and time ("31/12/26 23:59" at its widest) end this far left of
 * the temperature at its widest, and start clear of the cluster's P (about
 * x 1400-1425 on a photo of the car, 2026-12-11; 1445 at most) */
const CLOCK_END = 1710, CLOCK_W = 252;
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
 * scale (-50 to 100 kW, beyond clamped), upright on the box's right,
 * midway between the cluster's black area (to x 1605) and the box's edge:
 * a rounded bar 16 px wide from y 164 to 463, a white line across it at 0
 * (a third of the way up); filled from 0 up to the power driving (blue,
 * magenta near 100 kW) or down to it recuperating (green), darker at 0,
 * brighter at the power, with a glow; its track grey, faintly blue in its upper part.
 * The power in kW under it, small, centred on it, on the stages' foot (P R
 * N D B). */
const POWER_BAR_MIN = -50, POWER_BAR_MAX = 100;
const POWER_BAR_W = 16, POWER_BAR_TOP = 164, POWER_BAR_END = 463;
const POWER_BAR_MID = Math.round((1605 + 1388 + 342) / 2);
const STAGE_FOOT = footOf(452, 48);
const POWER_TEXT = { x: POWER_BAR_MID - 57, y: Math.round(STAGE_FOOT - 26 * 1.74 / 2), w: 114, h: 26 };
/* its layer 10 px wider each side (the 0 line, the glow), 8 px longer each end */
const POWER_BAR = { x: POWER_BAR_MID - POWER_BAR_W / 2 - 10, y: POWER_BAR_TOP - 8, w: POWER_BAR_W + 20, h: POWER_BAR_END - POWER_BAR_TOP + 16 };
/* The song's pill at the top left, at most SONG_MAX_W wide, its corners
 * rounded SONG_R: the album's cover (SONG_COVER square, SONG_COVER_IN in
 * from the pill's edges, as tall as both lines, its corners rounded
 * SONG_R - SONG_COVER_IN: round the pill's, never past them; cover_art.js)
 * or, with none, the note in its place; then two lines, the artist above,
 * dimmer, the title below, in the TEXT font (a line SONG_TEXT_H high, the
 * letters 30 px, its capitals from 9 to 31 px down, make_dash_font.py),
 * SONG_PAD after them; a song of one line (the radio's station) in the
 * middle. */
/* The iX3's cluster hides the panel's top left corner behind its bezel
 * (on a photo of the car, 2026-12-11: nothing seen above about y 210 at x
 * 0, y 97 at x 117, y 66 at x 280, y 0 at x 640; a box from x 128, y 112
 * still lost its top left corner, on a photo of 2026-12-11): the pill from
 * x 150, y 130, clear of it, and ending left of the turn card (from about
 * x 697). */
const SONG = { x: 150, y: 130, h: 84 };
const SONG_MAX_W = 528, SONG_PAD = 18, SONG_TEXT_H = 40, SONG_R = 18;
const SONG_COVER_IN = 8, SONG_COVER = SONG.h - 2 * SONG_COVER_IN, SONG_COVER_GAP = 14;
const SONG_NOTE = '\u266a';
/* the lines' tops: their capitals' middle at the pill's */
const SONG_TOP_Y = SONG.y + 5, SONG_BOTTOM_Y = SONG.y + 39, SONG_ONE_Y = SONG.y + 22;
const SONG_TITLE_X = SONG.x + SONG_COVER_IN + SONG_COVER + SONG_COVER_GAP;
const SONG_ROOM = SONG_MAX_W - (SONG_TITLE_X - SONG.x) - SONG_PAD;
const SONG_DIM = [1, 1, 1, 0.6];
/* With the song's time: the box SONG_TALL_H high, a row under the cover
 * and the lines: a bar as a video player's (played white, the rest dim,
 * a dot where it is) from the cover's left, then the time and the length
 * ("1:23 / 3:45", the TEXT font at SONG_TIME_H, dimmer) to SONG_PAD from
 * the box's right; the bar at least SONG_BAR_MIN long. */
const SONG_TALL_H = SONG.h + 26;
const SONG_TIME_H = 24, SONG_TIME_Y = SONG.y + 82, SONG_TIME_W = 220;
const SONG_BAR = { x: SONG.x + SONG_COVER_IN, y: SONG.y + 87, h: 14 };
const SONG_BAR_GAP = 14, SONG_BAR_MIN = 120;
/* B (the iX3's D with the most recuperation) after D, as on its selector */
const STAGES = ['P', 'R', 'N', 'D', 'B'];
const STAGE_W = 44;
const WHITE = [1, 1, 1, 1], DIM = [1, 1, 1, 0.3];
/* the power while it recuperates */
const REGEN = [0.42, 0.9, 0.58, 1];

/* A box of w x h: rounded, black as the cluster's own areas (above), a
 * faint light edge. */
const boxFs = (w, h) => 'precision mediump float;varying vec2 v_uv;' +
    `void main(){vec2 s=vec2(${w}.0,${h}.0);float r=${BOX_R}.0;vec2 p=v_uv*s;` +
    'vec2 q=abs(p-s*0.5)-(s*0.5-vec2(r));float d=length(max(q,0.0))+min(max(q.x,q.y),0.0)-r;' +
    'float inside=clamp(0.5-d,0.0,1.0);float edge=clamp(1.0-abs(d+1.5)/1.5,0.0,1.0);' +
    'gl_FragColor=vec4(vec3(edge),inside+edge*0.25);}';
/* The song's pill: a box u_level (0-1) of the layer's width from its left,
 * h high from its top, or the layer's whole height (tall) with u_tall 1,
 * its corners rounded r, black, 85 % opaque, a faint light edge; nothing
 * at 0. */
const songPillFs = (w, h, r, tall) => 'precision mediump float;varying vec2 v_uv;uniform float u_level;uniform float u_tall;' +
    `void main(){float hh=mix(${h}.0,${tall || h}.0,clamp(u_tall,0.0,1.0));vec2 s=vec2(max(u_level,0.0)*${w}.0,hh);` +
    `float r=${r}.0;vec2 p=v_uv*vec2(${w}.0,${tall || h}.0);` +
    'if(u_level<=0.0){gl_FragColor=vec4(0.0);return;}' +
    'vec2 q=abs(p-s*0.5)-(s*0.5-vec2(r));float d=length(max(q,0.0))+min(max(q.x,q.y),0.0)-r;' +
    'float inside=clamp(0.5-d,0.0,1.0);float edge=clamp(1.0-abs(d+1.0)/1.0,0.0,1.0);' +
    'gl_FragColor=vec4(vec3(edge),inside*0.85+edge*0.18);}';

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

/* The song's time row for a box laid out (songLayout) and the song's time
 * ({ pos, total }, seconds): { text, w (the box's width now), barLevel
 * (the bar's length over its layer's), pos (0-1), textRight (where the
 * text ends) }, or null with no time. The bar's room kept for the longest
 * time of the song, the text not moving it each second. */
function songProgressLayout(l, p) {
    if (!l || !p || !(p.total > 0)) {
        return null;
    }
    const scale = SONG_TIME_H / SONG_TEXT_H;
    const text = songTime(Math.min(p.pos, p.total)) + ' / ' + songTime(p.total);
    const keep = Math.ceil(songWidth(songTime(p.total) + ' / ' + songTime(p.total)) * scale) + 4;
    const w = Math.min(SONG_MAX_W, Math.max(l.w, SONG_COVER_IN + SONG_BAR_MIN + SONG_BAR_GAP + keep + SONG_PAD));
    const bar = w - SONG_COVER_IN - SONG_BAR_GAP - keep - SONG_PAD;
    return { text: text, w: w, barLevel: bar / SONG_MAX_W, pos: Math.min(1, Math.max(0, p.pos / p.total)), textRight: SONG.x + w - SONG_PAD };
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

/* The TEXT font's advances (make_dash_font.py), for fitting the song. */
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
/* text, cut with "..." to at most w wide */
function songFit(text, w) {
    if (songWidth(text) <= w) {
        return text;
    }
    let t = Array.from(text);
    while (t.length && songWidth(t.join('') + '\u2026') > w) {
        t.pop();
    }
    return t.join('').trimEnd() + '\u2026';
}
/* The song reading ("first\nsecond\nartist\ncover": the title and the
 * artist, or the head unit's two lines, the artist's first) laid out in
 * the pill: { top (the artist, or ''), bottom (the title), w (the pill's
 * width), song (its two names as they came), cover (its cover's file, or
 * '') }, each line cut with "..." to the room; a song of one line in
 * bottom alone; null with none. */
function songLayout(r) {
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
    top = songFit(top, SONG_ROOM);
    bottom = songFit(bottom, SONG_ROOM);
    return { top: top, bottom: bottom, w: Math.round(SONG_TITLE_X - SONG.x + Math.max(songWidth(top), songWidth(bottom)) + SONG_PAD),
        song: parts[0] + '\n' + (parts[1] || ''), cover: parts[3] || '' };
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
/* The power's bar in its layer (8 px in at each end, centred across): a
 * capsule; u from its foot, 0 a third of the way up (-50 to 100), u_level
 * the power's place (0-1), none below 0. */
const powerBarFs = (w, h) => 'precision mediump float;varying vec2 v_uv;uniform float u_level;' +
    'vec3 blue(float t){return mix(mix(vec3(0.16,0.38,0.95),vec3(0.33,0.66,1.0),smoothstep(0.0,0.55,t)),vec3(0.86,0.33,0.94),smoothstep(0.7,1.0,t));}' +
    /* the distance to a capsule round x = cx from y a to b (a < b), r wide */
    'float cap(vec2 p,float cx,float a,float b,float r){return length(vec2(p.x-cx,p.y-clamp(p.y,a,b)))-r;}' +
    `void main(){vec2 s=vec2(${w}.0,${h}.0);vec2 p=v_uv*s;float r=${POWER_BAR_W / 2}.0;float cx=s.x*0.5;` +
    'float top=8.0,bot=s.y-8.0;float L=bot-top;float u=bot-p.y;' +
    'float d=cap(p,cx,top+r,bot-r,r);float inside=clamp(0.5-d,0.0,1.0);' +
    'float z=L/3.0;float e=clamp(u_level,0.0,1.0)*L;bool on=u_level>=0.0;' +
    /* the track: grey, faintly blue in its upper part */
    'float hue=exp(-pow((u/L-0.62)/0.17,2.0));' +
    'vec3 track=mix(vec3(0.19),vec3(0.16,0.19,0.33),hue);' +
    /* the filled part, from 0 to the power: darker at 0, brighter at the power */
    'float lo=min(z,e),hi=max(z,e);' +
    'float filled=on?clamp(u-lo+0.5,0.0,1.0)*clamp(hi-u+0.5,0.0,1.0):0.0;' +
    'float t=clamp(abs(u-z)/max(abs(e-z),1.0),0.0,1.0);' +
    `vec3 fill=e<z?mix(vec3(0.08,0.21,0.14),vec3(0.33,0.88,0.50),t):blue(clamp((u-z)/(L-z),0.0,1.0))*(0.45+0.55*t);` +
    'vec3 tip=e<z?vec3(' + REGEN.slice(0, 3).map((v) => v.toFixed(2)).join(',') + '):blue(clamp((e-z)/(L-z),0.0,1.0));' +
    /* its glow round the filled part, outside the bar */
    'float gd=cap(p,cx,bot-hi,bot-lo,r);' +
    'float glow=on&&abs(e-z)>1.0?0.4*exp(-max(gd,0.0)/3.0)*(1.0-inside):0.0;' +
    'vec4 c=vec4(tip,glow);' +
    'c=mix(c,vec4(track,1.0),inside);c=mix(c,vec4(fill,1.0),filled*inside);' +
    /* the white line at 0, 34 px wide */
    'float zero=clamp(1.5-abs(u-z),0.0,1.0)*clamp(17.5-abs(p.x-cx),0.0,1.0);' +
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

/* What each readout shows. */
function speedText(r) {
    return r ? String(Math.round(r.value)) : '--';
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
function powerKw(r, kw) {
    if (kw && typeof kw.value === 'number' && isFinite(kw.value)) {
        return Math.round(kw.value);
    }
    if (!r || typeof r.value !== 'number' || !isFinite(r.value)) {
        return null;
    }
    return Math.round(r.value / 100 * (r.value < 0 ? POWER_REGEN_KW : POWER_DRIVE_KW));
}
function powerText(r, kw) {
    const k = powerKw(r, kw);
    return k === null ? ' ' : (k < 0 ? '-' : '') + Math.abs(k) + ' kW';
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

/* The date and time as the HMI's clock shows them, "dd/mm  hh:mm": now
 * (ms, UTC) moved by the clock reading's offset (minutes ahead of UTC,
 * vehicle_data.js clockOffsetOf); dashes while the car gives none. */
function clockText(r, now) {
    if (!r || typeof r.value !== 'number' || typeof now !== 'number' || !isFinite(now)) {
        return '--/--/-- --:--';
    }
    const d = new Date(now + r.value * 60000);
    const two = (n) => String(n).padStart(2, '0');
    return two(d.getUTCDate()) + '/' + two(d.getUTCMonth() + 1) + '/' + two(d.getUTCFullYear() % 100) + ' ' +
        two(d.getUTCHours()) + ':' + two(d.getUTCMinutes());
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
    { key: 'speed', font: 'big', rect: centred(CONTENT, SPEED_Y, BIG), text: (v) => speedText(v.reading('speed')) },
    { key: 'speedUnit', font: 'small', rect: centred(CONTENT, UNIT_Y, 36), text: () => 'km/h', color: () => DIM },
    { key: 'power', font: 'small', rect: POWER_TEXT, text: (v) => powerText(v.reading('power'), v.reading('powerKw')),
        color: (v) => (powerRegen(v.reading('power'), v.reading('powerKw')) ? REGEN : WHITE) }
].concat(STAGES.map((st, i) => ({
    key: 'stage' + st, font: 'small',
    rect: { x: CONTENT.x + (CONTENT.w - STAGES.length * STAGE_W) / 2 + i * STAGE_W, y: STAGE_Y, w: STAGE_W, h: 48 },
    text: () => st, color: (v) => (stageOf(v.reading('gear')) === st ? WHITE : DIM)
}))).concat([
    { key: 'battery', font: 'small', align: 'left', rect: { x: BATT_X, y: BAND_TEXT_Y, w: 112, h: BAND_TEXT_H }, text: (v) => batteryText(v.reading('battery')) },
    { key: 'range', font: 'small', align: 'left', rect: { x: BAND_IN, y: BAND_TEXT_Y, w: 140, h: BAND_TEXT_H }, text: (v) => rangeText(v.reading('range')) },
    /* left of the seat-belt light the iX3's cluster shows at the bottom (from about x 590) */
    { key: 'consumption', font: 'small', align: 'right', rect: { x: CONS_X, y: BAND_TEXT_Y, w: CONS_W, h: BAND_TEXT_H },
        text: (v, d) => consumptionText(v.reading('consumption'), d.decimal) },
    { key: 'consumptionUnit', font: 'small', align: 'left', rect: CONS_UNIT_RECT, text: () => CONS_UNIT },
    /* right of the cluster's own gear (P) at the bottom, about x 1360-1445 on the iX3, near the temperature */
    { key: 'clock', font: 'small', align: 'right', rect: { x: CLOCK_END - CLOCK_W, y: BAND_TEXT_Y, w: CLOCK_W, h: BAND_TEXT_H },
        text: (v) => clockText(v.reading('clock'), v.now ? v.now() : Date.now()) },
    { key: 'temperature', font: 'small', align: 'right', rect: { x: 1920 - BAND_IN - 124, y: BAND_TEXT_Y, w: 124, h: BAND_TEXT_H }, text: (v) => temperatureText(v.reading('temperature')) }
]);

class Dashboard {
    /* options: control (WazeClusterControl: renderStatus, holdRender,
     * sendDash), vehicle (VehicleData), makeRender (() => a
     * ClusterRender), makeFont ('BIG' | 'SMALL' => a Font), makeText ((cr,
     * font, fontRef, opts) => a Text), language (() => the HMI's
     * language, i18n.js language(), for the decimal mark), cover (a
     * CoverArt, cover_art.js), log, now, setInterval, clearInterval. */
    constructor(options) {
        const o = options || {};
        this._control = o.control;
        this._vehicle = o.vehicle;
        this._log = o.log || { info() {}, warn() {} };
        this._now = o.now || Date.now;
        this._setInterval = o.setInterval || setInterval;
        this._clearInterval = o.clearInterval || clearInterval;
        this._language = typeof o.language === 'function' ? o.language : () => 'en';
        this._cover = o.cover || new (require('./cover_art.js').CoverArt)({ size: SONG_COVER, radius: SONG_R - SONG_COVER_IN,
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
        this._cr = null;
        this._fonts = {};
        this._shapes = [];      /* the boxes', the band's and the range bar's layers */
        this._bars = {};        /* 'range' and 'power' -> their bar's layer */
        this._levels = {};      /* each bar's u_level as last set */
        this._texts = {};       /* item key -> its Text */
        this._mode = null;      /* the driving mode's layer: { text, shown, value } */
        this._song = null;      /* the song's layers: { pill, note, title, artist, cover }, its layout as last set, shown */
        this._colors = {};      /* item key -> its colour as last set */
        this._states = {};      /* layer ref -> its state, as cluster-render says */
        this._shown = null;     /* the layers asked visible */
        this.live = false;      /* the last word to the render */
        this._why = '';
    }

    start() {
        if (this._timer) {
            return;
        }
        this._control.holdRender(true);
        this._vehicle.start();
        this._timer = this._setInterval(() => this.tick(), TICK_MS);
        this.tick();
    }

    stop() {
        if (this._timer) {
            this._clearInterval(this._timer);
            this._timer = null;
        }
        this._say(false, 'the app stops');
        this._undraw();
        this._vehicle.stop();
        this._control.holdRender(false);
    }

    /* Each TICK_MS: the readouts drawn or not, written, and the render told. */
    tick() {
        let why = '';
        try {
            const rs = this._control.connectedRender() ? this._control.renderStatus : null;
            const panel = !!rs && rs.target === 'panel';
            if (typeof this._vehicle.poll === 'function') {
                this._vehicle.poll(panel);   /* eDrive asked for the charge while on the panel */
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
                this._write();
                why = !showing ? 'the map is not shown'
                    : !this._cr.ready ? 'cluster-render not connected'
                    : !this._cr.texts ? 'cluster-render draws no text'
                    : !this._allShown() ? 'the readouts are not on screen yet'
                    : !this._vehicle.fresh('speed', SPEED_FRESH_MS) ? 'no speed from the car'
                    : '';
            }
        } catch (err) {
            why = 'failed: ' + (err && err.message);
        }
        this._say(!why, why);
    }

    _say(live, why) {
        if (live || this.live) {
            try {
                this._control.sendDash(live);
            } catch (e) {
                /* the render's own timeout puts the gauges back */
            }
        }
        if (live !== this.live || why !== this._why) {
            this._log.info(live ? 'readouts: on screen; the map may fill the cluster'
                : `readouts: the map stays in the centre (${why})`);
        }
        this.live = live;
        this._why = why;
    }

    _refs() {
        return this._shapes.concat(ITEMS.map((it) => this._texts[it.key] && this._texts[it.key].ref));
    }

    _allShown() {
        return this._refs().every((r) => r && this._states[r] === 'shown');
    }

    /* The song's pill: its text and width from the reading now, shown
     * while the readouts are and there is a song. Never throws. */
    _writeSong() {
        const s = this._song;
        if (!s) {
            return;
        }
        try {
            const l = songLayout(this._vehicle.reading('song'));
            this._cover.want(l ? l.cover : null, l ? l.song : null);
            const art = l && s.cover ? this._cover.current() : null;
            if (art && art.version !== s.coverVersion && this._cr.pixels(s.cover, null, art.rgba)) {
                s.coverVersion = art.version;
            }
            const pic = !!art && art.version === s.coverVersion;
            const key = l ? l.top + '\n' + l.bottom : '';
            if (key !== s.key) {
                s.key = key;
                if (l) {
                    s.artist.set(l.top);
                    s.title.set(l.bottom);
                    this._cr.set(s.title.ref, { y: l.top ? SONG_BOTTOM_Y : SONG_ONE_Y });
                }
            }
            const g = s.bar && s.time ? songProgressLayout(l, l ? this._progress() : null) : null;
            const box = [l ? Math.min(1, (g ? g.w : l.w) / SONG_MAX_W) : 0, g ? 1 : 0].join(' ');
            if (box !== s.box) {
                s.box = box;
                this._cr.uniform(s.pill, 'u_level', [l ? Math.min(1, (g ? g.w : l.w) / SONG_MAX_W) : 0]);
                this._cr.uniform(s.pill, 'u_tall', [g ? 1 : 0]);
            }
            if (g) {
                const bar = Math.round(g.barLevel * 10000) / 10000 + ' ' + Math.round(g.pos * 1000) / 1000;
                if (bar !== s.barKey) {
                    s.barKey = bar;
                    this._cr.uniform(s.bar, 'u_level', [g.barLevel]);
                    this._cr.uniform(s.bar, 'u_pos', [g.pos]);
                }
                if (g.text !== s.timeText) {
                    s.timeText = g.text;
                    s.time.set(g.text);
                }
                if (g.textRight !== s.timeRight) {
                    s.timeRight = g.textRight;
                    this._cr.set(s.time.ref, { x: g.textRight - SONG_TIME_W });
                }
            }
            const on = !!this._shown && !!l;
            if (on !== s.shown) {
                s.shown = on;
                [s.pill, s.title.ref, s.artist.ref].forEach((r) => { if (r) this._cr.set(r, { visible: on }); });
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
            /* the song is never worth the readouts */
        }
    }

    /* The driving mode in the band: its name and colour, shown while the
     * readouts are and the car names one. Never throws. */
    _writeMode() {
        const m = this._mode;
        if (!m) {
            return;
        }
        try {
            const t = modeText(this._vehicle.reading('driveMode'));
            if (t !== m.value) {
                m.value = t;
                if (t) {
                    m.text.set(t);
                    m.text.color(MODE_COLORS[t]);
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

    /* the song's time now ({ pos, total }, seconds), or null */
    _progress() {
        const r = this._vehicle.reading('progress');
        return r && r.value && typeof r.value === 'object' ? r.value : null;
    }

    /* Each readout's text and colour from the readings now. */
    _write() {
        this._writeSong();
        this._writeMode();
        const levels = { range: rangeLevel(this._vehicle.reading('battery')),
            power: powerLevel(powerKw(this._vehicle.reading('power'), this._vehicle.reading('powerKw'))) };
        Object.keys(this._bars).forEach((k) => {
            if (this._levels[k] !== levels[k]) {
                this._levels[k] = levels[k];
                this._cr.uniform(this._bars[k], 'u_level', [levels[k]]);
            }
        });
        const shown = { decimal: decimalMark(this._language()) };
        ITEMS.forEach((it) => {
            const t = this._texts[it.key];
            if (!t) {
                return;
            }
            t.set(it.text(this._vehicle, shown));
            const c = it.color ? it.color(this._vehicle) : WHITE;
            if (this._colors[it.key] !== c) {
                this._colors[it.key] = c;
                t.color(c);
            }
        });
    }

    _draw() {
        const cr = this._makeRender();
        this._cr = cr;
        this._states = {};
        this._shown = null;
        this._colors = {};
        cr.on('layer', (ref, state) => { this._states[ref] = state; });
        cr.on('disconnected', () => { this._states = {}; });
        this._fonts = { big: this._makeFont('BIG'), small: this._makeFont('SMALL') };
        const refs = { big: this._fonts.big.asset(cr, 'panel'), small: this._fonts.small.asset(cr, 'panel') };
        this._song = null;
        this._mode = null;
        this._shapes = BOXES.map((b) => cr.effect({ target: 'panel', klass: 'overlay', x: b.x, y: b.y, w: b.w, h: b.h,
            fs: boxFs(b.w, b.h), visible: false })).concat([cr.effect({ target: 'panel', klass: 'overlay', x: BAND.x, y: BAND.y,
            w: BAND.w, h: BAND.h, fs: BAND_FS, visible: false })]);
        const bar = (r, fs) => cr.effect(Object.assign({ target: 'panel', klass: 'overlay', z: 1, fs: fs(r.w, r.h), visible: false }, r));
        this._bars = { range: bar(RANGE_BAR, rangeBarFs), power: bar(POWER_BAR, powerBarFs) };
        this._levels = {};
        this._shapes.push(this._bars.range, this._bars.power);
        this._texts = {};
        ITEMS.forEach((it) => {
            const c = it.color ? it.color(this._vehicle) : WHITE;
            this._colors[it.key] = c;
            this._texts[it.key] = this._makeText(cr, this._fonts[it.font], refs[it.font], Object.assign({ target: 'panel',
                klass: 'overlay', z: 1, align: it.align || 'center', maxGlyphs: it.maxGlyphs || 16, color: c, visible: false }, it.rect));
        });
        this._drawSong(cr);
        cr.connect();
        this._log.info('readouts: drawn on the panel');
    }

    /* The song's layers, after every readout's; none (and the readouts as
     * they are) when its font fails. */
    _drawSong(cr) {
        try {
            const font = this._makeFont('TEXT');
            const ref = font.asset(cr, 'panel');
            const text = (y, color) => this._makeText(cr, font, ref, { target: 'panel', klass: 'overlay', z: 2,
                align: 'left', maxGlyphs: 64, color: color, visible: false, x: SONG_TITLE_X, y: y, w: SONG_ROOM, h: SONG_TEXT_H });
            const pill = cr.effect({ target: 'panel', klass: 'overlay', z: 1, x: SONG.x, y: SONG.y, w: SONG_MAX_W, h: SONG_TALL_H,
                fs: songPillFs(SONG_MAX_W, SONG.h, SONG_R, SONG_TALL_H), visible: false });
            const note = this._makeText(cr, font, ref, { target: 'panel', klass: 'overlay', z: 2, align: 'center', maxGlyphs: 1,
                color: SONG_DIM, visible: false, x: SONG.x + SONG_COVER_IN, y: SONG_ONE_Y, w: SONG_COVER, h: SONG_TEXT_H });
            note.set(SONG_NOTE);
            let cover = null;
            try {
                cover = cr.image({ target: 'panel', klass: 'overlay', z: 2, x: SONG.x + SONG_COVER_IN, y: SONG.y + SONG_COVER_IN,
                    w: SONG_COVER, h: SONG_COVER, iw: SONG_COVER, ih: SONG_COVER, visible: false });
            } catch (e) {
                this._log.warn(`readouts: no cover: ${e && e.message}`);
            }
            this._song = { pill: pill, note: note, artist: text(SONG_TOP_Y, SONG_DIM), title: text(SONG_BOTTOM_Y, WHITE),
                cover: cover, coverVersion: 0,
                bar: cr.effect({ target: 'panel', klass: 'overlay', z: 2, x: SONG_BAR.x, y: SONG_BAR.y, w: SONG_MAX_W, h: SONG_BAR.h,
                    fs: songBarFs(SONG_MAX_W, SONG_BAR.h), visible: false }),
                time: this._makeText(cr, font, ref, { target: 'panel', klass: 'overlay', z: 2, align: 'right', maxGlyphs: 24,
                    color: SONG_DIM, visible: false, x: SONG.x, y: SONG_TIME_Y, w: SONG_TIME_W, h: SONG_TIME_H }),
                box: null, barKey: null, timeText: null, timeRight: null, rowOn: false,
                key: null, shown: false, pic: false, noteOn: false };
            this._mode = { text: this._makeText(cr, font, ref, Object.assign({ target: 'panel', klass: 'overlay', z: 1, align: 'right',
                maxGlyphs: 10, color: WHITE, visible: false }, MODE)), shown: false, value: null };
            cr.uniform(pill, 'u_level', [0]);
            cr.uniform(pill, 'u_tall', [0]);
            cr.uniform(this._song.bar, 'u_level', [0]);
            cr.uniform(this._song.bar, 'u_pos', [0]);
        } catch (e) {
            this._song = null;
            this._mode = null;
            this._log.warn(`readouts: no song: ${e && e.message}`);
        }
    }

    _undraw() {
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
        this._shapes = [];
        this._bars = {};
        this._levels = {};
        this._texts = {};
        this._song = null;
        this._mode = null;
        this._colors = {};
        this._states = {};
        this._shown = null;
    }

    _visible(on) {
        if (this._shown === on) {
            return;
        }
        this._shown = on;
        this._refs().forEach((r) => { if (r) this._cr.set(r, { visible: on }); });
    }
}

module.exports = { MODE, MODE_COLORS, modeText, SONG_TALL_H, SONG_TIME_H, SONG_TIME_Y, SONG_TIME_W, SONG_BAR, songBarFs, songTime, songProgressLayout, SONG, SONG_MAX_W, SONG_R, SONG_COVER, SONG_COVER_IN, SONG_TOP_Y, SONG_BOTTOM_Y, SONG_ONE_Y, SONG_TEXT_H, SONG_TITLE_X, SONG_ROOM, songLayout, songWidth, songPillFs, POWER_BAR_W, Dashboard, TICK_MS, SPEED_FRESH_MS, ITEMS, BOXES, BAND, RANGE_BAR, CONS_UNIT, rangeLevel, rangeBarFs, POWER_BAR, powerLevel, powerBarFs, BIG_CHARS, speedText, gearText, temperatureText,
    rangeText, batteryText, clockText, powerText, powerRegen, powerKw, consumptionText, decimalMark, POWER_DRIVE_KW, POWER_REGEN_KW, stageOf, REGEN };
