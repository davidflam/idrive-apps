// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
'use strict';
/* A clock for patchd that a test moves (node --require, with an IPC
 * channel). Date, process.hrtime(), setTimeout and setInterval stand still
 * until the test sends {tick: ms}, a millisecond at a time; {step: ms} moves the wall clock alone, as
 * the head unit does when it sets its time. A tick stops early at a request
 * patchd makes of the capture service (WOC_CAPTURE_SOCK), so the test can let
 * it answer before time goes on: each message is answered with the requests
 * made so far and the milliseconds left. The programs patchd
 * starts, and their timeouts in child_process, keep real time.
 */
const { mock } = require('node:test');
const net = require('net');

const immediate = setImmediate;
const started = process.hrtime();
let elapsed = 0, step = 0, asked = 0;

mock.timers.enable({ apis: ['setTimeout', 'setInterval', 'Date'], now: Date.now() });
const now = Date.now;
Date.now = () => now.call(Date) + step;
process.hrtime = since => {
    const t = [started[0] + Math.floor(elapsed / 1000), started[1] + elapsed % 1000 * 1e6];
    if (t[1] >= 1e9) { t[0]++; t[1] -= 1e9; }
    if (!since) return t;
    const d = [t[0] - since[0], t[1] - since[1]];
    if (d[1] < 0) { d[0]--; d[1] += 1e9; }
    return d;
};

const connect = net.connect;
net.connect = function (...params) {
    if (params[0] === process.env.WOC_CAPTURE_SOCK) asked++;
    return connect.apply(this, params);
};

// What waits on the sockets is read, and what follows from it done.
async function settle() {
    for (let i = 0; i < 6; i++) await new Promise(resolve => immediate(resolve));
}

process.on('message', async m => {
    await settle();
    if (m.step !== undefined) step = m.step;
    const before = asked;
    let left = m.tick || 0;
    while (left > 0 && asked === before) {
        left--;
        elapsed++;
        mock.timers.tick(1);
        await settle();
    }
    process.send({ asked, left });
});
