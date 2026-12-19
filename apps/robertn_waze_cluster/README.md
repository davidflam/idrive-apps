# Maps on cluster

Shows your phone's navigation map on the instrument cluster of a BMW with
iDrive 7. It can also show it on the head-up display (experimental).

- **CarPlay:** Waze, Apple Maps, Google Maps or Yandex Maps.
- **Android Auto:** Google Maps.

Whether your car and its software are supported can differ for CarPlay and
Android Auto. The app's **Status** for each tells you.

![The map on the cluster](../../docs/hud/cluster-map.jpg)

## Install

1. In the [mgu Store](https://github.com/robertnisipeanu/mgu-store), install
   **Maps on cluster** from the `robertnisipeanu/idrive-apps` source (add the
   source if your Store doesn't list it). The Store installs everything it
   needs with it.
2. Restart the head unit when the Store asks.
3. In the car's settings, set **Instrument cluster > Central display area**
   to **Map view**.
4. Connect your phone and start navigation.

## What happens automatically

- Installing the app turns the map on for CarPlay and for Android Auto,
  each where your car supports it. You don't need to press anything.
- If a **Status** isn't `Patched` after the restart, see
  [If the map doesn't show](#if-the-map-doesnt-show).
- Updates keep it on.
- The map shows whenever your phone sends it. The app doesn't need to be
  open.

### Do I need to press Patch or Remove patch?

No. Leave them alone unless something is wrong.

- Press **Patch** when that phone type's **Status** says `Not patched`,
  `Removed`, `Update needed`, `Removed — head unit kept restarting` or
  `Removed — Android Auto crashed`. For any other Status, see
  [If the map doesn't show](#if-the-map-doesnt-show).
- **Remove patch** turns the map off for that phone type. Use it only if
  you want the map off, or to troubleshoot. It stays off, also after
  updates, until you press **Patch**.
- CarPlay and Android Auto are separate. If you only use CarPlay, leave
  Android Auto's buttons alone, and the other way round. Neither one
  affects the other.

![CarPlay's section: Status: Patched](docs/main-carplay.png)

## Settings

The app is in the head unit's display language.

**General**

- **Show on:** where the map shows: **Cluster** (the default), **HUD
  (experimental)**, **Cluster and HUD (experimental)** or **Off**. The
  change is immediate. **Off** shows BMW's own content on both.
- **Own settings for this driver:** ticked, the current driver profile
  keeps its own Show on, HUD size and HUD position.
  Show on and the HUD settings are greyed for a moment while the page loads
  the current driver's settings. Once any driver has own settings, they are
  also greyed for a moment after a driver change and while this checkbox's
  change is saved, and if the driver profile can't be read, they stay
  greyed and the page says `Driver profile can't be read`.
- **Smoother map (experimental):** ticked, the cluster map is sent to the
  cluster as packed 4x4 colour blocks, only the parts that changed: about a
  third of the data, so more frames a second fit in what the link to the
  cluster takes, and thin lines and small text on the map look a little
  softer. Unticked (the default), nothing changes. It takes effect at the
  next head-unit start; until then the row says `(after restart)`. It
  applies to the cluster map from CarPlay and Android Auto, in the centre
  and on the whole cluster, not to the HUD. Removing the app leaves the
  choice saved for a later install (nothing reads it while the app is
  removed): untick it first to start over unticked. Not yet tried on a car.
- **Hide BMW's turn box:** ticked (the default), BMW's turn-by-turn box on
  the cluster is hidden while the map shows.
- **Turn card:** the next manoeuvre (arrow, distance, road), the arrival
  time and the time left drawn over the cluster map during a route: **At the top** (the
  default), **Below the arrow** or **Off**. With CarPlay, your phone draws no
  turn card or arrival time of its own on the cluster map. Android Auto draws
  its own, so ours shows over it only once you choose a place.
- **Show an example:** an example turn card on the cluster for 10 seconds,
  to see where it sits.
- While the turn card is on and the navigation guides with the map on the
  cluster, the cluster's central display area set to Off or Assisted
  Driving View leaves the card without manoeuvres; a line under these then
  says what to set: `Instrument cluster › Central display area: Map view or
  Route preview`.
- **Logs:** opens the Logs page (see below).
- **Diagnostics:** opens the Diagnostics page (see below).
- **Map performance ›:** opens the Map performance page (see below).

**HUD**

- **HUD map:** what the HUD map is doing.
- **Keep HUD map over BMW's pop-ups:** unticked (the default), the map steps
  aside while BMW's pop-ups and lists show on the HUD (calls, Traffic
  Camera Information, the media source list). Ticked, it
  stays.
- **Size:** how wide the map is on the HUD.
- **Move left / Move right / Move up / Move down** and **Centre:** where the
  map sits on the HUD.

**CarPlay** and **Android Auto**

- **Status:** whether the map is on for that phone type.
- **Patch** and **Remove patch:** see
  [above](#do-i-need-to-press-patch-or-remove-patch).
- **Map on the whole cluster (experimental)** (CarPlay only): ticked, the
  map fills the whole instrument cluster, over the gauges, from the next
  head-unit restart. The app then shows two black boxes as high: on the
  left the speed, large, with km/h, and the song (below); on the right,
  built round the iX3 cluster's own black area there, P R N D B below
  that area (the selector's position lit in its colour: P red, R orange, N white, D green, B blue) and, above it, on an electric
  car or a plug-in hybrid, the
  electric power in kW: the battery's own as the eDrive app shares it, once
  eDrive was opened, else estimated from the cluster's eDRIVE needle
  (a share of the most) and the iX3's (G08) most: 210 kW driving, 134 kW
  recuperating (as spec databases give it, not measured): `84,0 kW`
  driving, `-40,2 kW` in green recuperating; nothing on a car without the
  needle; on another car the kW are off by its own most against these),
  over a rounded level bar as the eDrive app's "Live battery usage" (its
  scale -50 to 100 kW, its ends and 0 under it, beyond held at the ends, a
  white mark at 0; filled from 0 right to the power driving, blue, magenta
  near 100 kW, or left to it recuperating, green, darker at 0 and brighter
  at the power, with a glow). While visible, the app checks power every
  100 ms. The number and bar use a weighted average of the last three
  display samples (1:2:1). When power changes direction the display passes
  through zero. The renderer slides the bar to each new level over 100 ms.
  A step in power normally takes about 300 ms to reach the bar's end
  position after the first sample. A missing reading clears the indicator
  immediately. The trip average uses the unfiltered readings.
  The speed display also checks the latest vehicle reading every 100 ms,
  without extra requests to the car. To avoid flicker, the display steps
  up from 40 to 41 at 40.5 km/h and back down below 40.4 km/h. The same
  rule applies at other speeds except at zero, where normal rounding applies.
  Missing or stale speed clears the number and releases the full-screen map.
  The other readouts keep their 500 ms interval. The app renews its
  request to eDrive once a second. A separate 300 ms timer on the same
  event loop confirms the dashboard only after a new successful update
  within the last 500 ms, with fresh speed and all required layers shown.
  If the app stalls, the service still restores the gauges after 1.5 s.
  The bottom band shows the range, high-voltage battery charge and average
  consumption to the left of the seat-belt light. The range and charge
  appear above a bar and come from the
  [eDrive](https://github.com/cauliflowermossgrape/idrive7-apps) app when it
  is installed (its charge read from the battery's own unit, and its range,
  learned from how the car is driven, while eDrive is open; otherwise the
  car's own range, and `-- %` for the charge: where the car sends it itself
  is not known yet, and the log's notes have what it sends where it may be),
  the bar under them as the eDrive app's (filled as far as the
  battery's charge, which is the range over eDrive's own estimate of a full
  battery's, so its end follows that estimate, blue to magenta, grey after it; all grey with no
  charge), then the trip's average
  consumption, `17,8 kWh/100km`, the unit smaller (this drive's: the battery's power from eDrive
  over the distance, net of recuperation; without eDrive the board
  computer's, which an iX3 sends as 0; with the display language's
  decimal mark; `--` from 100 or at -10 or less; the log's notes have what
  the car sends, to compare), and on the right, after the cluster's own
  gear, the date and time (`11/12/26 14:41`: the car's clock, as the head unit shows it)
  next to the outside temperature; in the band's middle, the odometer
  (`ODO 24.318 km`, from the car's MileageSupreme (in metres), else SecureMileage,
  when it gives a plausible number; the log's notes have what it sends).
  In the left box, under the speed, the cruise control's icon, green while
  it regulates, grey on standby, nothing while it is off (from the driver
  assistance's longitudinal guidance, its state `displayRequestSpeed` as an
  iX3 sent it). Its set speed is not shown yet: `displayXCC` turned out not
  to be it (40 while regulating at a set 30); the log's notes have the
  candidates, each change, to find it. Then, under a faint
  line, the song playing, as the
  head unit shows it whatever its source (CarPlay, the radio,
  Bluetooth...): the album's cover, a rounded square, then the artist,
  dimmer, above the title (the
  title and the cover from the phone's player, CarPlay's or Android
  Auto's, while it plays what the head unit shows or changed after it, the
  cover the JPEG the head unit writes for it; else, and when the head
  unit's changed and the phone's player did not follow, the head unit's two
  lines, such as the artist and the album, and a note in the cover's
  place), each line cut with `…` to fit; nothing with no song. With the
  song's time (the head unit's, else the phone's player's), a row under
  the cover as a video player's:
  a bar and `1:23 / 3:45`. In the band, left of the cluster's own gear,
  the driving mode (`ECO PRO`, `SPORT`, `COMFORT`) when the driving experience
  switch's position names one (the FES settings of each mode are only noted).
  The log's notes have what the car sends for the driving mode and for the
  driver assistance (ACC). The log's notes have what the head
  unit and the phone's player send for the song and each cover shown, with
  the time its decoding took, or why not.
  The map covers the gauges only while those are on screen: if the app is not
  running or the car gives it no speed, the map stays in the centre with
  the gauges around it, as before. The values are in km/h, °C and km
  whatever the car is set to. Untick it and restart to go back. Not yet
  tried on a car.

  During continuous full-screen operation, `dash stats` in the exported
  log summarises about 15 seconds per line. `ms` and `ticks` give the
  duration and number of 100 ms callbacks. `lag_max` is the largest
  excess over 100 ms between callbacks and `late50` counts delays of at
  least 50 ms. `tx_max` and `rx_max_ms` give the largest heartbeat gaps
  at the app and service. These maxima can come from different intervals.
  `poll_max`, `fast_max` and `full_max` are the longest vehicle poll,
  intermediate callback and full callback in ms. Polling is part of the
  callback. Each `speed` and `kw` group gives distinct sample timestamps
  observed, changed labels submitted, maximum age at first observation
  in ms, maximum processing time including submission in microseconds,
  and maximum input age at text submission in ms. Ages use vehicle or
  eDrive timestamps. The counts omit intermediate samples replaced
  between ticks. These timings end before physical display.
- **Cluster map colours** (CarPlay only): **Dark** (the default) keeps the
  cluster map dark, as BMW has it; **Light** keeps it light; **Auto**
  follows the car's day and night.
- **Same Apple Maps view on both screens** (CarPlay only): the cluster
  shows Apple Maps as the head unit's screen does. It takes effect when the
  iPhone next connects; until then the row says **(from next connection)**.
  If CarPlay keeps disconnecting with it, it turns itself off and says so
  under the row.
- **CarPlay Wi-Fi** (CarPlay only): the Wi-Fi band your iPhone uses.
- **Zoom** (Android Auto only): a slider; to the left shows more map, to
  the right bigger text.
- **Hide phone's turn card** (Android Auto only): hides Google Maps' own
  turn card at the top of the map.

**Restart head unit** shows when a change needs a restart. Press it to
apply the change. Android Auto's changes all wait for it: set what you
want first, then restart once.

## If the map doesn't show

| If you see | Do this |
|---|---|
| `Status: Not patched` | Press **Patch**. |
| `Status: Update needed` | Press **Patch**. |
| `Status: Patched after restart` or `Removed after restart` | Restart the head unit. If **Restart head unit** shows on the app's page, press it. |
| `Status: Removed — head unit kept restarting` | The patch was removed because the head unit kept restarting. Press **Patch** to try again. If it happens again, [report it](#logs-and-reporting-a-problem). |
| `Status: Removed — Android Auto crashed` | The patch was removed because Android Auto crashed with it. Press **Patch** to try again. If it happens again, [report it](#logs-and-reporting-a-problem). |
| `Status: Removed` | You removed the patch. Press **Patch** to apply it again. |
| `Status: Not supported on this head unit` | Your head unit doesn't support the map. |
| `Status: Not supported — no cluster display` | Your car is coded without a cluster display. |
| `Status: Built in` | Your car's cluster shows the CarPlay or Android Auto map by itself. Nothing to patch. |
| `Status: Not supported — this cluster` | The map is made for another cluster than your car's. |
| `Status: Not supported — this CarPlay version` or `this Android Auto version` | The map can't be added to your car's version of CarPlay or Android Auto. A car software update may change that. [Report it](#logs-and-reporting-a-problem) with your logs. |
| `Status: Unavailable` | If it stays once the head unit has fully started, [report it](#logs-and-reporting-a-problem). |
| `Status: Failed — press Patch to try again` | Press **Patch**. If it fails again, [report it](#logs-and-reporting-a-problem). |
| `Status: Failed`, `Partly patched` or `Changed by another tool` | [Report it](#logs-and-reporting-a-problem). |
| `Cluster map: Off` | Check **Show on**: **Off** and **HUD (experimental)** keep the map off the cluster. Check that CarPlay's or Android Auto's Status is `Patched`. |
| `Cluster map: Waiting for the phone` | Connect your phone. |
| `Cluster map: Waiting for the phone's map` | Start navigation on your phone. |
| `Cluster map: Frozen` or `Stream lost` | Reconnect your phone: unplug it, or turn its Wi-Fi off and on. This can happen after you change the cluster's Central display area. |
| The map never shows on the cluster | Set **Instrument cluster > Central display area** to **Map view**. With Route preview or Assisted Driving View the cluster's own content takes the centre. |
| `Cluster map: Error` or `Unavailable` | [Report it](#logs-and-reporting-a-problem). |
| `HUD map: Disabled after errors` | Update **Cluster renderer** in the Store. The cluster map keeps working. |
| CarPlay audio cuts out and `CarPlay Wi-Fi: 2.4 GHz` | On your iPhone, turn Wi-Fi off and on. |

## Logs and reporting a problem

1. Open **Logs** on the app's page.
2. Press **Save logs**.
3. Turn on the car's Wi-Fi hotspot and connect your phone to it.
4. Scan the QR code on the Logs page, or open the **Address** it shows, and
   download the newest file.
5. Open an issue at
   [github.com/robertnisipeanu/idrive-apps/issues](https://github.com/robertnisipeanu/idrive-apps/issues):
   say what you saw, what you expected, your car model, and attach the file.

The file holds the map's logs and the head unit's recent messages, and,
while the map fills the whole cluster, what the car sends for the electric
power (`app: vehicle: statusPowerRelativHybrid ...` lines). Your
car's VIN, network and device names and addresses are removed from it.

If you are asked for a capture: press **Start capture**, reconnect your
phone, wait until the problem shows, then press **Save logs**. The capture
stops by itself after 5 minutes.

![The Logs page](docs/logs-page.png)

## Diagnostics

**Test what RAMSES accepts** finds out which OpenGL ES shaders the head
unit's graphics library (RAMSES) accepts: GLSL ES 1.00, 3.00, 3.10 and
3.20, and 23 features such as `texelFetch`, `gl_InstanceID` or
`samplerExternalOES`. It runs on the head unit only, in a process of its
own at the lowest priority, and nothing shows on the cluster or the HUD;
it takes a few seconds and is stopped after 20. It needs the map service
running (the button is greyed otherwise). **Last result** then shows the
time and how many were accepted; pressing it opens the Result page, a row
for each version and feature, accepted or refused. Each one's reason is in
the logs (`glprobe: …`).

**Show the test grid on the cluster** is not there yet: it stays greyed.

## Map performance

Settings for the map on the whole cluster with **Smoother map**, each
taking effect at once and kept by the map service across restarts (greyed
while it does not say how they are). The map always goes as packed 4x4
blocks: the 64-colour palette and its techniques (smart scrolling, smooth
motion, less detail at the sides) cost the head unit more CPU and are no
longer offered.

- **Adaptive resolution:** the map service sends the map smaller while
  the upload is too busy for the profile's frame rate, and sharper again
  once it has been light for a while (at least 30 s after the last
  change, longer each time it had to step straight back). A still map
  never changes it. Off until ticked.
- **Profile** cycles through Quality (20 fps, up to 1.25x smaller),
  Balanced (25 fps, 1.5x) and Performance (30 fps, 2x) in adaptive mode.
  With adaptation off, the same button selects a separate 20, 25 or
  30 fps limit (default 30). Switching modes preserves both choices.
- **Fixed resolution** uses the same six sizes as the adaptive controller.
  On a 1920×720 panel these are 1x (native), 1.1x (1744×648),
  1.25x (1536×576), 1.5x (1280×480), 1.75x (1096×408) and 2x (960×360).
  At 1x no resize runs. The renderer still sends compact map updates
  when Smoother map is on. Older services keep their four size choices.
  For native detail, try fixed 1x at 20 fps with Smoother map on.
  On a 1920×720 panel the renderer can briefly defer subtle changes
  at the sides when bandwidth is tight. The centre keeps its usual
  sensitivity to changes.
- **Reduce on the GPU (experimental):** the smaller map (Adaptive
  resolution, or a Fixed resolution above 1x) is made by the head unit's
  GPU instead of its processor, while the HUD map is off. Off until
  ticked. Not yet tried on every car, so the map service turns it off by
  itself if the GPU refuses the size or the service stops while trying it;
  the line under it then says it failed, until ticked again.
- **Stats for nerds in the bottom band:** the map's updates a second and
  KB an update (`9,8 fps  214 KB/quadro`) in the odometer's place.

## Remove

In the Store, remove the **Maps on cluster** app, then the **Maps on
cluster** tool. The original CarPlay and Android Auto come back at the next
head-unit restart.

## For developers

The map service and the patches are in
[waze-on-cluster](../../native/waze-on-cluster).

### Languages

The app is in the head unit's display language, every one the iDrive 7 HMI
offers: English (UK, US), German, Dutch (also Flemish), Danish, Swedish,
Norwegian, Finnish, Polish, Czech, Slovak, Slovenian, Hungarian, Romanian,
French (France, Canada), Italian, Turkish, Spanish (Spain, Latin America),
Portuguese (Portugal, Brazil), Greek, Russian, Ukrainian, Indonesian,
Vietnamese, Japanese, Korean, Simplified Chinese (also Cantonese
simplified), Traditional Chinese (also Cantonese traditional), Arabic,
Hebrew and Thai. A word a language has no translation for is English.

A language is one file, `locales/<code>.json`: the HMI's languages it is
for (`CommonTypes.Language`), its RHMI text files (named as the oap-sdk
names those languages) and its words, each keyed by the English (`{0}`,
`{1}` stand for the values):

```json
{ "hmiLanguages": ["DEUTSCH"], "rhmiTexts": ["de_DE"],
  "words": { "Status: {0}": "Status: {0}", "Save logs": "Logs speichern" } }
```

`node tools/build.js` writes them into the app (`src/locales.js`) and into
the RHMI text files, which hold the tile's name and the Logs, Diagnostics,
Result and Map performance pages' titles.
`node tools/test_i18n.js` checks that every language has every word with
the same `{n}`, and every HMI language its text file.

### Screenshots

| | |
|---|---|
| The top of the page: General | ![](docs/main-general.png) |
| Show on: Cluster (the default) | ![](docs/main-show-on-cluster.png) |
| Own settings for this driver, ticked | ![](docs/main-profile-own.png) |
| Show on, open | ![](docs/main-show-on-open.png) |
| Show on: HUD (experimental) | ![](docs/main-show-on-hud.png) |
| Show on: Cluster and HUD (experimental) | ![](docs/main-show-on-both.png) |
| The HUD map's size, the slider turned | ![](docs/main-hud-size.png) |
| Keep HUD map over BMW's pop-ups: unticked (the default) and ticked | ![](docs/main-hud-keep-off.png) ![](docs/main-hud-keep-on.png) |
| HUD disabled after errors | ![](docs/main-hud-disabled.png) |
| CarPlay | ![](docs/main-carplay.png) |
| Turn card, and open | ![](docs/main-turn-card.png) ![](docs/main-turn-card-open.png) |
| Android Auto | ![](docs/main-aa-on.png) |
| Android Auto's Zoom | ![](docs/main-aa-zoom.png) |
| Android Auto alone patched, the cluster map showing | ![](docs/main-aa-only.png) ![](docs/main-aa-only-map.png) |
| Android Auto not supported | ![](docs/main-aa-unsupported.png) |
| A change waiting for a restart | ![](docs/main-restart-pending-aa.png) ![](docs/main-restart-pending.png) |
| The Logs page | ![](docs/logs-page.png) |

### Build and test

```sh
node tools/test_control.js           # the socket client against fake sockets
node tools/test_page.js              # the page against a fake SDK and HMI
node tools/test_profiles.js          # the driver profiles against fake sockets and SessionManager
node tools/test_i18n.js              # every language: its words, placeholders, RHMI text files
node tools/test_dashboard.js [host_service]   # the readouts over the whole-cluster map; with cluster-render's
                                     # build/host/host_service, drawn by cluster-render itself
node tools/build.js                  # robertn_waze_cluster@<version>.src.tgz
node tools/build.js --sdk <donor>    # also robertn_waze_cluster@<version>.tgz
```

The app ships as a source package (`mgu-app.json`; `"build": "unit"` in the
catalog). The repository carries no oap-sdk, which is BMW's: the head unit's
deploy tool links the app against the unit's own oap-sdk. To build the OAP
tgz locally, pass a donor bundle with `--sdk` (or `MGU_SDK_DONOR`), for
example the one `mgu-deploy.sh sdk-donor` takes from the unit. The tests
need no donor.

`node tools/fakes.js <render.sock> <patch.sock>` runs both fakes by hand;
Enter starts or stops a fake CarPlay stream.

| Path | |
|---|---|
| `src/robertn_waze_cluster.js` | the app |
| `src/i18n.js`, `src/locales.js` | the words in the display language; the languages, written from `locales/` |
| `locales/<code>.json` | a language's words (Languages) |
| `src/waze_cluster_control.js` | the render and patch socket clients and the status logic |
| `src/logs_control.js` | the logs socket client |
| `src/profile_sync.js` | the driver profile in use and its own map settings |
| `src/edrive_share.js` | the battery's charge and the range as the eDrive app shares them and the battery's power (`/tmp/mgu-edrive.json`, asked for in `/tmp/mgu-edrive-wanted.json`) |
| `src/vehicle_data.js` | the car's speed, gear, outside temperature, range, battery charge, eDRIVE power share, clock and the board computer's average consumption, and the song playing (HmiMediaState, and the phone's MediaPlayer for its title), over SOME/IP; the odometer; this drive's average consumption from eDrive's power |
| `src/dashboard.js`, `src/dash_font.js`, `src/dash_font_inter.js` | the readouts over the map on the whole cluster, and their fonts: Inter Display (the song's Hebrew letters from Noto Sans Hebrew, written right to left), drawn ahead of time by `tools/make_dash_font.py` (OFL 1.1, `package/LICENSE-OFL-1.1.txt`) |
| `src/dashboard_stats.js` | dashboard timer, heartbeat and instrument timing summaries |
| `src/cluster_render_client.js`, `src/cluster_render_text.js` | copies of cluster-render's Node client (MPL-2.0) and text helper (`native/cluster-render/js/`) |
| `src/cover_art.js`, `src/jpeg_decoder.js` | the album's cover beside the song: the head unit's JPEG for the phone's player, read and made a small rounded square; jpeg-js's decoder (BSD-3 and Apache-2.0, `LICENSE-jpeg-js.txt`) |
| `src/qr.js`, `src/qrcodegen.js` | the QR code PNG; Project Nayuki's generator (MIT, `LICENSE-qrcodegen.txt`) |
| `tools/` | build, fakes, tests, icon |
| `package/` | the package tree (manifest, RHMI UI, config, CHANGELOG) |

### License

GPL-3.0-or-later (`LICENSE`). Third-party files keep their own licenses.
