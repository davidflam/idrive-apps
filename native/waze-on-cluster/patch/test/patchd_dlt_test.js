#!/usr/bin/env node
// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/* Proves patchd's dlt-receive health ("dlt" in the logs reply) against a fake
 * dlt-receive: a persistent connect failure (counted, bounded stderr, one log
 * line per streak), DLT data arriving (state, counters, the client's own
 * "~DLT~" lines kept apart from DLT data, routing into the rings), a run that
 * ends after data (per-run state reset), and a missing binary. The capture's
 * state is asked each second while a client is connected, or a capture opens
 * or is open, also through a failed status, and not otherwise. Runs the real
 * patchd.js on a temporary socket, on a clock this test moves
 * (patchd_clock.js), so a busy machine changes no delay. Every patchd it
 * starts is stopped when it exits, also on a failure or exception; it checks
 * that by running itself with an injected fault. The logs socket answers
 * logs and kombi-net (one collection at a time, logs answered meanwhile)
 * and nothing else.
 *
 *   node patchd_dlt_test.js
 */
'use strict';

require('./head_unit_env.js');   /* a HIGH head unit for every patcher and patchd this runs */

var fs = require('fs');
var net = require('net');
var path = require('path');
var tmp = require('./tmp.js');
var cp = require('child_process');

var PATCHD = path.join(__dirname, '..', 'patchd.js');
var RETRY_MS = 100;
var FAULT = process.env.PATCHD_DLT_TEST_FAULT;   /* early | late | uncaught: the cleanup check's run */

var fails = 0;
function ok(name, cond, detail) {
    process.stdout.write((cond ? 'ok   ' : 'FAIL ') + name + (detail !== undefined && !cond ? '  — ' + detail : '') + '\n');
    if (!cond) fails++;
}

/* However the test ends, every patchd it started is SIGKILLed and the folder
 * removed (tmp.js), which ends any fake dlt-receive a patchd left running. */
var dir = tmp.dir();

var AUDIO_FILE = path.join(dir, 'audio-lines');

/* A fake dlt-receive of a case's own. What a start does comes from its mode
 * file, set with set(m):
 *   refuse  its logger's connect error on stdout, 3 KB of stderr, exit 1
 *   stream  a "~DLT~" client line, then five DLT lines (a carplay marker, an
 *           AVB stream line, an unrelated one, Cinemo's glitch minute and an
 *           ALSA underrun); SIGTERMs itself on a mode change
 *   hold    nothing (connecting, or connected and silent); exit 3 on a change
 *   audio   the lines of AUDIO_FILE, then as hold
 * Any start exits once the mode is quit or the file is gone. */
function fakeDlt(name) {
    var MODE = path.join(dir, name + '-mode'), FAKE = path.join(dir, name + '-dlt-receive');
    fs.writeFileSync(FAKE, '#!' + process.execPath + '\n' + [
        "var fs = require('fs');",
        "var MODE = " + JSON.stringify(MODE) + ";",
        "function mode() { try { return fs.readFileSync(MODE, 'utf8'); } catch (e) { return 'quit'; } }",
        "var m = mode();",
        "if (m === 'refuse') {",
        "    process.stdout.write('[ 1234.567890]~DLT~  321~ERROR    ~dlt_client_connect: ERROR: failed to connect! Connection refused\\n');",
        "    process.stderr.write(new Array(3001).join('x') + '\\nconnect: Connection refused\\n');",
        "    process.exitCode = 1;",
        "} else if (m === 'stream' || m === 'hold' || m === 'audio') {",
        "    if (m === 'audio') process.stdout.write(fs.readFileSync(" + JSON.stringify(AUDIO_FILE) + ", 'utf8'));",
        "    if (m === 'stream') {",
        "        process.stdout.write('[ 1234.600000]~DLT~  321~INFO     ~dlt_client_connect: connected\\n');",
        "        process.stdout.write('2026/10/25 12:00:00.000000   1 000 ECU1 CPAA CPAA log info V 1 [Adding display: 2]\\n');",
        "        process.stdout.write('2026/10/25 12:00:00.000001   2 000 ECU1 AVBH AVBH log info V 1 [stream 0x301a9ee108e TalkerActive]\\n');",
        "        process.stdout.write('2026/10/25 12:00:00.000002   3 000 ECU1 SYS0 SYS0 log info V 1 [unrelated]\\n');",
        "        process.stdout.write('2026/10/25 12:00:01.000000   4 000 ECU1 ACP CCLG log warn V 1 [### 3 glitches in the last minute of 12 minute(s) (8% glitchy)]\\n');",
        "        process.stdout.write('2026/10/25 12:00:01.000001   5 000 ECU1 AAPD CILG log warn V 1 [[0x7f00] OnBufferMix() -> underrun]  \\n');",
        "    }",
        "    var until = Date.now() + 30000;",
        "    var t = setInterval(function () {",
        "        var now = mode();",
        "        if (now === m && Date.now() < until) return;",
        "        clearInterval(t);",
        "        if (m === 'stream' && now !== 'quit') process.kill(process.pid, 'SIGTERM');",
        "        else process.exitCode = 3;",
        "    }, 20);",
        "}",
    ].join('\n') + '\n');
    fs.chmodSync(FAKE, 0o755);
    return { path: FAKE, set: function (m) { fs.writeFileSync(MODE, m); } };
}

/* A journalctl that ends at once, so the journal followers stay quiet. */
var BIN = path.join(dir, 'bin');
fs.mkdirSync(BIN);
fs.writeFileSync(path.join(BIN, 'journalctl'), '#!/bin/sh\nexit 0\n');
fs.chmodSync(path.join(BIN, 'journalctl'), 0o755);

/* A /proc and /sys for projection.js (d/proc, d/sys): carplay, with a
 * connection to the phone through an up P2P interface while session(d,
 * true), none after session(d, false). */
function session(d, on) {
    function put(rel, text) { var f = path.join(d, rel); fs.mkdirSync(path.dirname(f), { recursive: true }); fs.writeFileSync(f, text); }
    var head = '  sl  local_address rem_address   st tx_queue rx_queue tr tm->when retrnsmt   uid  timeout inode\n';
    put('proc/100/comm', 'carplay\n');
    put('proc/100/status', 'Name:\tcarplay\nUid:\t13002\t13002\t13002\t13002\n');
    put('proc/net/route', 'Iface\tDestination\tGateway\tFlags\tRefCnt\tUse\tMetric\tMask\np2p-wfd0-0\t002BA8C0\t00000000\t0001\t0\t0\t0\t00FFFFFF\n');
    put('proc/net/tcp6', head);
    put('proc/net/tcp', head + (on ? '   0: 012BA8C0:1B58 022BA8C0:C350 01 00000000:00000000 00:00000000 00000000 13002 0 1 1\n' : ''));
    put('sys/class/net/p2p-wfd0-0/operstate', 'up\n');
    put('sys/class/net/p2p-wfd0-0/statistics/rx_bytes', '0\n');
    return { WOC_PROJECTION_PROC: path.join(d, 'proc'), WOC_PROJECTION_SYS: path.join(d, 'sys') };
}
var SESSION = session(path.join(dir, 'session'), true);

/* A patchd with a capture service of its own (fake), on a clock that stands
 * still until advance(). */
function startPatchd(name, dltReceive, extraEnv) {
    var capture = path.join(dir, name + '-capture.sock');
    var sock = path.join(dir, name, 'patch.sock');
    var env = Object.assign({}, process.env, {
        PATH: BIN + path.delimiter + process.env.PATH,
        WOC_PATCH_SOCK: sock,
        WOC_CARPLAY: path.join(dir, 'no-carplay'),
        WOC_DLT_RECEIVE: dltReceive,
        WOC_DLT_RETRY_MS: String(RETRY_MS),
        WOC_DLT_RETRY_MAX_MS: String(RETRY_MS),
        WOC_AUDIO_FOLLOW: '1',
        WOC_FOLLOW_MS: '100',
        WOC_SESSION_END_MS: '300',
        WOC_CAPTURE_SOCK: capture,
    }, SESSION, extraEnv || {});
    var fake = fakeCapture(capture);
    var child = cp.spawn(process.execPath, ['--disable-warning=ExperimentalWarning', '--require', require.resolve('./patchd_clock.js'), PATCHD],
        { env: env, stdio: ['ignore', 'ignore', 'inherit', 'ipc'] });
    child.on('error', function () {});
    if (FAULT) process.stdout.write('patchd pid ' + child.pid + '\n');
    return { sock: sock, child: child, fake: fake };
}

/* One message to patchd's clock; resolves to the milliseconds left of a tick
 * once the capture service has every request patchd made by then. */
async function clock(p, m) {
    var r = await new Promise(function (resolve, reject) {
        function gone() { reject(new Error('patchd ended')); }
        p.child.once('exit', gone);
        p.child.once('message', function (r) { p.child.removeListener('exit', gone); resolve(r); });
        p.child.send(m);
    });
    if (!await arrives(function () { return p.fake.taken >= r.asked; })) throw new Error('a request did not reach the capture service');
    return r.left;
}
/* ms pass for patchd. */
async function advance(p, ms) { while (ms > 0) ms = await clock(p, { tick: ms }); }

/* One {"cmd":"logs"} round trip; resolves to the reply, or null if patchd is
 * not listening yet. A line that is not JSON rejects. For it patchd also reads
 * the patches' state, in processes; rings() is the logs socket's reply,
 * without them, to look again and again. */
function rings(p) { return logs({ sock: path.join(path.dirname(p.sock), 'patch-logs.sock') }); }
function logs(p) {
    return new Promise(function (resolve, reject) {
        var c = net.connect(p.sock);
        var buf = '';
        var done = false;
        function end(err, v) {
            if (done) return;
            done = true;
            c.destroy();
            if (err) reject(err); else resolve(v);
        }
        c.setEncoding('utf8');
        c.on('connect', function () { c.write('{"cmd":"logs"}\n'); });
        c.on('data', function (d) {
            buf += d;
            var i;
            while ((i = buf.indexOf('\n')) >= 0) {
                var line = buf.slice(0, i);
                buf = buf.slice(i + 1);
                var m;
                try { m = JSON.parse(line); } catch (e) { end(e); return; }
                if (m.ev === 'logs') { end(null, m); return; }
            }
        });
        c.on('error', function () { end(null, null); });
        c.on('close', function () { end(null, null); });
    });
}

function sleep(ms) { return new Promise(function (r) { setTimeout(r, ms); }); }

/* One line to the logs socket: resolves to what came back before it closed. */
function logsSock(sock, line) {
    return new Promise(function (resolve) {
        var c = net.connect(sock), buf = '';
        c.setEncoding('utf8');
        c.on('connect', function () { c.write(line); });
        c.on('data', function (d) { buf += d; });
        c.on('error', function () {});
        c.on('close', function () { resolve(buf.split('\n').filter(Boolean).map(function (l) { return JSON.parse(l); })); });
        setTimeout(function () { c.destroy(); }, REAL_MS).unref();
    });
}

/* For what other processes do, in real time: only the bound of a failure. */
var REAL_MS = 30000;

/* fn() holds without any time passing for patchd. */
async function arrives(fn) {
    for (var end = Date.now() + REAL_MS; !fn() && Date.now() < end;) await sleep(1);
    return fn();
}

/* Time passes for patchd until fn() holds. */
async function until(p, fn) {
    for (var end = Date.now() + REAL_MS; !fn() && Date.now() < end;) { await advance(p, 10); await sleep(1); }
    return fn();
}

/* The logs reply once patchd listens. */
async function up(p) {
    var r = null;
    for (var end = Date.now() + REAL_MS; !(r = await rings(p)) && Date.now() < end;) await sleep(10);
    if (!r) throw new Error('patchd does not listen');
    return r;
}

/* Time passes for patchd until pred(logs reply) holds; resolves to the last
 * reply. */
async function waitFor(p, what, pred) {
    var r = await up(p);
    for (var end = Date.now() + REAL_MS; Date.now() < end;) {
        if (r && pred(r)) return logs(p);
        await advance(p, 10);
        await sleep(2);
        r = await rings(p);
    }
    ok('reached: ' + what, false, JSON.stringify(r && r.dlt));
    return r;
}

function count(lines, re) { return lines.filter(function (l) { return re.test(l); }).length; }

/* Runs this test with an injected fault. Resolves to its exit code (or signal),
 * its output, and whether its stdout and stderr closed within 5 s of its exit:
 * a patchd that outlives it holds that stderr open, and is then killed here by
 * the pid the run printed. */
function faultRun(fault) {
    return new Promise(function (resolve) {
        var env = Object.assign({}, process.env, { PATCHD_DLT_TEST_FAULT: fault });
        var c = cp.spawn(process.execPath, [__filename], { env: env, stdio: ['ignore', 'pipe', 'pipe'] });
        var out = '';
        var code = null;
        var closeTimer = null;
        var hangTimer = setTimeout(function () { c.kill('SIGKILL'); }, 30000);
        function collect(d) { out += d; }
        c.stdout.on('data', collect);
        c.stderr.on('data', collect);
        c.on('exit', function (exitCode, signal) {
            code = exitCode === null ? signal : exitCode;
            clearTimeout(hangTimer);
            closeTimer = setTimeout(function () {
                var re = /patchd pid (\d+)/g, m;
                while ((m = re.exec(out))) { try { process.kill(+m[1], 'SIGKILL'); } catch (e) {} }
                c.stdout.destroy();
                c.stderr.destroy();
                resolve({ code: code, out: out, closed: false });
            }, 5000);
        });
        c.on('close', function () {
            clearTimeout(closeTimer);
            resolve({ code: code, out: out, closed: true });
        });
    });
}

/* A fake capture service: answers each command with the state set, and
 * counts the status, follow and unfollow requests, and all it has taken; with
 * hold, the next status is answered at release(), with the state it had when
 * asked. */
function fakeCapture(sock) {
    var f = { state: 'closed', follow: 'off', followReply: 'open', sessions: {}, statuses: 0, follows: 0, unfollows: 0, fail: 0, failUnfollow: 0, taken: 0 };
    f.server = net.createServer(function (c) {
        var buf = '';
        c.on('error', function () {});
        c.on('data', function (d) {
            buf += d;
            if (buf.indexOf('\n') < 0) return;
            var cmd = JSON.parse(buf.slice(0, buf.indexOf('\n'))).cmd;
            f.taken++;
            if (cmd === 'status') f.statuses++;
            if (cmd === 'follow') { f.follows++; f.follow = f.followReply; f.sessions[JSON.parse(buf.slice(0, buf.indexOf('\n'))).session] = true; }
            if (cmd === 'unfollow') {
                f.unfollows++;
                if (f.failUnfollow > 0) { f.failUnfollow--; c.destroy(); return; }
                f.follow = 'off';
            }
            if (cmd === 'stop') f.state = 'closed';
            if (cmd === 'status' && f.fail > 0) { f.fail--; c.destroy(); return; }
            if (cmd === 'start') f.state = 'opening';
            var reply = JSON.stringify({ state: f.state, follow: f.follow, contexts: 'at INFO: ACP/CCLG',
                follow_error: f.follow === 'refused' ? 'Existing DLT listener active; capture refused' : null }) + '\n';
            if (cmd === 'status' && f.hold) {
                f.hold = false;
                f.release = function () { f.release = null; c.end(reply); };
                return;
            }
            c.end(reply);
        });
    });
    f.server.listen(sock);
    return f;
}

/* A client on patchd's socket; resolves once connected, keeps its events. */
function client(p) {
    return new Promise(function (resolve) {
        var c = net.connect(p.sock), events = [];
        c.setEncoding('utf8');
        c.on('data', function (d) { d.split('\n').filter(Boolean).forEach(function (l) { events.push(JSON.parse(l)); }); });
        c.on('connect', function () { resolve({ c: c, events: events }); });
        c.on('error', function () { resolve(null); });
    });
}

async function capturePolls() {
    var p = startPatchd('e', path.join(dir, 'no-such-dlt-receive')), fake = p.fake;
    await up(p);
    function tick() { return advance(p, 1000); }
    async function twice() { await tick(); await tick(); }
    await twice();
    ok('capture: asked for its follow while a session runs', fake.follows >= 2, fake.follows);
    ok('capture: its status asked at most once at start, then not while no client is connected and it is closed',
        fake.statuses <= 1, fake.statuses);
    var c = await client(p);
    fake.statuses = 0;
    await twice();
    ok('capture: asked each second while a client is connected', fake.statuses === 2, fake.statuses);
    await arrives(function () { return c.events.some(function (e) { return e.ev === 'capture'; }); });
    ok('capture: client told once while state is unchanged', c.events.filter(function (e) { return e.ev === 'capture'; }).length === 1,
        c.events.filter(function (e) { return e.ev === 'capture'; }).length);
    c.c.write('{"cmd":"capture-start"}\n');
    await arrives(function () { return c.events.filter(function (e) { return e.ev === 'capture'; }).length >= 2; });
    ok('capture: client told again when state changes', c.events.filter(function (e) { return e.ev === 'capture'; }).length === 2,
        c.events.filter(function (e) { return e.ev === 'capture'; }).length);
    c.c.destroy();
    fake.state = 'open';
    fake.statuses = 0;
    await twice();
    ok('capture: asked each second while it opens and is open, with no client', fake.statuses === 2, fake.statuses);
    fake.fail = 1;
    await tick();
    fake.statuses = 0;
    await twice();
    ok('capture: a status that fails while it is open keeps the asking going', fake.fail === 0 && fake.statuses === 2, fake.statuses);
    fake.state = 'closed';
    await tick();
    fake.statuses = 0;
    await twice();
    ok('capture: closed again, no longer asked', fake.statuses === 0, fake.statuses);
    c = await client(p);
    fake.hold = true;
    if (!await until(p, function () { return fake.release; })) throw Error('no pending status');
    c.c.write('{"cmd":"capture-start"}\n');
    ok('capture: start acknowledged before the held status', await arrives(function () {
        return c.events.some(function (e) { return e.ev === 'capture-reply' && e.capture.state === 'opening'; });
    }));
    c.c.destroy();
    fake.release();
    fake.state = 'open';
    fake.statuses = 0;
    await twice();
    ok('capture: a status asked before a start and answered after it does not stop the asking', fake.statuses === 2, fake.statuses);
    fake.state = 'closed';
    p.child.kill('SIGTERM');
}

/* The follow is off unless asked for: a session starts nothing. */
async function followOff() {
    var dlt = fakeDlt('off');
    dlt.set('stream');
    var p = startPatchd('o', dlt.path, { WOC_AUDIO_FOLLOW: '' }), fake = p.fake;
    await up(p);
    await advance(p, 2000);
    var r = await logs(p);
    ok('without WOC_AUDIO_FOLLOW a session starts no follow and no dlt-receive', r.dlt.runs === 0 && r.dlt.state === 'idle' && fake.follows === 0,
        JSON.stringify(r.dlt) + ' follows ' + fake.follows);
    dlt.set('quit');
    p.child.kill('SIGTERM');
}

/* dlt-receive and the follow only while a wireless session runs: none,
 * then one, a brief gap that keeps it, then none; an unfollow that fails is
 * sent again until the follow is off; dlt-receive never runs while the
 * follow is refused; a status from before a stop does not reopen the
 * window. */
async function sessionGates() {
    var d = path.join(dir, 'gate'), env = session(d, false), dlt = fakeDlt('g');
    dlt.set('hold');
    var p = startPatchd('g', dlt.path, Object.assign({ WOC_SESSION_END_MS: '800' }, env)), fake = p.fake;
    var r = await up(p);
    await advance(p, 600);
    r = await logs(p);
    ok('no session: no dlt-receive, no follow', r.dlt.runs === 0 && r.dlt.state === 'idle' && fake.follows === 0 && fake.unfollows === 0,
        JSON.stringify(r.dlt) + ' follows ' + fake.follows);
    session(d, true);
    r = await waitFor(p, 'a run in the session', function (r) { return r.dlt.runs === 1; });
    ok('a session: the follow asked for, dlt-receive started, the follow logged with its contexts', fake.follows >= 1 &&
        count(r.patchd, /DLT follow: open; Cinemo contexts at INFO: ACP\/CCLG/) === 1, r.patchd.join('\n'));
    session(d, false);
    await advance(p, 300);
    session(d, true);
    await advance(p, 700);
    ok('a gap shorter than the session\'s end keeps the follow', fake.unfollows === 0, fake.unfollows);
    fake.failUnfollow = 2;
    session(d, false);
    await advance(p, 400);
    dlt.set('quit');
    await until(p, function () { return fake.follow === 'off'; });
    var runs = (await waitFor(p, 'the last run ended', function (r) { return r.dlt.state === 'idle'; })).dlt.runs;
    await advance(p, 900);
    r = await logs(p);
    ok('the session ends: the unfollow sent again until the follow is off, then no more; dlt-receive not started again',
        fake.unfollows === 3 && r.dlt.runs === runs && r.dlt.state === 'idle' && count(r.patchd, /DLT follow: off/) === 1,
        r.dlt.runs + ' runs, then ' + runs + '; unfollows ' + fake.unfollows + '\n' + r.patchd.join('\n'));
    fake.followReply = 'refused';
    dlt.set('hold');
    session(d, true);
    await until(p, function () { return fake.follow === 'refused'; });
    await advance(p, 600);
    r = await logs(p);
    ok('a session after one ended is asked for under a key of its own', Object.keys(fake.sessions).length === 2, JSON.stringify(fake.sessions));
    ok('a refused follow: no dlt-receive, its reason logged once', r.dlt.runs === runs && !r.dlt.run &&
        count(r.patchd, /DLT follow: refused \(Existing DLT listener active; capture refused\)/) === 1, r.patchd.join('\n'));
    session(d, false);
    await until(p, function () { return fake.follow === 'off'; });
    fake.state = 'open';
    fake.hold = true;
    var c = await client(p);
    if (!await until(p, function () { return fake.release; })) throw Error('no pending status');
    c.c.write('{"cmd":"capture-stop"}\n');
    await arrives(function () { return fake.state === 'closed'; });
    fake.release();
    await advance(p, 300);
    r = await logs(p);
    ok('a status from before a stop does not start dlt-receive', r.dlt.runs === runs, JSON.stringify(r.dlt));
    c.c.destroy();
    p.child.kill('SIGTERM');
}

/* A step back of the wall clock (the head unit sets it at boot) does not keep
 * an ended session's follow; a status from before an unfollow does not bring
 * the follow back. */
async function followRaces() {
    var d = path.join(dir, 'race'), env = session(d, true);
    var dlt = fakeDlt('r');
    dlt.set('hold');
    var p = startPatchd('r', dlt.path, Object.assign({ WOC_SESSION_END_MS: '800' }, env)), fake = p.fake;
    await up(p);
    await until(p, function () { return fake.follow === 'open'; });
    await clock(p, { step: -3600000 });
    session(d, false);
    await advance(p, 2000);
    ok('a step back of the wall clock: the ended session\'s follow still ends', fake.unfollows === 1, fake.unfollows);
    await clock(p, { step: 0 });
    session(d, true);
    await until(p, function () { return fake.follow === 'open'; });
    var c = await client(p);
    await advance(p, 300);
    fake.hold = true;
    if (!await until(p, function () { return fake.release; })) throw Error('no pending status');
    session(d, false);
    await until(p, function () { return fake.unfollows >= 2; });
    fake.release();
    await advance(p, 1200);
    ok('a status from before the unfollow does not bring the follow back', fake.unfollows === 2, fake.unfollows);
    c.c.destroy();
    p.child.kill('SIGTERM');
}

/* One dlt-receive through its states: failing, receiving, ended, failing
 * again, audio lines; the logs socket while it receives. The fault runs
 * stop in here. */
async function lifecycle() {
    var dlt = fakeDlt('a');
    /* kombi-net's tools: stand-ins, stroke running until it is let go */
    var STROKE = path.join(dir, 'stroke');
    fs.writeFileSync(path.join(BIN, 'slow-stroke'), '#!/bin/sh\n: > "' + STROKE + '-runs"\nwhile [ ! -e "' + STROKE + '-go" ]; do sleep 0.02; done\necho "kombi[3]: ESTABLISHED"\n', { mode: 0o755 });
    var p = startPatchd('a', dlt.path, { WOC_PING: 'true', WOC_NETSTAT: 'true', WOC_STROKE: path.join(BIN, 'slow-stroke'),
        WOC_JOURNALCTL: path.join(BIN, 'journalctl') });
    if (FAULT === 'early') throw new Error('injected early fault');
    var r;

    /* A dlt-receive that cannot connect, start after start. */
    dlt.set('refuse');
    r = await waitFor(p, 'five failed starts', function (r) { return r.dlt.failed_runs >= 5; });
    if (FAULT === 'late') throw new Error('injected late fault');
    if (FAULT === 'uncaught') await new Promise(function () { setTimeout(function () { throw new Error('injected uncaught fault'); }, 0); });
    var x = r.dlt.last_exit;
    ok('reply carries patchd\'s clock', typeof r.now === 'number' && r.now >= x.ended);
    ok('failing: not receiving', r.dlt.state === 'starting' || r.dlt.state === 'retrying', r.dlt.state);
    ok('failing: runs counted', r.dlt.runs >= 5, r.dlt.runs);
    ok('failing: last exit code and no data', x.code === 1 && x.signal === null && x.lines === 0 && x.first_data === null, JSON.stringify(x));
    ok('failing: client messages bounded to 1 KB', x.messages.length <= 1024, x.messages.length);
    ok('failing: client messages keep the tail', /Connection refused\n$/.test(x.messages), JSON.stringify(x.messages.slice(-80)));
    ok('failing: the client\'s "~DLT~" line is not DLT data', r.carplay.length === 0 && r.avb.length === 0);
    ok('failing: one log line for the streak, not one per retry',
        count(r.patchd, /no DLT data from 3 starts in a row \(last: exit code 1: .*Connection refused\)/) === 1, r.patchd.join('\n'));
    ok('failing: no receiving line', count(r.patchd, /receiving DLT/) === 0);

    /* The connection comes up and DLT flows. */
    dlt.set('stream');
    r = await waitFor(p, 'five DLT lines', function (r) { return r.dlt.run && r.dlt.run.lines === 5; });
    var run = r.dlt.run;
    ok('receiving: state', r.dlt.state === 'receiving', r.dlt.state);
    ok('receiving: failure streak reset', r.dlt.failed_runs === 0, r.dlt.failed_runs);
    ok('receiving: first and last data times', run.first_data >= run.started && run.last_data >= run.first_data, JSON.stringify(run));
    ok('receiving: client line kept as a message', /dlt_client_connect: connected/.test(run.messages), run.messages);
    ok('receiving: carplay marker routed', r.carplay.length === 1 && r.carplay[0].marker && r.carplay[0].msg.indexOf('DLT ') === 0 &&
        r.carplay[0].msg.indexOf('Adding display: 2') > 0, JSON.stringify(r.carplay));
    ok('receiving: marker also in the marker ring', r.markers.length === 1 && r.markers[0].msg === r.carplay[0].msg, JSON.stringify(r.markers));
    ok('receiving: AVB stream line routed', r.avb.length === 1 && r.avb[0].msg.indexOf('301a9ee') > 0, JSON.stringify(r.avb));
    ok('receiving: audio lines kept whole with their times, trailing blanks cut', r.audio.lines === 2 && r.audio.kept.length === 2 &&
        r.audio.kept[0].msg === '2026/10/25 12:00:01.000000   4 000 ECU1 ACP CCLG log warn V 1 [### 3 glitches in the last minute of 12 minute(s) (8% glitchy)]' &&
        /OnBufferMix\(\) -> underrun\]$/.test(r.audio.kept[1].msg) && r.audio.kept[1].t >= run.started && r.audio.ring === 600,
        JSON.stringify(r.audio));
    ok('receiving: one recovery log line', count(r.patchd, /dlt-receive: receiving DLT after \d+ failed starts/) === 1, r.patchd.join('\n'));
    var runsAtStream = r.dlt.runs;

    /* The read-only logs socket (Save logs): the rings and DLT health, at
     * once, then closed; anything but "logs" closes it unanswered. */
    var ls = path.join(path.dirname(p.sock), 'patch-logs.sock');
    ok('logs socket: there, 0660', fs.existsSync(ls) && (fs.statSync(ls).mode & 0o777) === 0o660);
    var got = await logsSock(ls, '{"cmd":"logs"}\n');
    ok('logs socket: one reply with the rings and DLT health, no state', got.length === 1 && got[0].ev === 'logs' &&
        got[0].carplay.length === 1 && got[0].avb.length === 1 && got[0].dlt.state === 'receiving' && Array.isArray(got[0].patchd) &&
        !('patch' in got[0]) && !('aa' in got[0]), JSON.stringify(got).slice(0, 300));
    /* kombi-net on the logs socket: collected then, one at a time, without
     * holding up the logs answer */
    var ended = false;
    var first = logsSock(ls, '{"cmd":"kombi-net"}\n').then(function (g) { ended = true; return g; });
    await arrives(function () { return fs.existsSync(STROKE + '-runs'); });
    var kn = [null, await logsSock(ls, '{"cmd":"kombi-net"}\n'), await logsSock(ls, '{"cmd":"logs"}\n')], meanwhile = !ended;
    fs.writeFileSync(STROKE + '-go', '');
    kn[0] = await first;
    ok('logs socket: kombi-net collected and answered', kn[0].length === 1 && kn[0][0].ev === 'kombi-net' &&
        /-- IPsec associations[^\n]*\nkombi\[3\]: ESTABLISHED/.test(kn[0][0].text) && /-- ping /.test(kn[0][0].text), JSON.stringify(kn[0]).slice(0, 400));
    ok('logs socket: a second kombi-net meanwhile told another is under way', kn[1].length === 1 &&
        kn[1][0].text === '(another collection is under way)\n', JSON.stringify(kn[1]));
    ok('logs socket: logs answered at once while kombi-net runs', meanwhile && kn[2].length === 1 && kn[2][0].ev === 'logs',
        JSON.stringify(kn[2]).slice(0, 300));
    got = await logsSock(ls, '{"cmd":"revert"}\n');
    ok('logs socket: another command gets nothing', got.length === 0, JSON.stringify(got));
    got = await logsSock(ls, '{"cmd":"status"}\n');
    ok('logs socket: no status either', got.length === 0, JSON.stringify(got));

    /* The receiving run ends (killed); the next one connects silently. */
    dlt.set('hold');
    r = await waitFor(p, 'the next run after the stream', function (r) {
        return r.dlt.runs > runsAtStream && r.dlt.state === 'starting';
    });
    x = r.dlt.last_exit;
    ok('ended: last exit is the receiving run', x.signal === 'SIGTERM' && x.code === null && x.lines === 5 && x.first_data !== null, JSON.stringify(x));
    ok('ended: the new run starts empty', r.dlt.run.lines === 0 && r.dlt.run.first_data === null && r.dlt.run.last_data === null &&
        r.dlt.run.messages === '', JSON.stringify(r.dlt.run));
    ok('ended: a run with data is not a failure', r.dlt.failed_runs === 0, r.dlt.failed_runs);
    ok('ended: no log line for it', count(r.patchd, /dlt-receive/) === 2, r.patchd.join('\n'));

    /* It fails again: a new streak gets its own line. */
    dlt.set('refuse');
    r = await waitFor(p, 'a second streak', function (r) { return r.dlt.failed_runs >= 4; });
    ok('second streak: logged once more', count(r.patchd, /no DLT data from 3 starts in a row/) === 2, r.patchd.join('\n'));
    ok('second streak: every run since the stream counted, the silent one too',
        r.dlt.failed_runs === r.dlt.runs - runsAtStream - (r.dlt.run ? 1 : 0), JSON.stringify(r.dlt));

    /* Cinemo's CarPlay receiver and ALSA output lines, as their format
     * strings print, are kept; other lines are not. */
    var audioIn = ['### 3 glitches in the last minute of 12 minute(s) (8% glitchy)',
        'No glitches in the last minute of 12 minutes (8% glitchy)',
        'Glitches:    8%, 3 total, 1 glitchy minute(s)',
        'Retransmits: 12 sent, 10 received, 1 futile, 1 not found, 3/40/9 ms min/max/avg, 2/20 ms retry min/max',
        'Packets:     14 lost, 1 unrecovered, 2 late, 3 max burst, 0 big losses, 0% compression',
        '### Lost packets 100-104 (+5, 14 total)', '### Burst packet loss 200-260 (+61, 75 total)',
        '### Unrecovered packets: 300-301 (2) 3 total', 'Discarding late packet: seq 5 ts 100-200 (3 ms), 2 total',
        'Concealed 2 unit gap (100 vs 102), curr seq 7', 'Dropped 3 late units (100 vs 97), 4 total',
        "'MainAudio' Jitter buffer underrun; reading 352 samples at inSampleTime 1; ReadPtr 2; Write Ptr 3; Buffer size 4",
        "'MainAudio' Underrun occurred", '### Retransmit seq 77 not found', '### Aborting all retransmits (flush)',
        '### Audio input buffer full: 10 > 8', 'AirPlay session ended: Dur=600 seconds Reason=0',
        '[0x7f00] OnBufferMix() -> underrun', 'Write() -> Broken pipe. snd_pcm_recover(-32)', 'SND_PCM_STATE_XRUN',
        'Audio Max Unacknowledged set to: 4', 'Idle timeout after 30 seconds (audio=1 video=0)'];
    var audioOut = ['Adding display: 2', 'RTP Buffer:  60 ms, 58.20 ms avg', 'Ducking audio to 0.200000 within 0.500000 seconds',
        'Connected Participant(s): None'];
    function dltLine(i, text, app) { return '2026/10/25 12:00:02.000000 ' + (100 + i) + ' 000 ECU1 ' + (app || 'ACP') + ' CCLG log warn V 1 [' + text + ']'; }
    var audioAll = audioIn.concat(audioOut);
    var other = audioIn.map(function (t, i) { return dltLine(200 + i, t, 'HMI'); });
    /* a timestamp with a fraction and no counter, as some dlt-receive builds print */
    var odd = '2026/10/25 12:00:03.000000 12.3456 - ECU1 AAPD CILG log warn V 1 [[0x7f00] OnBufferMix() -> underrun]';
    other.push(odd);
    fs.writeFileSync(AUDIO_FILE, audioAll.map(function (t, i) { return dltLine(i, t) + '\n'; }).concat(other.map(function (l) { return l + '\n'; })).join(''));
    dlt.set('audio');
    r = await waitFor(p, 'the audio lines', function (r) { return r.dlt.run && r.dlt.run.lines === audioAll.length + other.length; });
    var kept = r.audio.kept.slice(2).map(function (e) { return e.msg; });
    ok('audio: every Cinemo and ALSA diagnostic of CarPlay\'s and Android Auto\'s apps kept, nothing else, no other app\'s',
        r.audio.lines === 3 + audioIn.length &&
        JSON.stringify(kept) === JSON.stringify(audioIn.map(function (t, i) { return dltLine(i, t); }).concat([odd])), JSON.stringify(kept));

    dlt.set('quit');
    await sleep(100);
    p.child.kill('SIGTERM');
}

/* No dlt-receive on the unit. */
async function missing() {
    var r, x, q = startPatchd('b', path.join(dir, 'no-such-dlt-receive'));
    r = await waitFor(q, 'four missing-binary starts', function (r) { return r.dlt.failed_runs >= 4; });
    x = r.dlt.last_exit;
    ok('missing: spawn error recorded', /ENOENT/.test(x.error) && x.lines === 0, JSON.stringify(x));
    ok('missing: not receiving', r.dlt.state !== 'receiving', r.dlt.state);
    ok('missing: the spawn error logged once', count(r.patchd, /DLT markers unavailable/) === 1, r.patchd.join('\n'));
    ok('missing: the streak logged once', count(r.patchd, /no DLT data from 3 starts in a row \(last: spawn .*ENOENT\)/) === 1, r.patchd.join('\n'));
    q.child.kill('SIGTERM');
}

/* The respawn delay backs off over consecutive failed starts and stays
 * capped, so a DLT daemon that never accepts a local client is not
 * respawned at a fixed short interval forever. The timer starts on
 * exit. */
async function backoff() {
    var BK_BASE = 200, BK_CAP = 800, r, dlt = fakeDlt('c');
    dlt.set('refuse');
    var b = startPatchd('c', dlt.path, { WOC_DLT_RETRY_MS: String(BK_BASE), WOC_DLT_RETRY_MAX_MS: String(BK_CAP) });
    var exits = [];
    await up(b);
    for (var end = Date.now() + REAL_MS; exits.length < 6 && Date.now() < end;) {
        r = await rings(b);
        var last = r && r.dlt.last_exit;
        if (last && (!exits.length || exits[exits.length - 1].started !== last.started)) exits.push(last);
        await advance(b, 10);
        await sleep(2);
    }
    ok('backoff: enough failed starts observed', exits.length >= 5, exits.length);
    var gaps = [];
    for (var g = 1; g < exits.length; g++) gaps.push(exits[g].started - exits[g - 1].ended);
    ok('backoff: the delay grows with the streak', gaps.slice(0, 3).join() === [BK_BASE, 2 * BK_BASE, 4 * BK_BASE].join(), JSON.stringify(gaps));
    ok('backoff: the delay stays capped', Math.max.apply(null, gaps) === BK_CAP, JSON.stringify(gaps));
    b.child.kill('SIGTERM');
}

function policy() {
    var rules = require('../dlt_policy.js');
    var gaps = [0, 1, 2, 3, 4, 5, 1000000].map(function (n) { return rules.retryDelay(n, 5000, 60000); });
    ok('backoff: base after data, doubles to one minute and stays capped', gaps.join() === '5000,5000,10000,20000,40000,60000,60000', gaps);
    ok('capture: stale status ignored even when it fails', rules.windowState(2, 3, true) === null);
    var stopped = rules.windowState(3, 3, false, 'closed'), failed = rules.windowState(4, 3, true);
    ok('capture: a failed read keeps polling without enabling the receiver', !failed.open && failed.poll);
    ok('capture: a stop can close its own window', !stopped.open && !stopped.poll);
}

async function main() {
    if (FAULT) return lifecycle();
    policy();
    var faultRuns = ['early', 'late', 'uncaught'].map(faultRun);
    await Promise.all([backoff(), lifecycle(), missing(), capturePolls(), sessionGates(), followRaces(), followOff()]);
    var faultResults = await Promise.all(faultRuns);

    /* A run that fails before patchd answers, after, or with an uncaught
     * exception still reports the failure and leaves no patchd behind. */
    var faults = ['early', 'late', 'uncaught'];
    for (var i = 0; i < faults.length; i++) {
        var f = faults[i];
        var res = faultResults[i];
        ok('cleanup, ' + f + ' fault: the run fails with it', res.code !== 0 && res.out.indexOf('injected ' + f + ' fault') >= 0, res.code + '\n' + res.out);
        ok('cleanup, ' + f + ' fault: no patchd outlives the run', res.closed, res.out);
    }
}

main().catch(function (e) { ok('no exception', false, e.stack); }).then(function () {
    process.stdout.write(fails ? fails + ' FAILED\n' : 'all passed\n');
    process.exit(fails ? 1 : 0);
});
