# Changelog

## Unreleased

The panel saves the range estimate, power calibration, auxiliary draw and
trip together, less often. After a brief app restart outside P, the trip
can continue from its last save. The first save imports older estimates.

The full-screen iDrive 7 map is easier to read at a glance. Its small words
are lighter, the trip's distance and consumption larger, and the charge
expected on arrival nearly as large as the charge now. The filled part of the power
arc is twice as thick, and driving now fills it upwards and recuperating
downwards. The energy recovered shows only in P. A turn about 12 seconds
away (150 to 500 m, by the speed) stands out on the turn card: the arrow on
a bright tile, the distance in its colour and the card outlined.

The sides are darker behind the readouts, so street names and a light map no
longer show through them. The gear is smaller and the trip clear of the arc.
A low tyre shows a warning sign and larger pressures, and a low charge
colours the range too. The song's artist and times are larger.

Power on the iX3 no longer stays at 0. The car sends no value where the app
looked for it, so the app now reads the battery's current from the car, about
once a second and only while driving, and shows `--` when there is no reading.
The recovered energy counts again. The app never writes to the car for this.

The app also records, without showing them, the speed limit and, for the
first two minutes of driving, the wheel torque the car sends, to learn how
they are coded.

**Map performance** now has only the map's frame rate and the statistics.
The map is always sent in its native resolution: the fixed and adaptive
resolutions and the reduction on the GPU are gone, and one left on is
undone. The app no longer receives eight of the car's signals that it only
wrote to the log, a little less work for the head unit.

The full-screen iDrive 7 map takes the battery charge straight from the
car, and the average consumption is now what the battery lost since the
start of the trip over the distance. The range is worked out from the
charge and what the car used in the last kilometres. The power shows only what the traction
uses or recovers, without the climate, from the car's own signals, whose
scale the app learns by itself while driving. The eDrive app is no longer
needed or read, which leaves the head unit less to do.

The app no longer records the cruise control's raw signals, a little less
work for the head unit.

The full-screen iDrive 7 map no longer jumps back to the centre for a
moment when the head unit is busy: the readouts may now pause for 2.5
seconds, not 1.5, before the car's own gauges return.

The full-screen iDrive 7 map now uses **Minimalist** for everyone.
Song titles and artists are larger, with more contrast behind the
estimated range. The top and bottom turn cards make more room for
the street name.
Draw the power arc on graphics chips that calculate at reduced precision.
The arc now reaches the iX3's peaks, 210 kW driving and 134 kW
recuperating, and keeps its detail in normal driving. The battery icon
and percentage turn amber below 20% and red below 10%.

The full-screen iDrive 7 map leaves the cluster's own gear, driving mode
and belt warning visible at the bottom. Trip distance, average
consumption and the energy recovered this trip appear under the gear.
Battery charge and range are at the bottom left, with the odometer in P. The selected gear appears in colour below
the power and updates up to ten times a second. The full-height band that
covered the gear is gone, also for drivers who had it before.

During a CarPlay or Android Auto route, the full-screen iDrive 7 map shows
the battery charge expected on arrival beside the range. It appears only
when the phone gives the distance to the destination.

The song's progress bar has the time played and the song's length under it.

Average consumption shows `--` for the first 500 m of a drive, instead of
the board computer's average from an earlier trip.

**Turn card** has a new place on iDrive 7, **In the bottom band**: the
directions go in the black band under the full-screen map and leave the
map clear. The card shows the time left instead of the arrival time, which
could be taken for the clock.

On the full-screen map, power is in whole kW. The arc has a tick at zero
and marks the latest peaks for a few seconds. Tyre pressures appear for
10 seconds when the car first sends them, and while one is low.

On iDrive 7, use **Diagnostics** L to check battery charge and estimated
range inside the right instrument. M–O bring back the bottom readouts
in stages. P checks full-screen rendering after the same eight-second
pause. These parked tests require the updated map service.

On iDrive 7, compare five fresh dashboard layouts with **Diagnostics**
buttons G–K while parked. Each waits eight seconds after the old map
is released so the native gear display can settle. Stop the test as
soon as the requested gear leaves Park, even before the readout changes.

Record brief selector changes in the logs.

Keep every hour and minute visible in the full-screen clock, including
wide combinations such as 00:00.

Show the cruise control's requested speed in km/h when active or on
standby on a compatible iDrive 7. Keep the icon alone for an invalid
reading. Update the speed before polling power.

The full-screen map shows the weekday above the date with a
four-digit year, beside the time and temperature.

On iDrive 7, Save logs includes a separate trace of the cruise control
signals and the car's speed.

On the full-screen map, **Below the arrow** now places the compact turn
card just above the trip data. **At the top** keeps its two-line card.

The local turn card can show the cluster's current direction when
CarPlay reports an active route without a usable next turn. The card
returns to the phone's directions as soon as they arrive.

On iDrive 7, the full-screen map asks compatible CarPlay apps to keep
navigation between the instruments. When a local turn card appears, the
usable area starts below it. The phone can also draw its own directions
where the CarPlay session offers that option.

The full-screen map now checks the dashboard independently of music and
trip updates. Fresh instrument updates also keep the native dashboard lease
alive when CPU contention delays its timer. Unchanged labels skip repeat
measurements. Exported logs include dashboard delays and the timing of speed
and power updates.

The full-screen map now refreshes speed up to ten times a second and
reduces flicker between neighbouring numbers. Stops show immediately
on the next refresh.

Fixed the previous song staying on the cluster when a title or artist
was too long to fit.

On the full-screen map, the power reading now smooths short fluctuations
and the bar glides between updates, passing through zero when switching
between driving and recuperation. The trip average still uses raw readings.

Fixed resolution now displays the pixel size and adds 1.1x and 1.75x.
With adaptation off, Profile sets a separate 20, 24, 25 or 30 fps limit.
The saved adaptive profile is restored when adaptation is enabled.

Map performance has **Reduce on the GPU (experimental)**, off by default:
the smaller map is made by the GPU instead of the processor. The map
service turns it off by itself if it fails; the line under it then says
so, until ticked again.

Map performance is simpler: Smart scrolling, Smooth motion, Less detail
at the sides, Compact blocks and their header are gone, as the map always
goes as compact blocks (the palette cost the head unit more CPU).
Adaptive resolution is no longer marked experimental; Profile and Fixed
resolution (formerly Map resolution) each say under them when they work.

The cruise control on the cluster shows its icon alone, green while it
regulates and grey on standby: the number it showed was not the set speed
(40 with the ACC set to 30). The log's notes have what the car sends for it
at each change, to find the set speed.

Map performance adds **Adaptive resolution** (experimental, off by
default). Press Profile to cycle through Balanced, Performance and
Quality. Untick the option to restore the manual resolution.

The speed now shows -- after three seconds without a reading, even if
the head unit adjusts its clock.

The Map performance page has a new box, **Compact blocks instead of the
palette**: the map as packed blocks, a third fewer bytes an update and a
little softer. While it is ticked, Smart scrolling, Smooth motion and Less
detail at the sides grey out (they work only with the palette). Off until
ticked; needs a waze-on-cluster that has it.

The car's readings: a stop now undoes the subscriptions (a start after it
no longer adds a second set), what an earlier start left coming is
dropped, each reading is read one at a time (one never answered is let go
after 10 s), and a read answering after a newer value no longer puts the
older one back. An eDrive ask from the future (the clock set back) is no
longer kept.

A new song's album cover no longer holds up the readouts on the cluster:
it was decoded at once, 0.3 to 2.4 s on an iX3 with the speed and the gear
standing still meanwhile; now a slice at a time, the readouts updated in
between. The cover file is read once, at most 4 MB however it grows, and
the remembered notes are capped.

The cruise control (ACC) now shows in the left box, under the speed: its
set speed, green while it regulates, grey on standby, nothing while it is
off, read from what the car's driver assistance sends (learnt from the
log's notes). Not yet confirmed on a car.

A Map performance page (the main page's **Map performance ›**), for the map
on the whole cluster with Smoother map, each off until ticked: **Smart
scrolling** (a map moving up or down sends only the rows it gained),
**Smooth motion on the cluster** (the cluster slides the map into place
between updates), **Less detail at the sides** (the sides at half the
resolution) and **Stats for nerds in the bottom band** (the map's fps and
KB an update in the odometer's place). At its top, **Map resolution**
(1x until changed; each press 1.25x, 1.5x, 2x and back) sends the map that
many times smaller, enlarged smoothly by the cluster: smoother motion, a
softer picture. Experimental: not yet tried on a car.

With the map on the whole cluster, **Smoother map** now also sends the map
at the cluster's own 1920x720, instead of a smaller picture scaled up:
sharper streets and names. It takes effect at the
next head-unit start; unticking it goes back to how it was. The map is
drawn from 64 colours chosen from the map itself, day or night, instead of
4x4 blocks: sharper. The map under the boxes, the bottom band and the
cluster's frame at the top (its corners and the driver camera), which never
shows, is no longer sent: about a third less to send while the map moves.

B shows as B, in blue, in the right box: the gearbox says D for it, and
the cluster's gear display (`dataDisplayGearbox`, MDrive, subscribed to
only) names B (`B_PROGRAMM`; an iX3, 2026-12-12). `DataPowerTrain2` is
noted in the logs.

A Diagnostics page (the main page's **Diagnostics**): **Test what RAMSES
accepts** finds out which OpenGL ES shaders the head unit's RAMSES accepts
(GLSL ES 1.00 to 3.20 and 23 features), on the head unit only, nothing
shown on the cluster; **Last result** opens the Result page, accepted or
refused for each. Needs waze-on-cluster with `woc-glprobe`. The test grid
on the cluster is greyed for now.

The selector's position in the right box lights in its colour: P red, R
orange, N white, D green, B blue.

Songs with Hebrew names show them: the song's font has Hebrew letters
(drawn from Noto Sans Hebrew, OFL-1.1), written right to left, Latin words
and digits among them left to right. Before, the letters the font lacked
were left out, and a name all in Hebrew showed nothing. Vowel points are
left out.

The electric power shows one decimal, with the display language's decimal
mark: `12,5 kW`, `-3,4 kW` recuperating.

The driving mode, the driving behaviour, the ECO state and the high-voltage
battery status are now declared in the app's manifest: the head unit
blocked them without a word, so the driving mode never showed. The battery
status is only subscribed to, never read: an iX3 has no getter for it, and
the Store refuses a manifest that asks for one. A test checks that every car
field the app reads is declared, with read only for what is read.

The odometer shows: MileageSupreme sends metres (an iX3: 5109921 for
5,109 km), read before as km and left out as past 2,000,000.

The log's notes say which song the readouts show each time it changes, from
which source (the phone's player or the head unit), and why the song was not
updated when that fails.

The driving mode in the band comes from the driving experience switch's
position: the FES fields read before hold each mode's settings, and named
SPORT (Sport's engine setting) on an iX3 in ECO PRO. Those, the driving
behaviour and the ECO state are only noted in the log.

New checkbox under CarPlay: "Map on the whole cluster (experimental)". Ticked,
the map fills the whole instrument cluster, over the gauges, from the next
head-unit start; unticked, the default, it stays in the centre of the
cluster as before. While it fills the cluster, the app shows, in the Inter
Display font, in two black boxes as high, one on the left with the speed,
large, and km/h under it, and one on the right built round the iX3
cluster's own black area there, with P R N D B below that area (the
selector's position lit); on an electric car or a plug-in
hybrid, the electric power in kW, the battery's own from the eDrive app once it
was opened, else estimated from the cluster's eDRIVE needle and
the iX3's most (210 kW driving, 134 kW recuperating; recuperating negative,
in green), above that area in the right box, over a rounded level bar as
the eDrive app's "Live battery usage" (-50 to 100 kW, its ends and 0
under it, a white mark at 0, green left from 0 recuperating, blue right
driving, magenta near 100 kW, with a glow); the high-voltage battery's charge and the range, from the eDrive
app when it is installed (its range while it is open; otherwise the car's
range and "-- %": the value read before was the 12 V battery's, and where
the car sends the high-voltage battery's is not known yet; the log's notes
have what it sends where it may be), on the left of a band at
the bottom, left of the cluster's seat-belt light: the range and the
charge over a bar as the eDrive app's (filled as far as the battery's
charge, the range over eDrive's estimate of a full battery's, blue to
magenta), and this drive's average consumption ("17,8 kWh/100km", the
unit smaller), from
eDrive's power over the distance (without eDrive, the board computer's,
which an iX3 sends as 0, shown as --; with the
display language's decimal mark; the log's notes have what the car sends,
to compare with the BC); on its right, after the cluster's own gear, the
date and time ("11/12/26 14:41") next to the outside temperature; in its
middle, the odometer ("ODO 24.318 km", grouped as the display language
does), from MileageSupreme's mileageSupreme, else SecureMileage's mileage,
when the car gives a plausible number (their shapes not known yet, read
by their names; the log's notes have them); when
the app cannot show them (no speed from the car, the app not running), the
map stays in the centre with the gauges around it. The box keeps clear of
the cluster's parking brake light and the date and time of its gear at
the bottom; the band's texts are as small as the cluster's own and on the line of its
gear and its seat-belt light at the bottom, and the band is black at the bottom, so the cluster's
own black area there blends in; the log's notes have what the car sends
for the gear, for B; no electric power is shown while the car sends
no reading for it (both shares above 0, as the iX3 parked does); Save logs has what the car sends for the electric power; a value the car sends is noted again only when more than its counters changed. In
the left box, between the speed and a faint line, the cruise control's
set speed, centred: its icon (a car under three lines), the speed and
km/h, green while it regulates, grey on standby, nothing while it is off
(drawn once what the car sends for it is known: until then nothing); under
the line, the song playing as the head unit shows it, from
any source (HmiMediaState's playerMetadata, its lines with their types: on
an iX3 with CarPlay, the artist and the album): the album's cover, a
rounded square, then two lines in a smaller font, the artist
above, dimmer, and the title below; the title and the cover from the
phone's player (CarPlay's or Android Auto's MediaPlayer, the cover the
JPEG the head unit writes for it under /tmp/mediaramdisk_hu/covers) while
it plays the artist the head unit shows or changed after the head unit's
lines (the head unit late), else, and when the head unit's changed and
the phone's player did not follow within 1.5 s, the head unit's two lines
and a note in the cover's place (one line, a radio station's, in the middle); each
line cut with "…" to fit; nothing with no song, and the song never holds
the map back. With the
song's time (HmiMediaState's trackProgress, else the phone's player's
currentItemTime; their shapes not known yet, read by their names, the log's
notes have them), a row under the cover as a video player's: a bar (played white,
a dot where it is) and "1:23 / 3:45", going on between what the car sends
while it goes on. In the band, left of the cluster's own gear, the
driving mode (ECO PRO in blue, SPORT in orange, COMFORT), from the
driving experience switch (FES statusFESDisplay, statusFESDriveDynamics,
statusFESDriveStrategy) when it names one; the log's notes have what they
send. The driver assistance's longitudinal guidance (ACC) and its mode
(FASuS) and the speed it shows (StatusDisplayXADAndSpeed) noted for the
log; the cruise control's set speed is shown from them once what they
send is known. The cover is
decoded at an eighth of its size (about twice as fast), and the previous
song's cover file, not yet written again for the next, not shown for it.
Its font has every Latin-1 letter (accents included). The log's notes
have what the head unit and the phone's player send for the song (each
change), the
head unit's main menu line, in short, the head unit's coverArt, and each
cover shown, with the time its decoding took, or why not. The JPEG
decoder is jpeg-js's (BSD-3 and Apache-2.0, `LICENSE-jpeg-js.txt`). Not yet tried on a car.

New checkbox under General: "Smoother map (experimental)", under Cluster
map. Ticked, the cluster map goes to the cluster as packed 4x4 colour
blocks, only those that changed (waze-on-cluster's always_packed): about a
third of the data, for more frames a second within the link's upload
budget, with a slightly softer picture. Unticked, the default, nothing
changes. It takes effect at the next head-unit start, and the row says
"(after restart)" while the render runs the other choice. Not yet tried on
a car.

## 0.11.3

On iDrive 8, the two checkboxes that do not work there are gone: **Hide
BMW's turn box** and **Keep HUD map over BMW's pop-ups**. The move buttons
are greyed when the HUD map has no room to move that way.

## 0.11.2

On iDrive 8, the page is in the head unit's display language.

## 0.11.1

On iDrive 8, the HUD map can be made bigger: **Size** goes from 45% to 100%.
Update both parts of Maps on cluster to use it.

## 0.11.0

Resize the turn card over the iDrive 7 map from 75% to 150%. Without
directions, moving the size shows an example.

## 0.10.1

On iDrive 8, choose Cluster or Cluster and HUD for CarPlay. Size and
position apply to the experimental HUD map. BMW controls the cluster.

## 0.10.0

Highlight a setting to see an illustration and a short explanation beside it.
**Show on**, **Turn card** and **Cluster map colours** open in place so you
can preview each choice before applying it.

## 0.9.1

On supported CarPlay setups, choose **Turn card → From map app (CarPlay)**
to give your iPhone more room and let the map app show its own directions.

## 0.9.0

While a map layout an app installed waits for your phone to connect again,
the General section shows **Map layouts: Applies at next phone connection**.

## 0.8.0

**Turn card** is a drop-down of **Off**, **Below the arrow** and **At the
top**.

Android Auto's **Zoom** is a slider: to the left shows more map, to the
right bigger text.

CarPlay has **Cluster map colours**, a drop-down: **Dark** (the default)
keeps the cluster map dark, as BMW has it, **Light** keeps it light, and
**Auto** follows the car's day and night. Needs the waze-on-cluster released with it; with an older one the
row is greyed.

CarPlay has **Same Apple Maps view on both screens**, taken at the iPhone's
next connection. If CarPlay keeps disconnecting with it, it turns itself off
and the row under it says so.

## 0.7.2

While BMW's navigation guides a route of its own, the cluster and HUD maps
are hidden and the status says **Hidden while BMW navigation guides**; they
come back once the route ends. Needs the waze-on-cluster released with it.

## 0.7.1

While the turn card is on and the navigation guides with the map on the
cluster, the cluster's central display area set to Off or Assisted Driving
View leaves the card without manoeuvres; a line under **Show an example**
then says what to set instead. Needs the waze-on-cluster released with
it to show; with an older one there is no line.

## 0.7.0

**Turn card** (At the top, the default, Below the arrow or Off) draws the
next manoeuvre, the arrival time and the time left over the cluster map,
over Android Auto's only once you choose a place; **Show an example** shows
one for 10 seconds. With CarPlay, Apple Maps, Google Maps, Waze and Yandex
Maps put the car's arrow in the middle of the cluster map.
Requires the waze-on-cluster released with it.

## 0.6.21

Starts sooner and uses less memory once the Store's deploy tool builds it with a fast start: half the code to load, and its first steps run side by side.

## 0.6.20

The app opens faster and uses less background CPU and memory by preparing the Logs QR code only when Logs is opened and backing off driver-profile checks when no user is signed in.

## 0.6.19

The app uses less background CPU and memory, loads translations only for the active language, and generates the Logs QR code faster.

## 0.6.18

The Status rows say Not supported only where the patch cannot be applied,
and why: `Not supported on this head unit`, `Not supported — no cluster
display`, `Not supported — this cluster`, or `Not supported — this
CarPlay version` (`this Android Auto version`). A patch turned off with
Remove patch reads `Removed`, a cluster that shows the map by itself
`Built in`, and a failure `Failed — press Patch to try again` where Patch
can retry it. Neither section offers Patch where it is not supported or
built in.

## 0.6.17

With Own settings for this driver in use, the page loads the current
driver's settings each time it opens and follows a driver change at once,
and a Show on or HUD change is saved only for the driver in use, so it no
longer ends up in another driver's settings and comes back a few seconds
later. If the driver profile can't be read, these settings stay greyed and
the page says `Driver profile can't be read`. Requires the next
waze-on-cluster.

## 0.6.16

Android Auto: Patch, Remove patch, Zoom and Hide phone's turn card can be
changed again while a change waits for the head-unit restart; one restart
applies the last choice. The cluster map row stays on while Android Auto
still runs its patch until that restart.

## 0.6.15

When boot recovery removes the Android Auto patch because Android Auto
crashed with it, Android Auto's Status reads `Removed — Android Auto crashed`.

## 0.6.14

A Patch or Remove patch that fails shows the reason.

## 0.6.13

`Untested version` is gone from CarPlay's and Android Auto's Status: Maps
on cluster patches every software version of the car it can check, and
removes the patch by itself if the head unit then fails to start. Requires
the next waze-on-cluster.

## 0.6.12

The cluster's safe area is back to 504x368 at (286, 72); a smaller area made
Apple Maps show a black or card-only cluster.

## 0.6.11

Apple Maps and Google Maps keep their arrival time, road names and turn
card inside the part of the cluster map you can see, from the next
head-unit start.

## 0.6.10

Waze on cluster is renamed Maps on cluster, with its name translated in
every language, since it shows the map of Waze, Google Maps or Apple Maps.
Your settings stay as they are.

## 0.6.9

CarPlay's Status shows `Update needed` while the CarPlay patch on the car
lacks the arrival time on the cluster map; its Patch button adds it. With
the patch, Apple Maps and Google Maps show your arrival time on the cluster
during a route.

## 0.6.8

A plainer description in the Store: on supported cars the map turns on by
itself after you install the app and restart the head unit.

## 0.6.7

Keep HUD map over BMW's pop-ups, a checkbox in HUD. Unticked, the default,
the HUD map steps aside while BMW's HUD media and list pop-ups show, such
as the media source list, and comes back after they go; it
never steps aside for route guidance. Ticked, it stays shown over them.
Kept for the next start, and per driver profile with Own settings for this
driver.

## 0.6.6

Show on gets **Off**: the map leaves the cluster
and the HUD at once and BMW's own content comes back, with no CarPlay or
Android Auto reconnect and no restart, for a phone that keeps sending its
map after the route ends. Cluster, HUD or both again shows the map with
the phone's next frame. Kept for the next start, and per driver profile
with Own settings for this driver. While Off, the HUD's size and position
and Hide BMW's turn box are greyed.

## 0.6.5

The Store shows the app's icon while it is not installed.

## 0.6.4

Map settings per driver profile, after eroobeeroo's #41. Show on, the HUD
map's size and its position stay shared by every driver profile; Own
settings for this driver, a checkbox under Show on, gives the profile in
use its own copy, which the head unit switches to with the profile.
Unticked, the profile uses the shared settings again. Greyed while no
driver profile is detected.

## 0.6.3

The same app, built by the release that sets its version. Nothing changes
on the car.

## 0.6.2

The app's tile keeps its name in the Apps menu after the app manager stops
the app: the tile shows the name and icon the app manager gives it.

## 0.6.1

Android Auto's Patch is offered on an `Untested version` too, and patches
it; an install leaves such a version as it is. While Android Auto reports
any other conflict, Zoom out, Zoom in and Hide phone's turn card are greyed
and its Status names the conflict (`Changed by another tool`, `Not
supported on this car`, `Unavailable`), also while it is patched.

Remove patch, for CarPlay and Android Auto, is offered whenever something
of the patch is on disk, also while it waits for a restart (`Patched after
restart`). A patch waiting over the original is removed at once and the
Status reads `Not patched`; one waiting over a running patch leaves a
removal that waits too (`Removed after restart`). Requires
waze-on-cluster 0.9.1, which finds Android Auto's edit sites in any aapd
build, undoes the proven builds without their backups, and refuses a
removal of the tool while an edit of its own is left.

## 0.6.0

The map on the HUD, contributed by eroobeeroo and wesleyredhat. Show on, a
drop-down in General, chooses where the map shows: Cluster (the default),
HUD (experimental) or Cluster and HUD (experimental); with both the HUD uses
up to half the upload bandwidth, only what it needs. With the map not on
the cluster, `Cluster map: Off` and the Hide BMW's turn box checkbox is
greyed. A HUD section: `HUD map: …`, the Size slider (5 %
a step from 30 % to 85 %) and `Position: …` with Move left, Move right, Move
up, Move down and Centre, greyed while the HUD is off, and while the
cluster renderer keeps it off after errors (`HUD map: Disabled after
errors`). The settings take effect at once and are kept for the next
start, in a file of their own that waze-on-cluster 0.8 does not read, so
going back to it keeps working. These rows are in the head unit's display language, as is the rest
of the page. Requires waze-on-cluster 0.9.0.

The page's sections: General first, then HUD, CarPlay, Android Auto.
Restart head unit and its Restart row are the page's last rows, so nothing
above them moves when they show.

CarPlay's section shows `CarPlay Wi-Fi: 5 GHz` or `CarPlay Wi-Fi: 2.4 GHz`
while CarPlay runs over Wi-Fi and waze-on-cluster knows the band. On 2.4
GHz a line under it says `Audio may cut out. On your iPhone, turn Wi-Fi off
and on.` Saved logs include CarPlay's Wi-Fi band, the Wi-Fi interfaces'
counters and the kernel's Wi-Fi connection lines.

## 0.5.7

The map's capture starts at boot after the head unit's media bus is up,
ordered after BMW's own media services and never holding any of them up.
Requires waze-on-cluster 0.8.6.

## 0.5.6

When boot recovery removed a patch because the head unit kept restarting
with it, its Status row reads `Removed — head unit kept restarting`, in the
display language, also with part of the patch left, until its Patch button
applies the patch again. On a head unit that refuses the tool, `Not
supported on this car` comes first. Requires waze-on-cluster 0.8.5.

## 0.5.5

On a HIGH F car where waze-on-cluster 0.8.2 removed the patch at boot, the
update puts it back by itself: the app shows `Status: Patched after
restart`, and the map returns at the next head-unit start or drive.
Requires waze-on-cluster 0.8.4.

## 0.5.4

HIGH F head units are supported again, as every variant is; only a head
unit whose variant cannot be read shows `Not supported on this car`.
Requires waze-on-cluster 0.8.3.

## 0.5.3

Every word on both pages, and the tile's name, in the head unit's display
language: each language the iDrive 7 HMI offers, English where a language
has no translation. A change of the display language shows at once. Values
from the tools (reasons, addresses, numbers) are shown as they are.

## 0.5.2

On a head unit that refuses the tool (HIGH F, or a variant it cannot
read), CarPlay and Android Auto both read `Status: Not supported on this
car`, also while a patch from before is on disk or an apply of it waits
for the next start, which boot recovery turns into a restore; Restart head
unit stays offered while one is needed. Neither Patch button, Zoom out,
Zoom in nor the turn card checkbox is offered there; Remove patch stays.
`Cluster map: Unavailable` while the tool reports itself unsupported, and
the Hide BMW's turn box row is greyed. Requires waze-on-cluster 0.8.2.

## 0.5.1

The main page in three sections under header rows. CarPlay and Android Auto
have the same rows with the same words: `Status: …`, Patch and Remove
patch; Android Auto adds Zoom (`Zoom: 170 dpi`), Zoom out, Zoom in and the
Hide phone's turn card checkbox. General: `Cluster map: …` (the map the
shared render draws for either phone), the Hide BMW's turn box checkbox,
Logs, and Restart head unit with its `Restart: …` row. Info rows read
`Name: Value`; on/off settings are `Hide …` checkboxes; `(after restart)`
marks a value that waits for the next head-unit start. Both Status rows
use one set of words (`Patched`, `Not patched`, `Patching…`, `Patched after
restart`, `Failed`, `Not supported on this car`, …). Rows stay in place and
are greyed when they cannot act; while any change runs, every change in
both sections is greyed. Restart head unit, the last row, shows only while
a change waits for a restart; its row says when it failed, why, and when
the 10-minute limit allows the next. The log lines and the setup line are
off the main page; Start capture is on the Logs page. Restart head unit
asks the Node State Manager for a normal restart. Requires
waze-on-cluster 0.8.1.

## 0.5.0

Android Auto next to CarPlay: a line with its state (patched and its
density, off, pending, not supported on this car, untested aapd build),
Enable Android Auto, Disable Android Auto, Zoom out and Zoom in for the
density, and Hide turn card / Show turn card. Restart head unit also
activates a pending Android Auto change. Requires waze-on-cluster 0.8.0.

## 0.4.4

Hide BMW turn box: a checkbox on the main page. Ticked (the default), BMW's
own CarPlay turn-by-turn box on the cluster stays hidden while the Waze map
shows; unticked, it shows. The choice takes effect at once and is kept
across restarts and updates. While the cluster renderer keeps the box shown
(its mapping guard), the checkbox is greyed and labelled unavailable.
Requires waze-on-cluster 0.7.13.

## 0.4.3

A Logs page: Save logs saves an archive of the tools' logs, the journal
lines they keep and their status, and a phone on the car's Wi-Fi hotspot
downloads the saved archives from the address the page shows, as text and as
a QR code. Requires waze-on-cluster 0.7.11.

## 0.4.1

While CarPlay's stream is live but shows no map, the status says why, from
waze-on-cluster 0.7.2 on: "Stream lost — reconnect CarPlay", or "Stream
lost — restarting CarPlay" where the tool restarts CarPlay itself.

## 0.4.0

The page says to set Instrument cluster > Central display area to Map view:
the Waze map replaces the stock map while CarPlay streams it, and the stock
map is back when the stream ends or freezes. A frozen stream shows "Map
frozen — reconnect CarPlay". Requires waze-on-cluster 0.6.0.

## 0.3.1

The page says to set Instrument cluster > Central display area to Off: with
Map view, Route preview or Assisted Driving View there, the cluster shows its
own content in the centre instead of the map.

## 0.3.0

Installing the app from the Store installs the Waze tool and the cluster
renderer too. The tool writes the CarPlay patch as it installs, without
restarting CarPlay; until the next head-unit start the app shows "Patch
pending — reboot to activate". Enable map appears only when the patch is
off, unknown or out of date, Disable map only when it is on. When the install
leaves CarPlay unpatched (an unknown CarPlay build, or another tool starting
CarPlay), the app says why and offers Enable map. The Store can remove the
app and then the Waze tool, which restores CarPlay.

## 0.2.11

When a patch change waits for the next head-unit start, the app says so and
offers a Restart head unit button. A boot recovery service restores the
original CarPlay binary after repeated failed starts with the patch.

## 0.2.10

The map appears on the cluster by itself when CarPlay streams it and goes
away when the stream stops; there is no Show or Stop button. Disable map
turns the feature off.

## 0.2.9

Enable map sets the area where the phone places its guidance, so Waze's
next-turn banner stays visible between the gauges. Units patched with a
full-frame area are prompted to update.

## 0.2.8

The map is drawn in the cluster's native map area (1088x480), under the
gauges. Units patched at another size are prompted to Enable map again.

## 0.2.7

Enable map applies a single patch configuration, including the size the
phone renders the map at. Units on another panel setting are prompted to
update.

## 0.2.6

Enable map uses a single capture path; the capture mode row is removed.
Capture logs has its own button.

## 0.2.5

The status line reads "Patch state unknown — enable the map" until the patch
daemon reports, so the page opens cleanly.

## 0.2.4

After Enable map, the cluster stream starts with the CarPlay session. A patch
waiting for the next head-unit start reads "Patch pending — …".

## 0.2.3

The diagnostic capture window is up to 5 minutes.

## 0.2.2

Capture mode offers a UDP stream sink.

## 0.2.1

Capture logs: a bounded DLT capture, with its status and an early stop.

## 0.2.0

A capture mode choice for Enable map.

## 0.1.0

First release: a page to apply and revert the CarPlay patch, show and stop
the map on the cluster, and read both tools' logs.
