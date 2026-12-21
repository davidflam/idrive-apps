# Maps on cluster

Shows your phone's navigation map on the instrument cluster of a BMW with
iDrive 7, or iDrive 8 with CarPlay. It can also show it on the head-up
display (experimental).

- **CarPlay:** Waze, Apple Maps, Google Maps or Yandex Maps.
- **Android Auto** on iDrive 7 supports Google Maps.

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

## iDrive 8 with CarPlay

Start with **Cluster**. Select the cluster's map view, connect CarPlay
and open your map app. The phone and BMW decide when a stream is
available. Try starting a route if the app sends no map while idle.
The app listens automatically, including after reconnecting.

- **Built in** means BMW already offers a cluster display. Leave it as is.
- On cars with cluster coding 7 and a compatible CarPlay build,
  **Patched** means the phone can be offered a display. The cluster still
  needs to request and decode it. This is experimental.
- **Waiting for the phone** means there is no live map stream. Select
  **Cluster and HUD** to mirror a live map. The HUD cannot start a map
  independently. Use **Size** and **Position** to adjust the copy.
- If the car is unsupported or the map stays blank, save logs after
  reconnecting. Include the phone app, route state and cluster view in
  the report. Leave BMW's coding alone.

The Android Auto, turn card, map colour and Apple Maps view controls
below apply to iDrive 7. BMW controls these features on iDrive 8.

## What happens automatically on iDrive 7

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

## Settings

The app uses the head unit's display language. Highlight a setting to see
what it does on the right. **Show on**, **Turn card** and **Cluster map
colours** show the current choice under the heading. Press the controller
to open the list, turn it to preview a choice, then press to select it.
You can also tap a choice.

See the [iDrive 7 screenshots and controller recording](https://github.com/robertnisipeanu/idrive-apps/pull/303).

**General**

- **Show on:** where the map shows: **Cluster** (the default), **HUD
  (experimental)**, **Cluster and HUD (experimental)** or **Off**. The
  change is immediate. **Off** shows BMW's own content on both. On iDrive 8
  the cluster always shows the map itself, and Show on offers **Cluster**
  or **Cluster and HUD (experimental)**; the HUD map shows while the
  cluster shows CarPlay's map.
- **Own settings for this driver:** ticked, the current driver profile
  keeps its own display choice, HUD size, position and preference for
  showing the map over BMW's pop-ups.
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
- **Map layouts: Applies at next phone connection:** an app you installed
  brought a map layout of its own; reconnect your phone to use it.
- **Hide BMW's turn box:** ticked (the default), BMW's turn-by-turn box on
  the cluster is hidden while the map shows.
- **Turn card** puts the next manoeuvre, arrival time and time left **At
  the top** (the CarPlay default) or **Below the arrow**. The arrival time
  follows iDrive's 12-hour or 24-hour clock. Choose **Off** to hide this
  card. Android Auto draws its own, so ours shows over it only once you
  choose a place.
- On supported CarPlay setups, **From map app (CarPlay)** gives the phone
  a wider area and lets the app draw its own directions. Each app decides
  what to show. The card can cover more of the map, Waze may omit it and
  Yandex may put the arrow to the left. Pick any of the other three choices
  to return to the centred layout. The Android Auto setting is preserved.
- **Size** scales our card from 75% to 150%. Without directions, moving
  it shows an example for 10 seconds. It does not resize directions drawn
  by the phone.
- **Show an example** previews our card on the cluster for 10 seconds.
  This button is hidden when the map app draws the card.
- While our turn card is on and the navigation guides with the map on the
  cluster, the cluster's central display area set to Off or Assisted
  Driving View leaves the card without manoeuvres; a line under these then
  says what to set: `Instrument cluster › Central display area: Map view or
  Route preview`.
- **Logs:** opens the Logs page (see below).
- **Diagnostics:** opens the Diagnostics page (see below).
- **Map performance ›:** opens the Map performance page (see below).

**Head-up display**

- **HUD map:** what the HUD map is doing.
- **Keep HUD map over BMW's pop-ups:** unticked (the default), the map steps
  aside while BMW's pop-ups and lists show on the HUD (calls, Traffic
  Camera Information, the media source list). Ticked, it
  stays. Unavailable on iDrive 8.
- **Size** adjusts the map width from 30% to 85% of the HUD in steps of 5%.
- **Move left**, **Move right**, **Move up** and **Move down** shift the
  map by 10 pixels per press. **Centre** resets its position and keeps
  the size you chose.

**CarPlay** and **Android Auto**

- **Status:** whether the map is on for that phone type.
- **Patch** and **Remove patch:** see
  [above](#do-i-need-to-press-patch-or-remove-patch).
- **Map on the whole cluster (experimental)** (CarPlay only): ticked, the
  map fills the whole instrument cluster, over the gauges, from the next
  head-unit restart. On iDrive 7, **Panel theme** changes the instruments
  without restarting. The current instruments stay active until the new
  layers are ready and the car is still reporting speed. **Current** is
  the default. **Classic** uses compact black cards. **Premium** adds arcs
  for speed and power. **Minimalist** enlarges the speed and fades the map
  at the sides. The three alternatives put the song title first and show a
  progress bar without elapsed time. All four themes put the weekday
  above the full date, beside the time and the outside temperature.
  The theme also changes
  the compact turn card below the arrow. It follows the shared or
  individual map settings for the driver profile.

  On iDrive 7, **Bottom band** works independently of the theme.
  **Segmented** is the default with a compatible full-panel map service.
  It places the map at 1920 × 646, shows range, charge and a charge bar
  inside the right instrument and leaves the gear, driving mode and
  seat-belt light to the cluster. The trip average stays on the left.
  Power appears above the estimated range, with the charge percentage
  and bar beneath. In **Minimalist**, the map continues through both
  fades and the song has 280 pixels for each line of text. **Classic**
  and **Premium** also give the song more room.
  There is no diagnostic pause. If a vehicle covers the readings in the
  right instrument, choose **Continuous (previous)** for a 1920 × 720
  map with the battery readings in the bottom band. Older services use
  this layout automatically. The choice follows the driver's map profile.

  With **Current** the app shows two equally tall black boxes: on the
  left the speed, large, with km/h, and the song below. With the continuous
  band, the right box shows P R N D B below the iX3's black area, with the
  selected gear lit in its colour (P red, R orange, N white, D green, B blue).
  With either band, on an electric car or a plug-in hybrid, the top of
  the right box shows electric power in kW: the battery's own as the eDrive app shares it, once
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
  The speed and cruise control displays check the latest notifications
  every 100 ms without extra requests to the car. The fast ticks send
  speed updates before polling power. To avoid flicker, the display steps
  up from 40 to 41 at 40.5 km/h and back down below 40.4 km/h. The same
  rule applies at other speeds except at zero, where normal rounding applies.
  Missing or stale speed clears the number and releases the full-screen map.
  The other readouts keep their 500 ms interval. The app renews its
  request to eDrive once a second. A separate 300 ms timer on the same
  event loop confirms the dashboard only after a new successful update
  within the last 500 ms, with fresh speed and all required layers shown.
  If the app stalls, the service still restores the gauges after 1.5 s.
  The continuous band shows the range, high-voltage battery charge and
  average consumption to the left of the seat-belt light. The range and charge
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
  gear, the weekday, date and time (for example `Friday 11/12/2026 14:41`, using the head unit's clock)
  next to the outside temperature; in the band's middle, the odometer
  (`ODO 24.318 km`, from the car's MileageSupreme (in metres), else SecureMileage,
  when it gives a plausible number; the log's notes have what it sends).
  In the left box, under the speed, the cruise control's icon, green while
  it regulates, grey on standby, nothing while it is off (from the driver
  assistance's longitudinal guidance, its state `displayRequestSpeed` as an
  iX3 sent it). The number beside the icon is the requested speed in km/h
  decoded from `valueRequestSpeed`. The low byte holds the high nibble
  of the speed and the high byte holds the low nibble. Unknown or invalid values
  leave the icon alone. The display only reads this signal. Save logs during the same
  boot to collect the dedicated ACC trace, including both instances of
  HMIControlAD's desiredDisplayedVelocity. Then, under a faint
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
  a bar and `1:23 / 3:45`. In the continuous band, left of the cluster's own gear,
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
4. Scan the QR code on the right or open the **Address** on the left.
   Download the newest file. The list shows the time in UTC and the size
   of each saved file, newest first.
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

On iDrive 7, **Step 2** checks which parts of the right card the cluster
can display. Park in P at 0 km/h with the full-screen map and instruments
active. Keep Diagnostics open and scroll to the individual A–P buttons.
Use **Continuous (previous)** for A–F. G–P run from either layout.
Press an available letter or **Stop test** to restore the instruments.
You can skip Step 1. Each selection expires after 60 seconds. Leaving Diagnostics,
losing fresh Park or zero speed, or losing the full-screen panel ends
the test. The selection is never saved.

| Mode | What to look for |
| --- | --- |
| A | Normal instruments, for comparison. |
| B | The checker with a wider window over the original gear at (1332, 624), 128 × 96 pixels. |
| C | The checker with the entire bottom strip open from y = 624. |
| D | The map behind the right card, with the map feed's black cover removed there. |
| E | A blue and violet checker at (1400, 310), 215 × 140 pixels. |
| F | The checker with the M Track default gear window at (1380, 660), 80 × 60 pixels. |
| G | Create a 1920 × 646 map above the native bottom strip. |
| H | Same map as G, with a black separator down to y = 662, shortened to 658 between x = 1196 and 1424. |
| I | Create a 1920 × 624 map to leave the whole bottom 96 pixels to the car. |
| J | Create a centred 1088 × 480 map at (416, 120). |
| K | Keep the same test instruments as G with no map on the cluster. |
| L | Use H with live range and battery charge inside the right instrument. |
| M | Add the left strip to H for charge, range and trip consumption. |
| N | Add the right strip to M for weekday, date, time and temperature. |
| O | Add the centre to N for the driving mode and mileage or statistics. Leave the native gear and belt areas open. |
| P | Recreate the full 1920 × 720 map and normal band with the checker after the same pause. |

G–P require a matching map service. The previous service supports G–K
only. L shows the readings in place of the test pattern. M–P keep the
checker visible for comparison. During **Starting…**, the custom
instruments and map disappear. The app waits eight seconds after the
service confirms release before creating the test layers. This time
counts towards the 60 seconds. Stay in P and keep Diagnostics open.
Check whether the large native P returned before the instruments appeared.
Record any delay before the centre turns black or clears. Switch directly
between G–P or use **Stop test** to return to A–F.

While parked, compare **E → F → B → C** from the same position. The
checker stays fixed while the opening grows. Look for colour across the
centre of the checker. The white P at the bottom alone cannot tell you
whether the black rectangle went away. Stop the test when finished.
The exported logs record the requested pattern and opening (`panel test:`)
and changes in reported selector state (`vehicle: selector`). Only a photo
or video shows the final composition. See the [iX3 measurements and
comparison with M Track](docs/ix3-gear-window.md).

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

### iDrive 8 controls

[Watch the display selection and HUD controls](docs/id8-controls.mp4)

The emulator recording is sped up. The Logs screenshot shows the service
disconnected to keep the private download address out of the image.

| iDrive 8 | Emulator |
|---|---|
| General and display selection | ![](docs/id8-main-general.png) |
| HUD size at 75% | ![](docs/id8-main-hud.png) |
| CarPlay and Android Auto on a cluster with built-in support | ![](docs/id8-main-carplay.png) |
| Logs | ![](docs/id8-logs-page.png) |

### iDrive 7 settings previews

Each focusable setting has an entry in `src/previews.js`. Keep the choices
in the same order as the native value list. The header and the initial
highlight show the saved choice with its own caption and picture. Keep the
three-choice and four-choice Turn card lists in sync. Only the latter
includes the CarPlay map app, and the head unit shows one list at a time.
The Logs page uses the download address to generate its QR code on demand.

- Translate captions in `locales/` and run `node tools/gen_locales.js`.
  The preview has room for three lines. `node tools/test_i18n.js` checks
  the captions and the single-line choice labels in every language.
  It estimates widths by default. Set `BMW_FONT` to a local copy of
  `BMWTALG.ttf` to measure glyphs in that font. Check wrapping on the
  head unit too, especially where it uses fallback fonts.
- The SDK loads `preview-*.png` from
  `package/rhmiData/variantGroups/Common/images/`. Each illustration
  uses the top 419 pixels of a 957 × 639 transparent canvas so the caption
  stays clear. Run `python3 tools/make_previews.py` with Pillow built
  with libimagequant to redraw the set.
- `node tools/test_page.js` checks coverage, focus changes, image dimensions
  and QR replacement on iDrive 7. Hmi8 has its own RHMI description with a native drop-down and a square QR preview.

### Build and test

```sh
node tools/test_control.js           # the socket client against fake sockets
node tools/test_page.js              # the page against a fake SDK and HMI
WOC_PAGE_HMI=ID8 node tools/test_page.js   # the same with iDrive 8's page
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
| `src/theme_effects.js` | side panels and animated gauges for the Premium and Minimalist themes |
| `src/dashboard_stats.js` | dashboard timer, heartbeat and instrument timing summaries |
| `src/cluster_render_client.js`, `src/cluster_render_text.js` | copies of cluster-render's Node client (MPL-2.0) and text helper (`native/cluster-render/js/`) |
| `src/cover_art.js`, `src/jpeg_decoder.js` | the album's cover beside the song: the head unit's JPEG for the phone's player, read and made a small rounded square; jpeg-js's decoder (BSD-3 and Apache-2.0, `LICENSE-jpeg-js.txt`) |
| `src/qr.js`, `src/qrcodegen.js` | the QR code PNG; Project Nayuki's generator (MIT, `LICENSE-qrcodegen.txt`) |
| `src/previews.js` | illustrations and captions for settings, choices and Logs |
| `tools/` | build, fakes, tests, artwork and text measurement |
| `package/` | the package tree (manifest, RHMI UI, config, CHANGELOG) |

### License

GPL-3.0-or-later (`LICENSE`). Third-party files keep their own licenses.
