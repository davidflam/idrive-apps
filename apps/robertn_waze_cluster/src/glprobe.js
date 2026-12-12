// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/**
 * glprobe - the Diagnostics page's test of which shaders the unit's RAMSES
 * accepts (waze-on-cluster's woc-glprobe, on the head unit only: nothing
 * reaches the cluster). Asked over the render's control socket:
 *
 *   app    -> render {"cmd":"glprobe"}
 *   render -> app    {"ev":"glprobe","state":"running"}, then one
 *                    {"ev":"glprobe","id":...,"ok":0|1,"why":...} per case and
 *                    {"ev":"glprobe","state":"done","ramses":"19.0.14"}, or
 *                    {"ev":"glprobe","state":"failed","why":...}
 *
 * The cases' names are what the shader uses, in GLSL's own words: shown as
 * they are in every language.
 */
'use strict';

const { t } = require('./i18n.js');

/* The cases woc-glprobe tries (its kCases), in its order: the GLSL ES
 * versions, then the features. */
const VERSIONS = [
    ['es100', 'OpenGL ES 2.0 · GLSL 1.00'],
    ['es300', 'OpenGL ES 3.0 · GLSL 3.00 es'],
    ['es310', 'OpenGL ES 3.1 · GLSL 3.10 es'],
    ['es320', 'OpenGL ES 3.2 · GLSL 3.20 es']
];
const FEATURES = [
    ['highp', 'highp float (GLSL 1.00)'],
    ['derivatives100', 'dFdx, fwidth (GL_OES_standard_derivatives)'],
    ['texlod100', 'texture2DLodEXT (GL_EXT_shader_texture_lod)'],
    ['fragdepth100', 'gl_FragDepthEXT (GL_EXT_frag_depth)'],
    ['external100', 'samplerExternalOES (GLSL 1.00)'],
    ['cube100', 'samplerCube'],
    ['texelfetch', 'texelFetch, textureLod, textureSize'],
    ['intbits', 'uint, <<, ^, & (highp int)'],
    ['instancing', 'gl_InstanceID, flat'],
    ['derivatives300', 'dFdx, fwidth (GLSL 3.00)'],
    ['fragdepth300', 'gl_FragDepth'],
    ['mrt', '2 × layout(location) out (MRT)'],
    ['tex3d', 'sampler3D'],
    ['texarray', 'sampler2DArray'],
    ['shadow', 'sampler2DShadow'],
    ['intsampler', 'usampler2D'],
    ['ubo', 'uniform block (UBO)'],
    ['mat2x3', 'mat2x3'],
    ['uarray', 'uniform vec4[64], int index'],
    ['loops', 'for, uniform bound, break'],
    ['external300', 'samplerExternalOES (essl3)'],
    ['gather310', 'textureGather (GLSL 3.10)'],
    ['bitfield310', 'bitCount, findMSB (GLSL 3.10)']
];
const CASES = VERSIONS.concat(FEATURES);

function clock(d) {
    const two = (n) => String(n).padStart(2, '0');
    return `${two(d.getHours())}:${two(d.getMinutes())}`;
}

class GlProbe {
    /* options: now() -> Date (tests). */
    constructor(options) {
        const o = options || {};
        this._now = o.now || (() => new Date());
        this.state = 'none';   /* none | running | done | failed */
        this.ramses = null;
        this.why = null;
        this.at = null;
        this.results = {};    /* id -> {ok, why} */
    }

    running() {
        return this.state === 'running';
    }

    /* Asked: running until the render answers. */
    asked() {
        this.state = 'running';
        this.why = null;
    }

    /* A glprobe event from the render; true when it changed what shows. */
    onEvent(msg) {
        if (msg.state === 'running') {
            this.state = 'running';
            this.why = null;
            this._next = {};
        } else if (msg.state === 'done') {
            this.state = 'done';
            this.results = this._next || {};
            this._next = null;
            this.ramses = msg.ramses || '?';
            this.at = this._now();
        } else if (msg.state === 'failed') {
            this.state = 'failed';
            this.why = msg.why || '?';
            this._next = null;
        } else if (typeof msg.id === 'string' && this._next) {
            this._next[msg.id] = { ok: msg.ok === 1 || msg.ok === true, why: msg.why || '' };
            return false;
        } else {
            return false;
        }
        return true;
    }

    /* The render's socket closed: a test it was running is lost. */
    interrupted() {
        if (this.running()) {
            this.state = 'failed';
            this.why = t('Interrupted');
            this._next = null;
            return true;
        }
        return false;
    }

    accepted() {
        return CASES.filter(([id]) => this.results[id] && this.results[id].ok).length;
    }

    hasResult() {
        return this.ramses !== null;
    }

    /* The Diagnostics page's row under the buttons. */
    statusText(connected) {
        let value;
        if (this.running()) {
            value = t('Testing…');
        } else if (this.state === 'failed') {
            value = t('Failed, {0}', this.why);
        } else if (this.hasResult()) {
            value = `${clock(this.at)} · ${this.countText()}`;
        } else {
            value = connected ? t('None') : t('Unavailable');
        }
        return t('Last result: {0}', value);
    }

    countText() {
        return t('{0} of {1} accepted', this.accepted(), CASES.length);
    }

    /* The Result page's first row. */
    headText() {
        return this.hasResult() ? `RAMSES ${this.ramses} · ${this.countText()}` : 'RAMSES —';
    }

    _row([id, label]) {
        const r = this.results[id];
        if (!r) {
            return `${label}: —`;
        }
        return r.ok ? t('{0}: accepted', label) : t('{0}: refused', label);
    }

    versionRows() {
        return VERSIONS.map((c) => this._row(c));
    }

    featureRows() {
        return FEATURES.map((c) => this._row(c));
    }
}

module.exports = { GlProbe, CASES, VERSIONS, FEATURES };
