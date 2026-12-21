#!/usr/bin/env node
// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/* patchd's cluster map size ({"cmd":"cluster-size"}): "full" is saved in
 * cluster-size with the render's arguments for the whole cluster in
 * cluster-size.env (waze-on-cluster.service's EnvironmentFile); "center",
 * the default, removes that file again; another value is refused and
 * nothing written. The status carries the choice as cluster_size. Without
 * CarPlay's patch on, nothing is planned: the choice waits for the next
 * Patch. With the smoother map on ({"cmd":"packed"}, always_packed in
 * features.conf) the whole cluster's map goes at 1920x720, else 1536x576,
 * written as either changes. patchd writes the arguments anew at each
 * start. The deactivate
 * hook (the tool's removal) removes both files. */
'use strict';
var cp = require('child_process');
var fs = require('fs');
var net = require('net');
var path = require('path');
var tmp = require('./tmp.js');

var PATCHD = path.join(__dirname, '..', 'patchd.js');
var dir = tmp.dir();
var SOCK = path.join(dir, 'sock', 'patch.sock');
var SIZE = path.join(dir, 'cluster-size');
var ENVF = path.join(dir, 'cluster-size.env');
var FEATURES = path.join(dir, 'features.conf');
var FULL = 'WOC_CLUSTER_SIZE=-s cluster_target=panel -s tex_size=1536x576\n';
var FULL_PACKED = 'WOC_CLUSTER_SIZE=-s cluster_target=panel -s tex_size=1920x720\n';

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
/* A size change: the status after the operation (not busy). */
function size(value) {
    return ask({ cmd: 'cluster-size', value: value }, function (m) {
        return m.ev === 'refused' || (m.ev === 'status' && m.busy !== 'carplay');
    });
}
function packed(value) {
    // Another operation may broadcast its status after we connect but
    // before patchd has applied this change and refreshed cluster-size.env.
    return ask({ cmd: 'packed', value: value }, function (m) {
        return m.ev === 'refused' || (m.ev === 'status' && m.packed === value);
    });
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
    ok('no choice saved: the centre, the default', r.cluster_size === 'center', JSON.stringify(r));

    r = await size('huge');
    ok('another value: refused, nothing written', r.ev === 'refused' && /center or full/.test(r.reason) && read(SIZE) === null && read(ENVF) === null,
        JSON.stringify(r));

    r = await size('full');
    ok('full: saved, the status says so', read(SIZE) === 'full\n' && r.cluster_size === 'full', JSON.stringify(r));
    ok('full: the render\'s arguments for the whole cluster', read(ENVF) === 'WOC_CLUSTER_SIZE=-s cluster_target=panel -s tex_size=1536x576\n', read(ENVF));
    ok('full: both readable by the render (0644)', [SIZE, ENVF].every(function (f) { return (fs.statSync(f).mode & 0o777) === 0o644; }));
    ok('full: without the patch on, CarPlay is not planned', !/applying the map patch|inmem/.test(out.split('cluster map size: full')[1] || ''), out);

    r = await packed('on');
    ok('smoother map on: the whole cluster at the panel\'s 1920x720', read(ENVF) === FULL_PACKED, read(ENVF));
    r = await packed('off');
    ok('smoother map off: back to 1536x576', read(ENVF) === FULL, read(ENVF));
    await packed('on');
    r = await size('center');
    ok('center: saved, the render\'s arguments gone', read(SIZE) === 'center\n' && read(ENVF) === null && r.cluster_size === 'center', JSON.stringify(r));

    fs.writeFileSync(SIZE, 'sideways\n');
    r = await status();
    ok('a file with another word: the centre', r.cluster_size === 'center', JSON.stringify(r));

    /* the tool removed: its deactivate hook takes the choice away with it */
    r = await size('full');
    ok('full again, the smoother map on: 1920x720', read(SIZE) === 'full\n' && read(ENVF) === FULL_PACKED, read(ENVF));
    await packed('off');
    p.kill();
    await sleep(200);

    /* the arguments an earlier version wrote are written anew at the next start */
    fs.writeFileSync(ENVF, 'WOC_CLUSTER_SIZE=-s cluster_target=panel -s tex_size=1920x720\n');
    out = '';
    p = cp.spawn(process.execPath, [PATCHD], { env: ENV, stdio: ['ignore', 'pipe', 'pipe'] });
    p.stdout.on('data', function (d) { out += d; });
    p.stderr.on('data', function (d) { out += d; });
    for (var t2 = 0; t2 < 5000 && out.split('patchd listening').length < 2; t2 += 50) await sleep(50);
    ok('a start: an earlier version\'s arguments written anew', read(ENVF) === FULL, read(ENVF));
    p.kill();
    await sleep(200);
    /* the smoother map set while patchd was not running: the next start writes 1920x720 */
    fs.writeFileSync(FEATURES, 'always_packed = 1\n');
    out = '';
    p = cp.spawn(process.execPath, [PATCHD], { env: ENV, stdio: ['ignore', 'pipe', 'pipe'] });
    p.stdout.on('data', function (d) { out += d; });
    p.stderr.on('data', function (d) { out += d; });
    for (var t3 = 0; t3 < 5000 && out.split('patchd listening').length < 2; t3 += 50) await sleep(50);
    ok('a start with the smoother map on: 1920x720', read(ENVF) === FULL_PACKED, read(ENVF));
    p.kill();
    await sleep(200);
    var d = cp.spawnSync(process.execPath, [PATCHD, 'deactivate'], { env: ENV, encoding: 'utf8', timeout: 60000 });
    ok('deactivate: cluster-size and cluster-size.env gone, whatever else it did', read(SIZE) === null && read(ENVF) === null,
        (d.stdout || '') + (d.stderr || ''));
})().catch(function (e) {
    ok('no error: ' + e.message, false);
}).then(function () {
    p.kill();
    try { fs.rmSync(dir, { recursive: true, force: true }); } catch (e) {}
    process.stdout.write(passed + '/' + total + ' passed\n');
    if (passed !== total) { process.stdout.write(out); process.exitCode = 1; }
});
