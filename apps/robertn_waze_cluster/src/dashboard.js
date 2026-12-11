// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/**
 * The readouts over the map when it fills the whole cluster ("Map on the
 * whole cluster", the render's cluster_target = panel): speed, gear,
 * outside temperature and range, in a dark band at the bottom of the panel,
 * drawn through cluster-render (cluster_render_client.js, text layers).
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

const { glyphs } = require('./dash_font.js');

const TICK_MS = 500;
const SPEED_FRESH_MS = 3000;
const APP = 'robertn_waze_cluster';

/* The band and the four readouts on the 1920x720 panel. */
const BAND = { x: 0, y: 624, w: 1920, h: 96 };
const LINE = 60;
const CELLS = ['speed', 'gear', 'temperature', 'range'];
const CELL_W = 480;
const TEXT_Y = 642;

/* The band: transparent at its top, dark at the bottom. */
const BAND_FS = 'precision mediump float;varying vec2 v_uv;' +
    'void main(){gl_FragColor=vec4(0.0,0.0,0.0,0.15+0.6*v_uv.y);}';

/* What each readout shows. */
function speedText(r) {
    return (r ? String(Math.round(r.value)) : '--') + ' km/h';
}
function gearText(r) {
    return r ? r.value : '-';
}
function temperatureText(r) {
    return (r ? String(Math.round(r.value)) : '--') + ' °C';
}
function rangeText(r) {
    return (r ? String(Math.round(r.value)) : '--') + ' km';
}
const TEXTS = { speed: speedText, gear: gearText, temperature: temperatureText, range: rangeText };

class Dashboard {
    /* options: control (WazeClusterControl: renderStatus, holdRender,
     * sendDash), vehicle (VehicleData), makeRender (() => a
     * ClusterRender), makeFont (lineHeight => a Font), makeText ((cr,
     * font, fontRef, opts) => a Text), log, now, setInterval,
     * clearInterval. */
    constructor(options) {
        const o = options || {};
        this._control = o.control;
        this._vehicle = o.vehicle;
        this._log = o.log || { info() {}, warn() {} };
        this._now = o.now || Date.now;
        this._setInterval = o.setInterval || setInterval;
        this._clearInterval = o.clearInterval || clearInterval;
        this._makeRender = o.makeRender || (() => {
            const { ClusterRender } = require('./cluster_render_client.js');
            return new ClusterRender(APP);
        });
        this._makeFont = o.makeFont || ((h) => require('./cluster_render_text.js').Font.fromGlyphs(h, glyphs(h)));
        this._makeText = o.makeText || ((cr, font, ref, opts) => {
            const { Text } = require('./cluster_render_text.js');
            return new Text(cr, font, ref, opts);
        });
        this._timer = null;
        this._cr = null;
        this._font = null;
        this._band = 0;
        this._texts = {};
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
                CELLS.forEach((c) => this._texts[c] && this._texts[c].set(TEXTS[c](this._vehicle.reading(c))));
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

    _allShown() {
        const refs = [this._band].concat(CELLS.map((c) => this._texts[c] && this._texts[c].ref));
        return refs.every((r) => r && this._states[r] === 'shown');
    }

    _draw() {
        const cr = this._makeRender();
        this._cr = cr;
        this._states = {};
        this._shown = null;
        cr.on('layer', (ref, state) => { this._states[ref] = state; });
        cr.on('disconnected', () => { this._states = {}; });
        this._font = this._makeFont(LINE);
        const fontRef = this._font.asset(cr, 'panel');
        this._band = cr.effect({ target: 'panel', klass: 'overlay', x: BAND.x, y: BAND.y, w: BAND.w, h: BAND.h,
            fs: BAND_FS, visible: false });
        CELLS.forEach((c, i) => {
            this._texts[c] = this._makeText(cr, this._font, fontRef, { target: 'panel', klass: 'overlay', z: 1,
                x: i * CELL_W + 20, y: TEXT_Y, w: CELL_W - 40, h: LINE, align: 'center', maxGlyphs: 16,
                color: [1, 1, 1, 1], visible: false });
        });
        cr.connect();
        this._log.info('readouts: drawn on the panel');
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
        this._font = null;
        this._band = 0;
        this._texts = {};
        this._states = {};
        this._shown = null;
    }

    _visible(on) {
        if (this._shown === on) {
            return;
        }
        this._shown = on;
        const refs = [this._band].concat(CELLS.map((c) => this._texts[c] && this._texts[c].ref));
        refs.forEach((r) => { if (r) this._cr.set(r, { visible: on }); });
    }
}

module.exports = { Dashboard, TICK_MS, SPEED_FRESH_MS, speedText, gearText, temperatureText, rangeText };
