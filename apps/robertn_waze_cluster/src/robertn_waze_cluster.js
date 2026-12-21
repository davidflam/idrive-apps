// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/**
 * robertn_waze_cluster - the control panel for the native
 * waze-on-cluster tool, which puts the CarPlay cluster map on the instrument
 * cluster. It drives the tool entirely from the HMI, so no shell is needed.
 *
 * The main page, one LT_State_Wide list in four sections, each under a
 * header row: General, HUD, CarPlay, Android Auto, then the restart's two
 * rows. General: Show on (a drop-down of Cluster, HUD, both and Off), the Own
 * settings for this driver checkbox (profile_sync.js; greyed while no driver
 * profile is detected), Cluster map (the shared render's map), the
 * Smoother map (experimental) checkbox (always_packed, which patchd keeps:
 * the cluster map sent as packed blocks, from the next head-unit start), the Hide
 * BMW's turn box checkbox (the render's setting; a press asks the render to
 * flip it), Turn card (a drop-down of Off, Below the arrow and At the top,
 * the render's setting, greyed while the map is off on the cluster or the
 * render has no turn card) with
 * Show an example (greyed while the card is off), Logs. While any driver
 * has own settings, Show on and the HUD's checkbox, slider and position
 * buttons are greyed until the driver profile
 * is settled (profile_sync.js), and the line under Own settings says when
 * it cannot be read. HUD: HUD map (the map
 * on the HUD), the Keep HUD map over BMW's pop-ups checkbox, the Size
 * slider, Position with Move left, Move right, Move up, Move down and
 * Centre; the checkbox, the slider and the position buttons are greyed
 * while the HUD is off or disabled after errors. CarPlay and Android Auto
 * have the same rows: Status, Patch, Remove patch; CarPlay adds Cluster map
 * colours (a drop-down of Auto, Light and Dark) and the Same Apple Maps view
 * on both screens checkbox (marked while the phone's connection has the
 * other setting), both greyed with a tool without them or while its hooks do
 * not run in carplay, the line under the checkbox while the tool turned it off,
 * then CarPlay Wi-Fi (the band, 5 GHz or 2.4 GHz) and, on 2.4 GHz, the line
 * under it;
 * Android Auto adds the Zoom slider (a step for each density patchd takes,
 * its text the density, marked (after restart) while the running one
 * differs) and the Hide phone's turn card checkbox. Info rows read "Name:
 * Value"; every on/off setting is a checkbox. One that cannot act now is greyed, and while patchd runs any
 * operation every operation is. CarPlay also keeps the local whole-cluster
 * and smoother-map controls. Every row stays on the page but seven, the
 * only rows shown and hidden: the line under Own settings while the driver
 * profile cannot be read; the line under Same Apple Maps view on both screens
 * while the tool turned it off; the line under the turn card's rows while a
 * cluster setting keeps the card's manoeuvres away (it names the setting to
 * change); CarPlay Wi-Fi while CarPlay runs over Wi-Fi
 * and patchd knows the band, and its line on 2.4 GHz, CarPlay's last two
 * (only Android Auto's rows move); Restart head unit while a written change
 * waits for the next head-unit start, and the Restart row while it has
 * something to say, the page's last two (no row moves). Once patched, the
 * render puts the map on the cluster whenever the phone streams it, with no
 * button.
 *
 * The Logs page (logs_control.js): Start capture and the Capture row, Save
 * logs and the Saved logs row, the QR code of the address a phone on the
 * car's hotspot downloads the saved archives from, that address, and the
 * archives. The app holds the logs socket while the page is visible; the QR
 * code is a PNG in QR_DIR (RAM), replaced when the address changes.
 *
 * CarPlay's Patch button is enabled for an unpatched or unknown state and Remove
 * patch for a patch, both only with no change pending (waze_cluster_control.js
 * canEnable/canDisable). Android Auto's rows are offered also while one of
 * its changes waits for the next head-unit start, which applies the last:
 * Patch over a waiting Remove patch, Remove patch over a waiting change of
 * the patch, the Zoom slider and the turn card while the patch is planned
 * (canEnableAa, canDisableAa, canZoom, canToggleCard);
 * capture is enabled while the patch daemon is
 * reachable. The app connects both sockets while one of its pages is visible
 * and closes them when it is hidden or the app shuts down; the tools keep
 * running. Moving between its pages hides one before the other shows, so a
 * hide counts only after HIDE_SETTLE_MS. waze_cluster_control.js holds the
 * protocol.
 *
 * Every word on both pages is in the HMI's display language (src/i18n.js),
 * read from HMIContext at start and on each change, which writes every row
 * again; English until then, and without it. The tile's name and the Logs
 * page's title are string ids the HMI shows itself (the RHMI text files).
 */
'use strict';

const fs = require('fs');
const os = require('os');
const path = require('path');
const OnlineApp = require('oap-sdk/src/core/OnlineApp.js');
const logging = require('oap-sdk/src/logging/logging');
const someipBuilders = require('oap-sdk/src/someip/someipBuilders');
const i18n = require('./i18n.js');
const { WazeClusterControl, SHOWN_ON, SHOWN_ON_ID8, MAP_COLOURS, TURN_CARD_MODES } = require('./waze_cluster_control.js');
const { LogsControl, ROWS: LOGS_ROWS } = require('./logs_control.js');
const { MAIN, LOGS, HINTS } = require('./previews.js');
const { ProfileSync, sessionReader } = require('./profile_sync.js');
const { VehicleData } = require('./vehicle_data.js');
const { EdriveShare } = require('./edrive_share.js');
const { Dashboard, decimalMark } = require('./dashboard.js');
const { VERSIONS, FEATURES } = require('./glprobe.js');

const logger = logging.getSDKLogger();

const STATE_NAME = 'ST_OnlineApps_WazeCluster';
const STATUS_NAME = 'wocStatus';
const MAP_NAME = 'wocMap';
const ENABLE_NAME = 'wocEnable';
const DISABLE_NAME = 'wocDisable';
const RESTART_NAME = 'wocRestart';
const RESTART_STATUS_NAME = 'wocRestartStatus';
const WIFI_NAME = 'wocWifi';
const WIFI_HINT_NAME = 'wocWifiHint';
const CP_COLOURS_NAME = 'wocCpColours';
const CP_SAME_VIEW_NAME = 'wocCpSameView';
const CP_SAME_VIEW_OFF_NAME = 'wocCpSameViewOff';
const LAYOUTS_PENDING_NAME = 'wocLayoutsPending';
const AA_STATUS_NAME = 'wocAaStatus';
const AA_ENABLE_NAME = 'wocAaEnable';
const AA_DISABLE_NAME = 'wocAaDisable';
const AA_ZOOM_NAME = 'wocAaZoom';
const AA_CARD_NAME = 'wocAaCard';
const CLUSTER_FULL_NAME = 'wocClusterFull';
const PACKED_NAME = 'wocPacked';
const GUIDE_NAME = 'wocGuide';
const TURN_CARD_NAME = 'wocTurnCard';
const CP_TURN_CARD_NAME = 'wocTurnCardCp';
const TURN_CARD_SIZE_NAME = 'wocTurnCardSize';
const TURN_CARD_SHOW_NAME = 'wocTurnCardShow';
const TURN_CARD_HINT_NAME = 'wocTurnCardHint';
const HEAD_GENERAL_NAME = 'wocHeadGeneral';
const HEAD_HUD_NAME = 'wocHeadHud';
const HUD_NAME = 'wocHud';
const HUD_KEEP_NAME = 'wocHudKeep';
const SHOW_ON_NAME = 'wocShowOn';
const THEME_NAME = 'wocTheme';
const PANEL_LAYOUT_NAME = 'wocPanelLayout';
const PANEL_LAYOUTS = ['stepped', 'full'];
const { THEMES } = require('./theme_effects.js');
const PROFILE_NAME = 'wocProfile';
const PROFILE_STATUS_NAME = 'wocProfileStatus';
const HUD_SIZE_NAME = 'wocHudSize';
const HUD_POS_NAME = 'wocHudPos';
const HUD_MOVE_NAMES = { left: 'wocHudLeft', right: 'wocHudRight', up: 'wocHudUp', down: 'wocHudDown' };
const HUD_CENTRE_NAME = 'wocHudCentre';
const CAPTURE_NAME = 'wocCapture';
const CAPTURE_STATUS = 'wocCaptureStatus';
const LOGS_NAME = 'wocLogs';
const LOGS_STATE = 'ST_OnlineApps_WazeClusterLogs';
const LOGS_SAVE = 'wocLogsSave';
const LOGS_STATUS = 'wocLogsStatus';
const PREVIEW_NAME = 'wocPreview';
const LOGS_PREVIEW = 'wocLogsPreview';
const LOGS_URL = 'wocLogsUrl';
const LOGS_ROW_NAMES = Array.from({ length: LOGS_ROWS }, (_, i) => `wocLogsRow${i + 1}`);
const DIAG_NAME = 'wocDiag';
const DIAG_STATE = 'ST_OnlineApps_WazeClusterDiag';
const DIAG_HEAD1 = 'wocDiagHead1';
const DIAG_HEAD2 = 'wocDiagHead2';
const GLPROBE_NAME = 'wocGlprobe';
const PANEL_TEST_STOP = 'wocPanelTestStop';
const PANEL_TEST_STATUS = 'wocPanelTestStatus';
const PANEL_TEST_MODES = ['off', 'A', 'B', 'C', 'D', 'E', 'F', 'G', 'H', 'I', 'J', 'K', 'L', 'M', 'N', 'O', 'P'];
const PANEL_TEST_CHOICES = PANEL_TEST_MODES.slice(1);
const panelTestName = (mode) => `wocPanelTest${mode}`;
const GLPROBE_RESULT = 'wocGlprobeResult';
const RESULT_STATE = 'ST_OnlineApps_WazeClusterResult';
const PERF_NAME = 'wocPerf';
const PERF_STATE = 'ST_OnlineApps_WazeClusterPerf';
const PERF_HEAD2 = 'wocPerfHead2';
/* Fixed mode uses the profile button for the independent frame rate. */
const PERF_HEAD0 = 'wocPerfHead0';
const PERF_PROFILE_NAME = 'wocPerfProfile';
const PERF_SCALE_NAME = 'wocPerfScale';
const PERF_SCALE_HINT = 'wocPerfScaleHint';
const PERF_PROFILE_HINT = 'wocPerfProfileHint';
/* A resolution (hundredths smaller) as the page names it, "1,25x" with the
 * language's decimal mark. */
function scaleLabel(scale, mark) {
    return String(scale / 100).replace('.', mark) + 'x';
}
/* the page's checkboxes, by the render's perf key, with their hints */
const PERF_BOXES = {
    adaptive: { name: 'wocPerfAdaptive', hint: 'wocPerfAdaptiveHint', text: () => t('Adaptive resolution'),
        says: () => t('Adjusts map detail to keep motion smooth') },
    gpu: { name: 'wocPerfGpu', hint: 'wocPerfGpuHint', text: () => t('Reduce on the GPU (experimental)'),
        says: (c) => c.perfGpuFailed() ? t('Off: it failed in this car; press to try again') :
            t('Reduces the map on the GPU, not the processor; turns itself off if it fails') },
    stats: { name: 'wocPerfStats', hint: 'wocPerfStatsHint', text: () => t('Stats for nerds in the bottom band'),
        says: () => t('fps and frame size in place of the ODO') }
};
const RESULT_HEAD = 'wocResultHead';
const RESULT_VERSIONS = 'wocResultVersions';
const RESULT_FEATURES = 'wocResultFeatures';
const RESULT_V_NAMES = VERSIONS.map((_, i) => `wocResultV${i + 1}`);
const RESULT_F_NAMES = FEATURES.map((_, i) => `wocResultF${i + 1}`);
const ROW_CHARS = 90;
const PRESS_DEDUPE_MS = 400;
const HIDE_SETTLE_MS = 800;
const LANG_INIT_WAIT_MS = 150;
const HMI_CONTEXT = ['de.bmw.infotainment.hmi.hmicontext.HMIContext', 'HMI_CID'];
const { t } = i18n;
const QR_DIR = path.join(fs.existsSync('/dev/shm') ? '/dev/shm' : os.tmpdir(),
    `robertn_waze_cluster_qr_${typeof process.getuid === 'function' ? process.getuid() : 'x'}`);

/* A line as one row: no line breaks, at most ROW_CHARS characters. */
function oneRow(line) {
    const flat = line.replace(/\s+/g, ' ');
    return flat.length > ROW_CHARS ? `${flat.slice(0, ROW_CHARS - 1)}…` : flat;
}

/* RHMI event values arrive as booleans, or as 1/0 on some HMIs. */
function isTrue(raw) {
    return raw === true || raw === 'true' || raw === 1 || raw === '1';
}

class WazeClusterApp extends OnlineApp {
    constructor() {
        super();
        this._state = null;
        this._rhmiReady = false;
        this._components = {};
        this._actionById = {};
        this._lastPress = {};
        this._focus = { name: SHOW_ON_NAME };
        this._logsFocus = CAPTURE_NAME;
        this._written = {};
        this._visible = false;
        this._pages = { main: false, logs: false, diag: false, result: false, perf: false };
        this._shownPage = 'main';   /* the page last shown, which shows again when the app does */
        this._hideTimer = null;
        this._panelTestTimer = null;
        this._panelTestSnapshot = '';
        this._qr = { url: undefined, file: null, next: Date.now(), chain: Promise.resolve() };
        this._sawForeground = false;
        this._shutdownPromise = null;
        this._control = new WazeClusterControl({ log: logger });
        this._control.on('change', () => this._render());
        this._logs = new LogsControl({ log: logger });
        this._logs.on('change', () => this._renderLogs());
        /* the map settings per driver profile, page shown or not */
        this._profiles = new ProfileSync({ control: this._control, log: logger, readProfile: sessionReader(someipBuilders, logger) });
        this._profiles.on('change', () => this._render());
        this._control.setWriteTarget(() => this._profiles.writeTarget(), (w) => this._profiles.confirmWrite(w),
            () => this._profiles.loading());
        /* the readouts over the map on the whole cluster (dashboard.js),
         * page shown or not */
        this._dashboard = new Dashboard({ control: this._control, log: logger, language: i18n.language,
            vehicle: new VehicleData({ someip: someipBuilders, log: logger, note: (line) => this._control.sendNote(line),
                sendAcc: (text) => this._control.sendAcc(text),
                edrive: new EdriveShare({ log: logger }) }) });
        if (!this._id8()) {
            this._dashboard.setTheme(this._control.theme());
            this._control.on('theme', (theme) => this._dashboard.setTheme(theme));
        }
        this._dashboardStarted = false;
        this._control.on('refused', () => this._profiles.load());
        this._control.patch.on('connect', () => this._profiles.load());

        this.on('initialized', () => {
            this._appInitialized()
                .catch((err) => logger.error(`robertn_waze_cluster init failed: ${err && err.message}`));
        });
        this.on('shutdown', (reason) => this._handleShutdown(reason));
        this.on('error', (err) => logger.warn(`OnlineApp error: ${err && err.message}`));
        this.on('entryPointExecute', (uuid) => this._onEntryPointExecute(uuid));
        this.on('changeVisibility', (data) => {
            if (data && data.visible === false) {
                this._setVisible(false);
            }
        });
    }

    /* iDrive 8: the oap-sdk keeps package.json as packageJson there, as _packageJson on iDrive 7. */
    _id8() {
        return !this._packageJson && !!this.packageJson;
    }

    /* Show on's choices in their order on the page: iDrive 8's cluster always
     * shows the map, so there the choice is the HUD map. */
    _shownOnChoices() {
        return this._id8() ? SHOWN_ON_ID8 : SHOWN_ON;
    }

    _appInitialized() {
        const pkg = this._packageJson || this.packageJson || {};
        logger.info(`robertn_waze_cluster ${this.getAppId()} v${pkg.version} starting`);
        this._profiles.start();
        if (!this._id8()) {
            try {
                this._dashboard.start();
                this._dashboardStarted = true;
            } catch (err) {
                logger.warn(`readouts failed to start: ${err && err.message}`);
            }
        }
        if (!this.rhmiApplication) {
            logger.info('no RhmiApplication for this start reason; initializing without a screen');
            return this.initialized();
        }
        const foregroundStart = this._startedForeground();
        const langReady = this._setupLanguage();
        return this._setupRhmi(langReady)
            .then(() => this._registerEntryPoints())
            .then(() => {
                // A foreground start declares itself ACTIVE before initialized()
                // reports the first app status, so the manager keeps it running.
                if (foregroundStart) {
                    this.registerActive();
                }
                return this.initialized();
            })
            .then(() => {
                if (foregroundStart) {
                    this._sawForeground = true;
                    this._setVisible(true);
                }
                const lastUuid = this.getLastExecutedEntryPointUuid &&
                    this.getLastExecutedEntryPointUuid();
                return lastUuid ? this._onEntryPointExecute(lastUuid) : undefined;
            });
    }

    _startedForeground() {
        const FOREGROUND_REASONS = ['ENTRY_POINT', 'LUM', 'BOOKMARK',
            'START_WIDGET', 'TRIGGER_HMI', 'SPEECH_COMMAND'];
        const data = this.getVisibilityData && this.getVisibilityData();
        const reason = (data && data.reason) || this.startReason;
        return FOREGROUND_REASONS.includes(reason);
    }

    /* ---- RHMI ---- */
    _setupRhmi(langReady) {
        const rhmi = this.rhmiApplication;
        this._state = rhmi.getByName(STATE_NAME);
        this._logsState = rhmi.getByName(LOGS_STATE);
        this._diagState = this._id8() ? null : rhmi.getByName(DIAG_STATE);
        this._resultState = this._id8() ? null : rhmi.getByName(RESULT_STATE);
        this._perfState = this._id8() ? null : rhmi.getByName(PERF_STATE);
        if (!this._state || !this._logsState || (!this._id8() && (!this._diagState || !this._resultState || !this._perfState))) {
            return Promise.reject(new Error('uiDescription lacks one or more required states'));
        }
        const names = [STATUS_NAME, MAP_NAME, RESTART_STATUS_NAME, ENABLE_NAME, DISABLE_NAME, WIFI_NAME, WIFI_HINT_NAME, LAYOUTS_PENDING_NAME, AA_STATUS_NAME,
            AA_ENABLE_NAME, AA_DISABLE_NAME, AA_ZOOM_NAME, AA_CARD_NAME,
            CP_COLOURS_NAME, CP_SAME_VIEW_NAME, CP_SAME_VIEW_OFF_NAME, RESTART_NAME, GUIDE_NAME, TURN_CARD_NAME, TURN_CARD_SHOW_NAME, TURN_CARD_HINT_NAME,
            HEAD_GENERAL_NAME, HEAD_HUD_NAME, SHOW_ON_NAME, PROFILE_NAME, PROFILE_STATUS_NAME, HUD_NAME, HUD_KEEP_NAME, HUD_SIZE_NAME, HUD_POS_NAME]
            .concat(Object.values(HUD_MOVE_NAMES), [HUD_CENTRE_NAME, CAPTURE_NAME, CAPTURE_STATUS,
                LOGS_NAME, LOGS_SAVE, LOGS_STATUS, LOGS_PREVIEW, LOGS_URL], LOGS_ROW_NAMES);
        if (!this._id8()) names.push(PREVIEW_NAME, THEME_NAME, PANEL_LAYOUT_NAME, CP_TURN_CARD_NAME, CLUSTER_FULL_NAME, PACKED_NAME,
            TURN_CARD_SIZE_NAME,
            DIAG_NAME, DIAG_HEAD1, DIAG_HEAD2, GLPROBE_NAME, PANEL_TEST_STOP, PANEL_TEST_STATUS,
            ...PANEL_TEST_CHOICES.map(panelTestName), GLPROBE_RESULT,
            RESULT_HEAD, RESULT_VERSIONS, RESULT_FEATURES, ...RESULT_V_NAMES, ...RESULT_F_NAMES,
            PERF_NAME, PERF_HEAD0, PERF_PROFILE_NAME, PERF_SCALE_NAME, PERF_SCALE_HINT, PERF_PROFILE_HINT, PERF_HEAD2,
            ...[].concat(...Object.values(PERF_BOXES).map((b) => [b.name, b.hint])));
        names.forEach((name) => { this._components[name] = rhmi.getByName(name); });
        const missing = names.filter((name) => !this._components[name]);
        if (missing.length) {
            return Promise.reject(new Error(`uiDescription lacks ${missing.join(', ')}`));
        }
        this._bind(ENABLE_NAME, () => this._control.enableMap());
        this._bind(DISABLE_NAME, () => this._control.disableMap());
        this._bind(AA_ENABLE_NAME, () => this._control.enableAa());
        this._bind(AA_DISABLE_NAME, () => this._control.disableAa());
        this._bind(AA_CARD_NAME, () => {
            /* as for the turn box: patchd's answer decides the tick */
            delete this._written[`selected:${AA_CARD_NAME}`];
            this._control.toggleCard();
        });
        if (!this._id8()) {
            this._bind(CLUSTER_FULL_NAME, () => {
                /* as for the turn card: patchd's answer decides the tick */
                delete this._written[`selected:${CLUSTER_FULL_NAME}`];
                this._control.toggleClusterSize();
            });
            this._bind(PACKED_NAME, () => {
                /* as for the cluster map size: patchd's answer decides the tick */
                delete this._written[`selected:${PACKED_NAME}`];
                this._control.togglePacked();
            });
        }
        this._bind(CP_SAME_VIEW_NAME, () => {
            /* as for the turn box: patchd's answer decides the tick */
            delete this._written[`selected:${CP_SAME_VIEW_NAME}`];
            this._control.toggleSameView();
        });
        this._bind(RESTART_NAME, () => this._control.requestRestart());
        this._bind(GUIDE_NAME, () => {
            /* the HMI ticks or unticks the box itself; the render's answer
             * decides what it shows */
            delete this._written[`selected:${GUIDE_NAME}`];
            this._control.toggleGuidance();
        });
        this._bind(TURN_CARD_SHOW_NAME, () => this._control.showTurnCardExample());
        this._bind(HUD_KEEP_NAME, () => {
            /* as for the turn box: the render's answer decides the tick */
            delete this._written[`selected:${HUD_KEEP_NAME}`];
            this._control.toggleHudKeep();
            this._render();
        });
        this._bind(PROFILE_NAME, () => {
            /* as for the turn box: patchd's answer decides the tick */
            delete this._written[`selected:${PROFILE_NAME}`];
            this._profiles.setOwn(!this._profiles.own);
            this._render();
        });
        // The SDK selects the item before the control can accept or refuse it.
        [[SHOW_ON_NAME, this._shownOnChoices(), (v) => this._control.showOn(v)], [THEME_NAME, THEMES, (v) => this._control.setTheme(v)],
            [PANEL_LAYOUT_NAME, PANEL_LAYOUTS, (v) => this._control.setPanelLayout(v)],
            [TURN_CARD_NAME, TURN_CARD_MODES, (v) => this._control.setTurnCard(v)],
            [CP_TURN_CARD_NAME, TURN_CARD_MODES, (v) => this._control.setTurnCard(v)],
            [CP_COLOURS_NAME, MAP_COLOURS, (v) => this._control.setMapColours(v)]]
            .filter(([name]) => (name !== CP_TURN_CARD_NAME && name !== THEME_NAME && name !== PANEL_LAYOUT_NAME) || !this._id8())
            .forEach(([name, values, set]) => this._components[name].on('action', (ev) => this._press(name, () => {
                delete this._written[`cell:${name}:SelectedItem`];
                set(values[ev && ev.row]);
                this._render();
            })));
        /* the SDK writes a slider's new step after telling it: the step it
         * shows is written again after that */
        [[TURN_CARD_SIZE_NAME, (step) => this._control.setTurnCardSizeStep(step)], [HUD_SIZE_NAME, (step) => this._control.setHudSizeStep(step)], [AA_ZOOM_NAME, (step) => this._control.setZoomStep(step)]]
            .filter(([name]) => name !== TURN_CARD_SIZE_NAME || !this._id8())
            .forEach(([name, set]) => this._components[name].on('changed', (step) => {
                if (step !== this._written[`cell:${name}:0:Value`]) {
                    logger.info(`SLIDER ${name} ${step}`);
                    delete this._written[`cell:${name}:0:Value`];
                    set(step);
                    setImmediate(() => this._render());
                }
            }));
        Object.keys(HUD_MOVE_NAMES).forEach((dir) => this._bind(HUD_MOVE_NAMES[dir], () => this._control.moveHud(dir)));
        this._bind(HUD_CENTRE_NAME, () => this._control.centreHud());
        this._bind(CAPTURE_NAME, () => this._control.capture());
        this._bind(LOGS_NAME, () => Promise.resolve(rhmi.openState(LOGS_STATE))
            .catch((err) => logger.warn(`openState ${LOGS_STATE} failed: ${err && err.message}`)));
        this._bind(LOGS_SAVE, () => this._logs.save());
        if (!this._id8()) {
            /* the Diagnostics page: the shader test on the head unit (glprobe.js);
             * temporary panel tests while Diagnostics is visible */
            this._bind(DIAG_NAME, () => Promise.resolve(rhmi.openState(DIAG_STATE))
                .catch((err) => logger.warn(`openState ${DIAG_STATE} failed: ${err && err.message}`)));
            this._bind(GLPROBE_NAME, () => this._control.startGlprobe());
            const choosePanelTest = (mode) => {
                if (this._shutdownPromise || !this._pages.diag) return;
                this._dashboard.setPanelTest(mode, 'Diagnostics selection');
                this._panelTestSnapshot = '';
                this._renderDiag();
            };
            this._bind(PANEL_TEST_STOP, () => choosePanelTest('off'));
            PANEL_TEST_CHOICES.forEach((mode) => this._bind(panelTestName(mode), () => choosePanelTest(mode)));
            this._bind(PERF_NAME, () => Promise.resolve(rhmi.openState(PERF_STATE))
                .catch((err) => logger.warn(`openState ${PERF_STATE} failed: ${err && err.message}`)));
            this._bind(PERF_PROFILE_NAME, () => {
                this._control.nextPerfProfile();
                this._render();
            });
            this._bind(PERF_SCALE_NAME, () => {
                this._control.nextPerfScale();
                this._render();
            });
            Object.keys(PERF_BOXES).forEach((key) => this._bind(PERF_BOXES[key].name, () => {
                delete this._written[`selected:${PERF_BOXES[key].name}`];
                this._control.togglePerf(key);
                this._render();
            }));
            this._bind(GLPROBE_RESULT, () => {
                if (this._control.glprobe.hasResult()) {
                    Promise.resolve(rhmi.openState(RESULT_STATE))
                        .catch((err) => logger.warn(`openState ${RESULT_STATE} failed: ${err && err.message}`));
                }
            });
            this._bindFocus(Object.keys(MAIN), (name, row) => {
                this._focus = { name, row };
                this._renderPreview();
            });
            this._bindFocus([CAPTURE_NAME, LOGS_SAVE, LOGS_URL].concat(LOGS_ROW_NAMES), (name) => {
                this._logsFocus = name;
                this._renderLogsPreview();
            });
        }
        // Presses also arrive as the application's raw 'userEvent'; both paths
        // land in _press, which keeps a press delivered twice to one.
        rhmi.on('userEvent', (ev) => {
            const entry = ev && ev.eventType === 'ACTION' && this._actionById[Number(ev.sourceId)];
            if (entry) {
                this._press(entry.name, entry.handler);
            }
        });
        rhmi.on('applicationStackChanged', (stack) => {
            // The app holds the foreground while the stack has a ROOT_APP slot;
            // the empty stack seen during startup is ignored.
            const keys = stack && typeof stack === 'object' ? Object.keys(stack) : [];
            if (!keys.length) {
                return;
            }
            if (Object.prototype.hasOwnProperty.call(stack, 'ROOT_APP')) {
                this._sawForeground = true;
                this._setVisible(true);
            } else if (this._sawForeground) {
                this._setVisible(false);
            }
        });
        rhmi.on('restoreHmi', () => {
            logger.info('RESTORE_HMI: re-pushing page content');
            this._written = {};
            this._qr.url = undefined;
            this._render();
            this._renderLogs();
        });
        this._state.on('visible', (event) => this._pageVisible('main', isTrue(event && event.visible)));
        this._logsState.on('visible', (event) => this._pageVisible('logs', isTrue(event && event.visible)));
        if (!this._id8()) {
            this._diagState.on('visible', (event) => this._pageVisible('diag', isTrue(event && event.visible)));
            this._resultState.on('visible', (event) => this._pageVisible('result', isTrue(event && event.visible)));
            this._perfState.on('visible', (event) => this._pageVisible('perf', isTrue(event && event.visible)));
        }
        this._removeStaleQr();
        const waitLang = langReady ? Promise.race([langReady, new Promise((resolve) => {
            const tm = setTimeout(resolve, LANG_INIT_WAIT_MS);
            if (tm.unref) {
                tm.unref();
            }
        })]) : Promise.resolve();
        const states = [this._state, this._logsState];
        if (!this._id8()) states.push(this._diagState, this._resultState, this._perfState);
        return Promise.all(states.map((state) => state.updateResources()).concat(waitLang)).then(() => {
            logger.info(`page ready: ${names.length} components found`);
            this._rhmiReady = true;
            this._render();
            this._renderLogs();
        });
    }

    /* The words follow the HMI's display language: read at start and on
     * each change; English until then, and without it. Never holds up the
     * start. */
    _setupLanguage() {
        logger.info(`languages: en ${i18n.codes().join(' ')}`);
        const [iface, instance] = HMI_CONTEXT;
        let proxy;
        return Promise.resolve()
            .then(() => someipBuilders.buildTypedProxy(iface, instance))
            .then((p) => { proxy = p; return proxy.init(); })
            .then(() => proxy.waitUntilAvailable())
            .then(() => proxy.currentDisplayLanguage.subscribe((v) => this._displayLanguage(v)))
            .then(() => proxy.currentDisplayLanguage.getValue())
            .then((v) => this._displayLanguage(v))
            .catch((err) => logger.warn(`display language unavailable from ${iface}: ${err && err.message}`));
    }

    _displayLanguage(value) {
        if (i18n.setHmiLanguage(value)) {
            logger.info(`display language ${value}: ${i18n.language()}`);
            if (this._rhmiReady) {
                this._render();
                this._renderLogs();
            }
        }
    }

    _bindFocus(names, show) {
        names.forEach((name) => this._components[name].on('focus', ({ row, value }) => {
            // Only value lists signal focus by row. Other controls also send
            // row 0 while the HMI lays out the page, even when hidden.
            if (this._written[`visible:${name}`] === false) return;
            const list = MAIN[name] && MAIN[name].choices;
            if (isTrue(value) || (list && value == null && row != null)) {
                show(name, row);
            }
        }));
    }

    _bind(name, handler) {
        const comp = this._components[name];
        let id = null;
        try {
            id = comp.getId();
        } catch (e) {
            id = null;
        }
        if (id !== null) {
            this._actionById[Number(id)] = { name, handler };
        }
        logger.info(`BIND OK: ${name} (id ${id})`);
        comp.on('action', () => this._press(name, handler));
    }

    _press(name, handler) {
        const now = Date.now();
        if (now - (this._lastPress[name] || 0) < PRESS_DEDUPE_MS) {
            return;
        }
        this._lastPress[name] = now;
        logger.info(`BUTTON ACTION ${name}`);
        try {
            handler();
        } catch (err) {
            logger.warn(`${name} failed: ${err && err.message}`);
        }
    }

    /* The app manager inserts the public tile from application.json, with its
     * name and icon from the manager's own bundles, and hands it to the app at
     * start; the SDK emits 'entryPointExecute' on a tap. The app leaves the
     * name and icon alone: its own bundles end with its process, and a tile
     * pointing at them shows no name once the manager stops the app. */
    _registerEntryPoints() {
        const descriptions = (this.appDescription &&
            this.appDescription.application.entryPoints) || [];
        const ours = this.getEntryPoints().find(
            (ep) => descriptions.some((d) => d.uuid === ep.getDescription().uuid));
        if (!ours) {
            return Promise.reject(new Error('no entry point handed over by the manager'));
        }
        const description = ours.getDescription();
        return ours.init()
            .then(() => this.rhmiApplication.mapEntryState(description.uuid, this._state))
            .then(() => ours.setAvailability('ENABLED'))
            .then(() => logger.info(`entry point ${description.name} ENABLED`));
    }

    _onEntryPointExecute(uuid) {
        if (this._shutdownPromise || !this.rhmiApplication || !uuid) {
            return Promise.resolve();
        }
        this._sawForeground = true;
        /* the tile opens the main page, whichever page the app was left on;
         * its stack change may have come first and opened the Logs page's socket */
        this._shownPage = 'main';
        this._pages.logs = false;
        this._logs.close();
        this._setVisible(true);
        return Promise.resolve(this.rhmiApplication.openEntryState(uuid))
            .catch((err) => logger.warn(`openEntryState failed: ${err && err.message}`));
    }

    /* ---- visibility ---- */
    /* One page shown or hidden. The logs socket follows the Logs page; the
     * app counts as hidden once no page has shown for HIDE_SETTLE_MS. */
    _pageVisible(page, visible) {
        if (this._shutdownPromise) {
            return;
        }
        this._pages[page] = visible;
        if (visible) {
            this._shownPage = page;
        }
        if (page === 'diag') {
            if (visible) this._startPanelTestWatch();
            else this._stopPanelTestWatch(true);
        }
        if (page === 'logs') {
            if (visible) {
                this._logs.open();
                this._renderLogs();
            } else {
                this._logs.close();
            }
        }
        clearTimeout(this._hideTimer);
        this._hideTimer = null;
        if (visible) {
            const wasVisible = this._visible;
            this._sawForeground = true;
            this._setVisible(true);
            if (this._control.connectedPatch() && !this._profiles.loading() && (page === 'main' || !wasVisible)) {
                this._profiles.load();
            }
        } else if (!Object.values(this._pages).some((shown) => shown)) {
            this._hideTimer = setTimeout(() => {
                this._hideTimer = null;
                this._setVisible(false);
            }, HIDE_SETTLE_MS);
        }
    }

    _setVisible(visible) {
        if (!visible) {
            this._stopPanelTestWatch(true);
            this._pages = { main: false, logs: false, diag: false, result: false, perf: false };
            this._logs.close();
        }
        if (this._shutdownPromise || this._visible === visible) {
            return;
        }
        this._visible = visible;
        logger.info(`page ${visible ? 'visible' : 'hidden'}`);
        this._reportVisibilityStatus(visible);
        if (visible) {
            this._control.open();
            /* back from an overlay or another app on the Logs page, which
             * says nothing of its own */
            if (this._shownPage === 'logs') {
                this._pages.logs = true;
                this._logs.open();
                this._renderLogs();
            }
        } else {
            this._control.close();
        }
    }

    _reportVisibilityStatus(visible) {
        if (!this._initialized || !this._appStatusService) {
            return;
        }
        const reports = visible ?
            [this.registerActive(), this.registerHmiVisible()] :
            [this.unregisterHmiVisible(), this.registerInactive()];
        reports.forEach((report) => Promise.resolve(report).catch((err) =>
            logger.warn(`app status report failed: ${err && err.message}`)));
    }

    /* ---- rendering ---- */
    /* Writes text into a component's row unless it already shows it. */
    _write(name, text) {
        if (this._written[name] !== text) {
            this._written[name] = text;
            Promise.resolve(this._components[name].setValue(0, 'Text', text, 'Text'))
                .catch((err) => logger.warn(`${name} render failed: ${err && err.message}`));
        }
    }

    /* Writes a cell unless it already holds that value: a cell of the
     * component's (row null) or of its row. The slider's value goes through
     * the slider's own setStepValue, which keeps its step in step with it. */
    _writeCell(name, cell, value, type, row) {
        const key = `cell:${name}:${row == null ? '' : `${row}:`}${cell}`;
        if (this._written[key] !== value) {
            this._written[key] = value;
            const comp = this._components[name];
            Promise.resolve(cell === 'Value' && comp.setStepValue ? comp.setStepValue(value)
                : row == null ? comp.setValue(cell, value, type) : comp.setValue(row, cell, value, type))
                .catch((err) => logger.warn(`${name} ${cell} failed: ${err && err.message}`));
        }
    }

    _selectedRow(name) {
        const c = this._control;
        if (name === SHOW_ON_NAME) return this._shownOnChoices().indexOf(c.shownOn());
        if (name === THEME_NAME) return THEMES.indexOf(c.theme());
        if (name === PANEL_LAYOUT_NAME) return PANEL_LAYOUTS.indexOf(c.panelLayout());
        if (name === CP_COLOURS_NAME) return MAP_COLOURS.indexOf(c.mapColours());
        return TURN_CARD_MODES.indexOf(c.turnCard());
    }

    // ItemSelectionText is the line below the heading when the list is closed.
    _writeValueList(name, header) {
        const index = this._selectedRow(name);
        this._writeCell(name, 'HeaderText', header, 'Text');
        const selected = Math.max(index, 0);
        const key = `cell:${name}:${selected}:ItemText`;
        const previous = this._written[key];
        const choices = MAIN[name].choices;
        const items = name === SHOW_ON_NAME && this._id8() ? SHOWN_ON_ID8.map((v) => choices[SHOWN_ON.indexOf(v)]) : choices;
        items.forEach((choice, row) => {
            const item = row === 0 && index < 0 ? '—' : t(choice.label);
            this._writeCell(name, 'ItemText', item, 'Text', row);
            if (!this._id8()) this._writeCell(name, 'ItemSelectionText', item, 'Text', row);
        });
        // Hmi8 refreshes the closed label only when the selection is written.
        if (this._id8() && previous !== this._written[key]) delete this._written[`cell:${name}:SelectedItem`];
        this._writeCell(name, 'SelectedItem', selected, 'UInt');
    }

    _writePanelTest() {
        const mode = this._dashboard.panelTest();
        const canStart = this._dashboard.canPanelTest();
        const canLegacyStart = this._dashboard.canLegacyPanelTest ? this._dashboard.canLegacyPanelTest() : canStart;
        const canSceneStart = (choice) => this._dashboard.canSceneTest ? this._dashboard.canSceneTest(choice) : false;
        const labels = {
            A: t('A · Current rendering'), B: t('B · Native gear window'),
            C: t('C · Entire bottom strip open'), D: t('D · Map in right rectangle'),
            E: t('E · Right test pattern'), F: t('F · Pattern + gear window'),
            G: t('G · Keep strip from y = 646'), H: t('H · Stepped strip at y = 646'),
            I: t('I · Keep strip from y = 624'), J: t('J · Centre map 1088 × 480'),
            K: t('K · No map, strip at y = 646'), L: t('L · Battery and range in card'),
            M: t('M · H + left custom strip + pattern'), N: t('N · H + side strips/gear zone + pattern'),
            O: t('O · H + full custom strip/gear window + pattern'),
            P: t('P · Reset 1920 × 720 + normal strip + pattern')
        };
        PANEL_TEST_CHOICES.forEach((choice) => {
            const name = panelTestName(choice);
            this._write(name, labels[choice] + (mode === choice ? ` · ${t('On')}` : ''));
            this._setEnabled(name, choice <= 'F' ? canLegacyStart : canSceneStart(choice));
        });
        /* An active test must remain stoppable even if the car moves or the
         * live panel disappears before the dashboard's next safety check. */
        this._write(PANEL_TEST_STOP, t('Stop test'));
        this._setEnabled(PANEL_TEST_STOP, mode !== 'off');
        const preparing = this._dashboard.preparingPanelTest && this._dashboard.preparingPanelTest();
        this._write(PANEL_TEST_STATUS, preparing ? mode + ' · ' + t('Starting…') : mode !== 'off' ?
            t('Test {0} active; choose Stop test', mode) : canStart || PANEL_TEST_CHOICES.some((choice) =>
                choice > 'F' && canSceneStart(choice)) ?
                t('Choose A–P; each test stops automatically after 60 seconds') :
                t('Available only with the full-screen map shown, car stopped in P'));
    }

    _startPanelTestWatch() {
        if (this._panelTestTimer) return;
        this._panelTestSnapshot = '';
        const update = () => {
            if (this._shutdownPromise || !this._pages.diag) return;
            const scene = this._dashboard.canSceneTest ? PANEL_TEST_CHOICES.slice(6)
                .map((choice) => this._dashboard.canSceneTest(choice) ? choice : '').join('') : '';
            const preparing = this._dashboard.preparingPanelTest ? this._dashboard.preparingPanelTest() : false;
            const legacy = this._dashboard.canLegacyPanelTest ? this._dashboard.canLegacyPanelTest() : this._dashboard.canPanelTest();
            const snapshot = `${this._dashboard.panelTest()}:${this._dashboard.canPanelTest()}:${legacy}:${scene}:${preparing}`;
            if (snapshot !== this._panelTestSnapshot) {
                this._panelTestSnapshot = snapshot;
                this._renderDiag();
            }
        };
        update();
        this._panelTestTimer = setInterval(update, 250);
        if (this._panelTestTimer.unref) this._panelTestTimer.unref();
    }

    _stopPanelTestWatch(reset) {
        clearInterval(this._panelTestTimer);
        this._panelTestTimer = null;
        this._panelTestSnapshot = '';
        if (reset && this._dashboard.panelTest() !== 'off') {
            this._dashboard.setPanelTest('off', 'left Diagnostics');
        }
    }

    // iDrive can retain a blank, focusable row when a value list shrinks.
    // Swap two fixed lists so a phone change never resizes an open list.
    _writeTurnCard() {
        const cp = this._control.hasPhoneCard();
        const active = cp ? CP_TURN_CARD_NAME : TURN_CARD_NAME;
        const hidden = cp ? TURN_CARD_NAME : CP_TURN_CARD_NAME;
        this._writeValueList(active, t('Turn card'));
        this._setEnabled(active, this._control.canSetTurnCard());
        this._setVisibleComp(active, true);
        this._setVisibleComp(hidden, false);
        if (this._focus.name === hidden) this._focus = { name: active };
    }

    /* Enables a component unless it already holds that state (the
     * value list and the slider have no setEnabled, only the property). */
    _setEnabled(name, enabled) {
        const key = `enabled:${name}`;
        if (this._written[key] !== enabled) {
            this._written[key] = enabled;
            const comp = this._components[name];
            Promise.resolve(comp.setEnabled ? comp.setEnabled(enabled) : comp.setProperty('Enabled', enabled ? 1 : 0, 'UInt'))
                .catch((err) => logger.warn(`${name} enable failed: ${err && err.message}`));
        }
    }

    /* Shows or hides a component unless it already holds that state. */
    _setVisibleComp(name, visible) {
        const key = `visible:${name}`;
        if (this._written[key] !== visible) {
            this._written[key] = visible;
            const comp = this._components[name];
            Promise.resolve(comp.setVisible ? comp.setVisible(visible) : comp.setProperty('Visible', visible ? 1 : 0, 'UInt'))
                .catch((err) => logger.warn(`${name} visibility failed: ${err && err.message}`));
        }
    }

    /* Ticks or unticks a checkbox unless it already holds that state. */
    _setSelected(name, selected) {
        const key = `selected:${name}`;
        if (this._written[key] !== selected) {
            this._written[key] = selected;
            Promise.resolve(this._components[name].setValue(0, 'eParam_RowSelected', selected, 'Bool'))
                .catch((err) => logger.warn(`${name} select failed: ${err && err.message}`));
        }
    }

    _render() {
        if (!this._state || this._shutdownPromise) {
            return;
        }
        const c = this._control;
        [[ENABLE_NAME, t('Patch')], [DISABLE_NAME, t('Remove patch')], [AA_ENABLE_NAME, t('Patch')], [AA_DISABLE_NAME, t('Remove patch')],
            [HEAD_GENERAL_NAME, t('General')], [LOGS_NAME, t('Logs')],
            [HEAD_HUD_NAME, t('Head-up display')],
            [HUD_MOVE_NAMES.left, t('Move left')], [HUD_MOVE_NAMES.right, t('Move right')], [HUD_MOVE_NAMES.up, t('Move up')],
            [HUD_MOVE_NAMES.down, t('Move down')], [HUD_CENTRE_NAME, t('Centre')],
            [RESTART_NAME, t('Restart head unit')]].forEach(([name, text]) => this._write(name, text));
        this._write(STATUS_NAME, c.statusText());
        this._write(MAP_NAME, c.mapText());
        this._write(AA_STATUS_NAME, c.aaStatusText());
        /* the zoom slider: a step for each of patchd's densities, empty
         * while there is no density */
        const zoomSteps = c.zoomSteps();
        if (zoomSteps !== null) {
            this._writeCell(AA_ZOOM_NAME, 'MaxValue', zoomSteps, 'SInt', 0);
            this._writeCell(AA_ZOOM_NAME, 'NumberOfSteps', zoomSteps, 'SInt', 0);
        }
        this._writeCell(AA_ZOOM_NAME, 'TextDescription', c.zoomText(), 'Text', 0);
        this._writeCell(AA_ZOOM_NAME, 'Value', c.zoomStep() === null ? 0 : c.zoomStep(), 'SInt', 0);
        this._write(AA_CARD_NAME, c.cardText());
        this._setSelected(AA_CARD_NAME, c.cardHidden());
        if (!this._id8()) {
            this._writeValueList(THEME_NAME, t('Panel theme'));
            this._setEnabled(THEME_NAME, c.canSetTheme());
            this._writeValueList(PANEL_LAYOUT_NAME, t('Bottom band'));
            this._setEnabled(PANEL_LAYOUT_NAME, c.canSetPanelLayout());
            this._write(CLUSTER_FULL_NAME, c.clusterSizeText());
            this._setSelected(CLUSTER_FULL_NAME, c.clusterSize() === 'full');
            this._write(PACKED_NAME, c.packedText());
            this._setSelected(PACKED_NAME, c.packed() === 'on');
            this._writeValueList(CP_COLOURS_NAME, t('Cluster map colours'));
        }
        this._write(CP_SAME_VIEW_NAME, c.sameViewText());
        this._setSelected(CP_SAME_VIEW_NAME, c.sameView() === true);
        const sameViewOff = c.sameViewDroppedText();
        this._write(CP_SAME_VIEW_OFF_NAME, sameViewOff);
        this._setVisibleComp(CP_SAME_VIEW_OFF_NAME, sameViewOff !== '');
        this._write(CAPTURE_NAME, c.captureButtonText());
        this._write(CAPTURE_STATUS, c.captureText());
        const enabled = [[ENABLE_NAME, c.canEnable()], [DISABLE_NAME, c.canDisable()],
            [AA_ENABLE_NAME, c.canEnableAa()], [AA_DISABLE_NAME, c.canDisableAa()],
            [AA_ZOOM_NAME, c.canZoom()],
            [AA_CARD_NAME, c.canToggleCard()], [CP_COLOURS_NAME, c.canSetCarplayView()],
            [CP_SAME_VIEW_NAME, c.canSetCarplayView()], [CAPTURE_NAME, c.canCapture()], [RESTART_NAME, c.canRestart()]];
        if (!this._id8()) enabled.push([CLUSTER_FULL_NAME, c.canSetClusterSize()], [PACKED_NAME, c.canSetPacked()]);
        enabled.forEach(([name, canUse]) => this._setEnabled(name, canUse));
        const restartText = c.restartText();
        this._setVisibleComp(RESTART_NAME, c.restartNeeded() || c.restartRequested());
        this._write(RESTART_STATUS_NAME, restartText);
        this._setVisibleComp(RESTART_STATUS_NAME, restartText !== '');
        const wifi = c.wifiText(), hint = c.wifiHint();
        this._write(WIFI_NAME, wifi);
        this._setVisibleComp(WIFI_NAME, wifi !== '');
        this._write(WIFI_HINT_NAME, hint);
        this._setVisibleComp(WIFI_HINT_NAME, hint !== '');
        const layoutsPending = this._id8() ? '' : c.layoutsPendingText();
        this._write(LAYOUTS_PENDING_NAME, layoutsPending);
        this._setVisibleComp(LAYOUTS_PENDING_NAME, layoutsPending !== '');
        const hide = c.hideGuidance();
        const unavailable = c.guidanceUnavailable();
        this._writeValueList(SHOW_ON_NAME, t('Show on'));
        this._setEnabled(SHOW_ON_NAME, c.canChooseShownOn());
        const profiles = this._profiles;
        this._write(PROFILE_NAME, t('Own settings for this driver'));
        this._setSelected(PROFILE_NAME, profiles.ownShown());
        this._setEnabled(PROFILE_NAME, profiles.canChooseOwn());
        const unreadable = c.ownSettings === true && profiles.unreadable();
        this._write(PROFILE_STATUS_NAME, unreadable ? t("Driver profile can't be read") : '');
        this._setVisibleComp(PROFILE_STATUS_NAME, unreadable);
        /* the turn box's hold follows the map on the cluster */
        this._setEnabled(GUIDE_NAME, hide !== null && !unavailable && c.clusterOn() !== false);
        this._write(GUIDE_NAME, t("Hide BMW's turn box"));
        this._setSelected(GUIDE_NAME, !!hide && !unavailable);
        if (this._id8()) {
            [TURN_CARD_NAME, CP_COLOURS_NAME, CP_SAME_VIEW_NAME, AA_ENABLE_NAME, AA_DISABLE_NAME, AA_ZOOM_NAME, AA_CARD_NAME]
                .forEach((name) => this._setVisibleComp(name, false));
        } else {
            this._writeTurnCard();
            this._writeCell(TURN_CARD_SIZE_NAME, 'TextDescription', c.turnCardSizeText(), 'Text', 0);
            const sizeStep = c.turnCardSizeStep();
            if (sizeStep !== null) this._writeCell(TURN_CARD_SIZE_NAME, 'Value', sizeStep, 'SInt', 0);
            this._setVisibleComp(TURN_CARD_SIZE_NAME, sizeStep !== null && ['top', 'bottom'].includes(c.turnCard()));
            this._setEnabled(TURN_CARD_SIZE_NAME, c.canSetTurnCardSize());
        }
        this._write(TURN_CARD_SHOW_NAME, t('Show an example'));
        this._setVisibleComp(TURN_CARD_SHOW_NAME, !this._id8() && c.turnCard() !== 'phone');
        this._setEnabled(TURN_CARD_SHOW_NAME, c.canShowTurnCardExample());
        const cardHint = c.turnCardHint();
        this._write(TURN_CARD_HINT_NAME, cardHint);
        this._setVisibleComp(TURN_CARD_HINT_NAME, cardHint !== '');
        this._write(HUD_NAME, c.hudText());
        this._write(HUD_KEEP_NAME, t("Keep HUD map over BMW's pop-ups"));
        this._setSelected(HUD_KEEP_NAME, c.hudKeepShown() === true);
        this._setEnabled(HUD_KEEP_NAME, c.canKeepHud());
        /* the size slider and the place buttons: greyed while the HUD is off
         * or disabled (the HMI greys no label) */
        const adjust = c.canChangeHudSize();
        this._writeCell(HUD_SIZE_NAME, 'TextDescription', c.hudSizeText(), 'Text', 0);
        if (c.hudSizeStep() !== null) {
            this._writeCell(HUD_SIZE_NAME, 'Value', c.hudSizeStep(), 'SInt', 0);
        }
        this._setEnabled(HUD_SIZE_NAME, adjust);
        this._write(HUD_POS_NAME, c.hudPositionText());
        Object.values(HUD_MOVE_NAMES).forEach((n) => this._setEnabled(n, adjust));
        this._setEnabled(HUD_CENTRE_NAME, c.canCentreHud());
        if (!this._id8()) {
            this._renderDiag();
            this._renderPerf();
        }
        this._renderPreview();
        this._renderLogsPreview();
    }

    /* The Map performance page, from the render's status: each box as it
     * says, greyed while it says nothing; the profile button sets the
     * fixed rate when adaptation is off and the service supports it. */
    _renderPerf() {
        const c = this._control;
        this._write(PERF_NAME, t('Map performance ›'));
        const mark = decimalMark(i18n.language());
        const scale = c.perfScale();
        this._write(PERF_HEAD0, t('Map resolution'));
        const profile = c.perfProfile();
        const profiles = [t('Quality'), t('Balanced'), t('Performance')];
        const adaptive = c.perf('adaptive') === true;
        const manual = !adaptive && c.fixedFps() !== null;
        const label = manual ? `${c.fixedFps()} fps` : profile === null ? '—' :
            `${profiles[profile]} · ${[20, 25, 30][profile]} fps · ≤ ${scaleLabel([125, 150, 200][profile], mark)}`;
        this._write(PERF_PROFILE_NAME, t('Profile: {0}', label));
        this._setEnabled(PERF_PROFILE_NAME, c.canSetPerfProfile());
        this._write(PERF_PROFILE_HINT, adaptive ?
            t('{0} · {1} · {2}; press to change', ...profiles) : manual ?
                t('{0} · {1} · {2} · {3}; press to change', '20 fps', '24 fps', '25 fps', '30 fps') :
                t('Only with adaptive resolution on'));
        // The service rounds the 1920 x 720 source down to multiples of eight.
        const pixels = (n) => Math.floor(n * 100 / (scale * 8)) * 8;
        const size = manual && scale ? ` · ${pixels(1920)}×${pixels(720)}` : '';
        this._write(PERF_SCALE_NAME, t('Fixed resolution: {0}', scale === null ? '—' : scaleLabel(scale, mark) + size));
        this._setEnabled(PERF_SCALE_NAME, c.canSetPerfScale());
        this._write(PERF_SCALE_HINT, adaptive ? t('Only with adaptive resolution off') :
            manual ? c.perfScales().map((s) => scaleLabel(s, mark)).join(' · ') :
            t('{0} sharp · {1} · {2} · {3} lighter and smoother; press to change',
                ...[100, 125, 150, 200].map((s) => scaleLabel(s, mark))));
        this._write(PERF_HEAD2, t('Statistics'));
        Object.keys(PERF_BOXES).forEach((key) => {
            const b = PERF_BOXES[key];
            this._write(b.name, b.text());
            this._write(b.hint, b.says(c));
            this._setSelected(b.name, c.perf(key) === true);
            this._setEnabled(b.name, c.canSetPerf(key));
        });
    }

    /* The Diagnostics and Result pages, from the control's shader test. */
    _renderDiag() {
        const c = this._control;
        const probe = c.glprobe;
        this._write(DIAG_NAME, t('Diagnostics'));
        this._write(DIAG_HEAD1, t('Step 1: on the head unit (no risk, nothing shows on the cluster)'));
        this._write(GLPROBE_NAME, t('Test what RAMSES accepts'));
        this._setEnabled(GLPROBE_NAME, c.canGlprobe());
        this._write(DIAG_HEAD2, t('Step 2: on the cluster (car parked; the cluster may flicker)'));
        this._writePanelTest();
        this._write(GLPROBE_RESULT, oneRow(c.glprobeText()));
        this._setEnabled(GLPROBE_RESULT, probe.hasResult());
        this._write(RESULT_HEAD, oneRow(probe.headText()));
        this._write(RESULT_VERSIONS, t('Versions'));
        this._write(RESULT_FEATURES, t('Features'));
        probe.versionRows().forEach((text, i) => this._write(RESULT_V_NAMES[i], oneRow(text)));
        probe.featureRows().forEach((text, i) => this._write(RESULT_F_NAMES[i], oneRow(text)));
    }

    _hint(name) {
        const c = this._control;
        if (name.startsWith('wocHud')) {
            if (c.hudOn() === false) {
                return HINTS.hud;
            }
            if (c.hudDisabled()) {
                return HINTS.hudDisabled;
            }
        }
        if ([GUIDE_NAME, TURN_CARD_NAME, CP_TURN_CARD_NAME, TURN_CARD_SIZE_NAME, TURN_CARD_SHOW_NAME].includes(name) && c.clusterOn() === false) {
            return HINTS.cluster;
        }
        if (name === TURN_CARD_SHOW_NAME && c.turnCard() === 'off') {
            return HINTS.example;
        }
        if ((name === CP_COLOURS_NAME || name === CP_SAME_VIEW_NAME) && !c.canSetCarplayView()) {
            return HINTS.carplay;
        }
        if ((name === AA_ZOOM_NAME || name === AA_CARD_NAME) && !c.busy() && !c.aaSettingsAvailable()) {
            return c.canEnableAa() ? HINTS.aaPatch : HINTS.aaStatus;
        }
        return null;
    }

    _renderPreview() {
        if (this._id8()) return;
        const { name, row } = this._focus;
        const item = MAIN[name];
        // Opening a list need not send a new focus event for its saved row.
        // The header's row (UINT_MAX) and the initial highlight share a preview.
        const choice = item.choices && (item.choices[row] || item.choices[this._selectedRow(name)]);
        const { image, text: caption } = choice || item;
        const text = this._hint(name) || caption;
        this._writeCell(PREVIEW_NAME, 'Description', t(text), 'Text', 0);
        this._writeCell(PREVIEW_NAME, 'Illustration', 'preview-' + image + '.png', 'ResourceId', 0);
    }

    _renderLogsPreview() {
        if (this._id8()) return;
        let text;
        if (this._logsFocus === CAPTURE_NAME) {
            const c = this._control;
            text = c.capturing() ? LOGS.stop : c.captureState.error ? LOGS.failed : LOGS.capture;
        } else if (this._logsFocus === LOGS_SAVE) {
            text = LOGS.save;
        } else {
            text = this._logs.url() ? LOGS.download : LOGS.hotspot;
        }
        this._writeCell(LOGS_PREVIEW, 'Description', t(text), 'Text', 0);
    }

    _renderLogs() {
        if (!this._logsState || this._shutdownPromise) {
            return;
        }
        this._write(LOGS_SAVE, t('Save logs'));
        this._write(LOGS_STATUS, this._logs.statusText());
        this._write(LOGS_URL, this._logs.urlText());
        this._setEnabled(LOGS_SAVE, this._logs.canSave());
        const rows = this._logs.rows();
        LOGS_ROW_NAMES.forEach((name, i) => {
            this._write(name, oneRow(rows[i]));
            this._setVisibleComp(name, !!rows[i]);
        });
        this._renderLogsPreview();
        this._showQr(this._logs.url());
    }

    // A code belongs to one download address. Serialise replacements because
    // the HMI can still be reading a file until its replacement is flushed.
    _showQr(url) {
        const qr = this._qr;
        if (qr.url === url) {
            return;
        }
        qr.url = url;
        qr.chain = qr.chain.then(() => this._replaceQr(url)).catch((err) => {
            if (qr.url === url) {
                qr.url = undefined;
            }
            logger.warn(`QR code failed: ${err && err.message}`);
        });
    }

    async _replaceQr(url) {
        const qr = this._qr;
        if (this._shutdownPromise || qr.url !== url) {
            return;
        }
        const rhmi = this.rhmiApplication;
        const bundle = rhmi.getResourceBundle();
        const show = async (image) => {
            await this._components[LOGS_PREVIEW].setValue(0, this._id8() ? 'Graphic' : 'Illustration', image, 'ResourceId');
            await rhmi.flush();
        };
        // A missing hotspot or a failed registration must never leave a
        // scannable code for an expired address on the page.
        if (qr.file || !url) {
            await show('preview-logs.png');
            if (qr.file) {
                await this._retireQr(bundle, qr.file);
                qr.file = null;
            }
        }
        if (!url || this._shutdownPromise || qr.url !== url) {
            return;
        }
        const file = this._writeQr(url);
        try {
            await bundle.createResourceHandles([file]);
            if (!this._shutdownPromise && qr.url === url) {
                await show(file);
                qr.file = file;
            }
        } finally {
            if (qr.file !== file) {
                await this._retireQr(bundle, file);
            }
        }
    }

    _writeQr(url) {
        try {
            fs.mkdirSync(QR_DIR);
        } catch (err) {
            if (err.code !== 'EEXIST') {
                throw err;
            }
        }
        fs.chmodSync(QR_DIR, 0o755);
        const file = path.join(QR_DIR, `qr_${this._qr.next++}.png`);
        fs.writeFileSync(file, require('./qr.js').qrPng(url, this._id8()));
        fs.chmodSync(file, 0o644);
        return file;
    }

    _retireQr(bundle, file) {
        return Promise.resolve()
            .then(() => bundle.destroyResourceHandles([file]))
            .catch((err) => logger.warn(`QR handle ${file}: ${err && err.message}`))
            .then(() => {
                try {
                    fs.unlinkSync(file);
                } catch (e) {
                    /* gone already */
                }
            });
    }

    _removeStaleQr() {
        try {
            fs.readdirSync(QR_DIR).filter((n) => /^qr_\d+\.png$/.test(n))
                .forEach((n) => fs.unlinkSync(path.join(QR_DIR, n)));
        } catch (e) {
            /* no folder yet */
        }
    }

    /* ---- shutdown ---- */
    _handleShutdown(reason) {
        if (this._shutdownPromise) {
            return this._shutdownPromise;
        }
        logger.info(`robertn_waze_cluster shutdown: ${JSON.stringify(reason)}`);
        clearTimeout(this._hideTimer);
        this._stopPanelTestWatch(true);
        if (this._dashboardStarted) {
            try {
                this._dashboard.stop();
            } catch (err) {
                logger.warn(`readouts failed to stop: ${err && err.message}`);
            }
        }
        this._control.close();
        this._logs.close();
        this._profiles.stop();
        this._shutdownPromise = this._qr.chain
            .then(() => this._qr.file && this._retireQr(this.rhmiApplication.getResourceBundle(), this._qr.file))
            .then(() => this.destroyBundles().catch((err) =>
                logger.info(`destroyBundles: ${err && err.message}`)))
            .then(() => process.exit(0));
        return this._shutdownPromise;
    }
}

const app = new WazeClusterApp();
app.start().catch((err) => {
    /* Stays resident so the manager can stop or restart it. */
    logger.error(`robertn_waze_cluster failed to start: ${err && err.message}`);
});
