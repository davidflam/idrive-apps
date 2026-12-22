// SPDX-License-Identifier: GPL-3.0-or-later
'use strict';
/**
 * Virtual time for a test's process, by Node's own mock timers: Date,
 * setTimeout, setInterval and process.uptime() stand still until sleep() or
 * until() moves them on, a millisecond at a time. Between two milliseconds
 * the sockets of the process get their turns, so an answer from tools/fakes.js takes no time and
 * a busy machine moves no deadline. Another process keeps real time, but for
 * cluster-render's host_service --stdin-clock, moved along by follow().
 *
 * Required before the modules under test, as they may keep Date.now.
 */
const { mock } = require('node:test');

const realImmediate = setImmediate;
mock.timers.enable({ apis: ['setTimeout', 'setInterval', 'Date'], now: Date.now() });
/* The dashboard and the vehicle's readings count by it; Node mocks it not. */
const startedAt = Date.now(), uptime = process.uptime();
process.uptime = () => uptime + (Date.now() - startedAt) / 1000;

/* Turns of the event loop: a write, its read, the answer and its read, each
 * with its promises, and some to spare. */
const TURNS = 6;
async function settle() {
    for (let i = 0; i < TURNS; i++) await new Promise((resolve) => realImmediate(resolve));
}

let followed = null, ticked = null;
function follow(service) {
    followed = service;
    const gone = () => {
        if (followed === service) followed = null;
        if (ticked) ticked();
    };
    service.stdout.on('data', () => { if (ticked) ticked(); });
    service.once('exit', gone);
}

async function sleep(ms) {
    await settle();
    for (let i = 0; i < ms; i++) {
        mock.timers.tick(1);
        await settle();
        if (followed) {
            await new Promise((resolve) => {
                ticked = resolve;
                followed.stdin.write('tick 1\n');
            });
            ticked = null;
            await settle();
        }
    }
}

/* Resolves once check() holds, within ms of virtual time. */
async function until(what, check, ms) {
    for (let left = ms || 2000; !check(); left--) {
        if (left <= 0) throw new Error(`timed out waiting for ${what}`);
        await sleep(1);
    }
}

/* What promise comes to, time passing until it settles, within ms. */
async function passing(promise, ms) {
    let settled = false;
    const mark = () => { settled = true; };
    promise.then(mark, mark);
    await until('a promise to settle', () => settled, ms);
    return promise;
}

module.exports = { sleep, until, passing, follow };
