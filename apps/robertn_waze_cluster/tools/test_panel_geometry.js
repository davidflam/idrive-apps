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
const { BOXES, BAND, COVER } = require('../src/dashboard.js');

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

test('dashboard safe areas stay clear of the left and right instrument boxes', () => {
    for (const area of areas)
        for (const box of BOXES) assert(!overlaps(area, box), `${JSON.stringify(area)} overlaps ${JSON.stringify(box)}`);
});

test('dashboard safe corridor keeps measured margins from both instrument boxes', () => {
    assert.strictEqual(DASH.x - right(BOXES[0]), 20, 'left margin');
    assert.strictEqual(BOXES[1].x - right(DASH), 20, 'right margin');
    assert.strictEqual(DASH.y - BOXES[0].y, 28, 'top inset');
});

test('dashboard safe areas end above the bottom information band', () => {
    for (const area of areas) assert(!overlaps(area, BAND), JSON.stringify(area));
    assert.strictEqual(BAND.y - bottom(DASH), 16, 'dashboard corridor margin');
});

test('dashboard safe areas stay below and between the bezel and camera masks', () => {
    const bezel = COVER.slice(BOXES.length + 1);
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
