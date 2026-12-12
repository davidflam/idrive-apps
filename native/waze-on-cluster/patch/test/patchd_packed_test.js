#!/usr/bin/env node
// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/* patchd's smoother map ({"cmd":"packed"}): "on" writes always_packed = 1
 * into features.conf (the render's features_file), "off" removes the key,
 * the file's other lines kept either way; another value is refused and
 * nothing written. The status carries it as packed. No patch is planned.
 * The deactivate hook (a removal, Undo update) keeps it, as every opt-in
 * setting. */
'use strict';
var cp = require('child_process');
var fs = require('fs');
var net = require('net');
var path = require('path');
var tmp = require('./tmp.js');

var PATCHD = path.join(__dirname, '..', 'patchd.js');
var dir = tmp.dir();
var SOCK = path.join(dir, 'sock', 'patch.sock');
var FEAT = path.join(dir, 'features.conf');

var ENV = Object.assign({}, process.env, {
        WOC_PATCH_SOCK: SOCK,
        WOC_PATCH_GROUP: '',
        WOC_LOCAL_CONF: path.join(dir, 'waze-on-cluster.local.conf'),
        WOC_STATE_DIR: dir,
        WOC_CARPLAY: path.join(dir, 'no-carplay'),
        WOC_STREAM_STATE: path.join(dir, 'no-stream.json'),
        WOC_RESYNC_FILE: path.join(dir, 'resync.json'),
        WOC_RECMGR_CONF: path.join(dir, 'no-recmgr'),
        WOC_RECMGR_AT_BOOT: path.join(dir, 'no-recmgr-at-boot.json'),
        WOC_PROC_STAT: path.join(dir, 'no-stat'),
        WOC_BOOT_ID: path.join(dir, 'no-boot-id'),
        WOC_MOUNT: path.join(dir, 'no-mount'),
        WOC_PROC_MOUNTS: path.join(dir, 'no-mounts'),
        WOC_CAPTURE_SOCK: path.join(dir, 'no-capture.sock'),
        WOC_DLT_RECEIVE: path.join(dir, 'no-dlt-receive'),
        WOC_DLT_RETRY_MS: '600000',
        WOC_REMOUNT_LOCK: path.join(dir, 'remount.lock'),
});
var out = '';
var p = cp.spawn(process.execPath, [PATCHD], { env: ENV, stdio: ['ignore', 'pipe', 'pipe'] });
p.stdout.on('data', function (d) { out += d; });
p.stderr.on('data', function (d) { out += d; });

function sleep(ms) { return new Promise(function (r) { setTimeout(r, ms); }); }

/* One request on a fresh connection; resolves to the first message that
 * done() takes. */
function ask(obj, done) {
    return new Promise(function (resolve, reject) {
        var s = net.connect(SOCK), buf = '';
        s.setEncoding('utf8');
        s.on('connect', function () { s.write(JSON.stringify(obj) + '\n'); });
        s.on('data', function (d) {
            buf += d;
            var lines = buf.split('\n');
            buf = lines.pop();
            lines.forEach(function (l) {
                var m = null;
                try { m = JSON.parse(l); } catch (e) {}
                if (m && done(m)) { s.end(); resolve(m); }
            });
        });
        s.on('error', reject);
        setTimeout(function () { reject(new Error('no reply to ' + JSON.stringify(obj))); }, 8000);
    });
}
/* A change: the reply (refused, or the status after it). */
function packed(value) {
    return ask({ cmd: 'packed', value: value }, function (m) { return m.ev === 'refused' || m.ev === 'status'; });
}
function status() {
    return ask({ cmd: 'status' }, function (m) { return m.ev === 'status'; });
}
function read(f) { try { return fs.readFileSync(f, 'utf8'); } catch (e) { return null; } }

var passed = 0, total = 0;
function ok(name, cond, detail) {
    total++;
    if (cond) passed++;
    process.stdout.write((cond ? 'ok   ' : 'FAIL ') + name + (detail !== undefined && !cond ? '  — ' + detail : '') + '\n');
}

(async function () {
    for (var t = 0; t < 5000 && out.split('patchd listening').length < 2; t += 50) await sleep(50);
    var r = await status();
    ok('nothing saved: off, the default', r.packed === 'off', JSON.stringify(r));

    r = await packed('maybe');
    ok('another value: refused, nothing written', r.ev === 'refused' && /on or off/.test(r.reason) && read(FEAT) === null, JSON.stringify(r));

    fs.writeFileSync(FEAT, '# the owner\'s\nhosted_vpp_scale = 1\n');
    r = await packed('on');
    ok('on: always_packed = 1 added, the owner\'s lines kept, the status says so',
        read(FEAT) === '# the owner\'s\nhosted_vpp_scale = 1\nalways_packed = 1\n' && r.packed === 'on', JSON.stringify(r) + ' ' + read(FEAT));
    ok('on: readable by the render (0644)', (fs.statSync(FEAT).mode & 0o777) === 0o644);
    ok('on: no patch planned, no lock taken', !/applying|inmem|remount/.test(out.split('smoother map (always_packed): on')[1] || ''), out);
    r = await packed('on');
    ok('on twice: one line', read(FEAT).split('always_packed').length === 2 && r.packed === 'on', read(FEAT));

    r = await packed('off');
    ok('off: the key removed, the other lines kept', read(FEAT) === '# the owner\'s\nhosted_vpp_scale = 1\n' && r.packed === 'off',
        JSON.stringify(r) + ' ' + read(FEAT));

    fs.writeFileSync(FEAT, 'always_packed = 1   # by hand\n');
    r = await status();
    ok('one set by hand, with a comment: on', r.packed === 'on', JSON.stringify(r));
    fs.writeFileSync(FEAT, 'always_packed = 2\n');
    r = await status();
    ok('a value other than 1: off', r.packed === 'off', JSON.stringify(r));

    /* the tool removed or an update undone: its deactivate hook keeps it */
    fs.writeFileSync(FEAT, 'hosted_vpp_scale = 1\n');
    r = await packed('on');
    p.kill();
    await sleep(200);
    var d = cp.spawnSync(process.execPath, [PATCHD, 'deactivate'], { env: ENV, encoding: 'utf8', timeout: 60000 });
    ok('deactivate: kept, with the other lines, whatever else it did', read(FEAT) === 'hosted_vpp_scale = 1\nalways_packed = 1\n',
        (d.stdout || '') + (d.stderr || '') + ' ' + read(FEAT));
})().catch(function (e) {
    ok('no error: ' + e.message, false);
}).then(function () {
    p.kill();
    try { fs.rmSync(dir, { recursive: true, force: true }); } catch (e) {}
    process.stdout.write(passed + '/' + total + ' passed\n');
    if (passed !== total) { process.stdout.write(out); process.exitCode = 1; }
});
