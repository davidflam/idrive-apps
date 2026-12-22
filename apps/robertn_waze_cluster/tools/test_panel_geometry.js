// SPDX-License-Identifier: GPL-3.0-or-later
'use strict';
/* The full-panel CarPlay layouts keep navigation content clear of the iX3
 * readouts and, while our turn card is visible, clear of that card too.
 * Read the production constants so changing either side breaks this contract.
 *
 *   node tools/test_panel_geometry.js
 */
const assert = require('assert');
const fs = require('fs');
const path = require('path');
const { SIDE_W, BAND, BEZEL } = require('../src/dashboard.js');
const { sideEffect } = require('../src/theme_effects.js');

const ROOT = path.join(__dirname, '..', '..', '..');
const WOC = path.join(ROOT, 'native', 'waze-on-cluster');

function source(file) {
    return fs.readFileSync(path.join(WOC, file), 'utf8');
}

function number(text, name) {
    const match = new RegExp(`(?:#define\\s+${name}\\s+|\\b${name}\\s*=\\s*)(-?[0-9]+)`).exec(text);
    assert(match, `${name} is declared as a numeric production constant`);
    return Number(match[1]);
}

const panel = source('preload/panel_layout.h');
const cards = source('src/turn_card.h');
const feed = source('src/map_feed.cpp');
const PANEL = { x: 0, y: 0, w: 1920, h: 720 };
const layout = (prefix) => ({
    x: number(panel, `${prefix}_X`), y: number(panel, `${prefix}_Y`),
    w: number(panel, `${prefix}_W`), h: number(panel, `${prefix}_H`)
});
const DASH = layout('PANEL_DASH');
const CARD = layout('PANEL_CARD');
const BOTTOM = layout('PANEL_BOTTOM');
const PHONE = layout('PANEL_PHONE');
const areas = [DASH, CARD, BOTTOM, PHONE];

function right(r) { return r.x + r.w; }
function bottom(r) { return r.y + r.h; }
function overlaps(a, b) {
    return a.x < right(b) && right(a) > b.x && a.y < bottom(b) && bottom(a) > b.y;
}
function contains(outer, inner) {
    return inner.x >= outer.x && inner.y >= outer.y && right(inner) <= right(outer) && bottom(inner) <= bottom(outer);
}

const tests = [];
function test(name, fn) { tests.push({ name, fn }); }

test('each CarPlay safe area stays inside the 1920x720 panel', () => {
    for (const area of areas) assert(contains(PANEL, area), JSON.stringify(area));
});

test('dashboard safe areas stay between the two Minimalist fades', () => {
    const fades = [{ x: 0, y: 0, w: SIDE_W, h: 646 }, { x: PANEL.w - SIDE_W, y: 0, w: SIDE_W, h: 646 }];
    for (const area of areas)
        for (const fade of fades) assert(!overlaps(area, fade), `${JSON.stringify(area)} overlaps ${JSON.stringify(fade)}`);
});

test('dashboard safe corridor keeps two pixels from both Minimalist fades', () => {
    assert.strictEqual(DASH.x - SIDE_W, 2, 'left margin');
    assert.strictEqual(PANEL.w - SIDE_W - right(DASH), 2, 'right margin');
});

test('Minimalist contrast stays mirrored at the panel edges and out of the navigation corridor', () => {
    const left = sideEffect(false, 646, true);
    const rightFade = sideEffect(true, 646, true);
    assert.deepStrictEqual([left.x, left.w, rightFade.x, rightFade.w], [0, SIDE_W, PANEL.w - SIDE_W, SIDE_W]);
    assert.strictEqual(left.x + left.w, PANEL.w - rightFade.x, 'equal mirrored widths');
    for (const fade of [left, rightFade]) {
        assert.match(fade.fs, /float near=mix\(170\.0,56\.0,smoothstep\(60\.0,430\.0,p\.y\)\);/);
        assert.match(fade.fs, /float alpha=0\.93\*smoothstep\(0\.0,near,e\)\+0\.03\*smoothstep\(0\.0,400\.0,e\);/);
    }
});

test('the power arc asks for highp and never squares a pixel distance past a 16-bit float', () => {
    for (const stepped of [false, true]) {
        const { fs: shader } = sideEffect(true, stepped ? 646 : 660, stepped);
        assert(shader.startsWith('#ifdef GL_FRAGMENT_PRECISION_HIGH\nprecision highp float;\n#else\nprecision mediump float;\n#endif\n'));
        assert(shader.includes('length(g/268.0)') && !shader.includes('length(g)'));
    }
});

test('dashboard safe areas end above the bottom information band', () => {
    for (const area of areas) assert(!overlaps(area, BAND), JSON.stringify(area));
    assert.strictEqual(BAND.y - bottom(DASH), 16, 'dashboard corridor margin');
});

test('dashboard safe areas stay below and between the bezel and camera masks', () => {
    const bezel = BEZEL;
    assert(bezel.length > 0, 'dashboard exports its measured bezel masks');
    for (const area of areas)
        for (const mask of bezel) assert(!overlaps(area, mask), `${JSON.stringify(area)} overlaps ${JSON.stringify(mask)}`);
});

test('the upper card leaves 18 pixels above its CarPlay safe area', () => {
    const cardX = (PANEL.w - number(cards, 'kTurnCardLargeW')) / 2;
    const cardY = number(feed, 'kPanelCardMinY');
    const large = { x: cardX, y: cardY, w: number(cards, 'kTurnCardLargeW'), h: number(cards, 'kTurnCardLargeH') };
    assert(!overlaps(CARD, large), `safe ${JSON.stringify(CARD)} overlaps card ${JSON.stringify(large)}`);
    assert.strictEqual(CARD.y - bottom(large), 18, 'large-card margin');
});

test('the compact card fits between the route and the information band', () => {
    const w = number(cards, 'kTurnCardLargeW');
    const compact = { x: (PANEL.w - w) / 2, y: number(feed, 'kPanelCardBottomY'),
        w, h: number(cards, 'kTurnCardLargeCompactH') };
    assert(contains(DASH, compact));
    assert.strictEqual(compact.y - bottom(BOTTOM), 16, 'room below the phone arrow');
    assert.strictEqual(BAND.y - bottom(compact), 16, 'room above trip data');
    assert.strictEqual(BOTTOM.y, DASH.y, 'full map height available above the arrow');
    assert.strictEqual(BOTTOM.w, DASH.w);
});

test('card-aware and phone-card safe areas remain inside the dashboard-safe corridor', () => {
    assert(contains(DASH, CARD), `card ${JSON.stringify(CARD)} outside ${JSON.stringify(DASH)}`);
    assert(contains(DASH, BOTTOM));
    assert(contains(DASH, PHONE), `phone ${JSON.stringify(PHONE)} outside ${JSON.stringify(DASH)}`);
});

test('phone-card safe area has an eight-pixel inset from the dashboard-safe corridor', () => {
    assert.strictEqual(PHONE.x - DASH.x, 8, 'left inset');
    assert.strictEqual(right(DASH) - right(PHONE), 8, 'right inset');
    assert.strictEqual(PHONE.y - DASH.y, 8, 'top inset');
    assert.strictEqual(bottom(DASH) - bottom(PHONE), 0, 'same lower edge');
});

for (const item of tests) {
    item.fn();
    console.log(`ok   ${item.name}`);
}
console.log(`${tests.length}/${tests.length} passed`);
