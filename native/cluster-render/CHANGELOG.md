# Changelog

## Unreleased

Use compact map indices with a temporal dictionary for packed RD maps.
Reuse endpoint colours and selector patterns independently and rebuild
references after a refused write. Keep the 5,500 KiB/s cap.

Rebuild the dense iDrive 7 square dictionary in raster order using
two linear selector rows. Prefetch independent block lookups for sparse
masks under contention. The field simulator now replays the 20 December
drive and reports held-out error by scheduler pressure.

Keep the native map original in a third shared slot during motion.
Schedule scans and colour fits independently using measured join delays.
Read the block ID and tag together and reuse consecutive equal square
IDs during dense indexing. Log borrowed
frames and worker wait percentiles. Replay the 0.9.2 drive with measured
helper admission and byte-dependent upload and flush costs.

Share native iDrive 7 experimental map planning and larger colour fits
with the existing packing helper. Back off after a long join. Keep the
same colour and detail decisions. Replay recorded CPU pressure in the
Google Maps lab and check every reconstructed RGB frame.

Add an opt-in native iDrive 7 map planner that prices both processing
time and upload bytes. Reuse low-error samples, fit moving blocks from
luma and local chroma, and rebuild the square dictionary in one pass.
Restore the normal RGB fit at rest. Check motion against an independent
scalar implementation and measure loss against the normal encoder.

Fix an out-of-bounds read when packing short images repeatedly. Add
opt-in native iDrive 7 map experiments for time-aware detail, bounded
RGB reuse and numeric frame traces. Compare them using recorded drives
and native video replay before enabling either on a head unit.

Keep map scanning, RGB packing and index preparation on the caller
thread after two samples with at least 60% runnable delay. Resume adaptive
helper selection after two samples below 50%, retaining learned costs.

Measure complete intervals between fresh map frames, including time
waiting for an offer, pacing and dispatch. Wake promptly when a pending
frame crosses its deadline before poll. Report overlapping CPU, runnable
delay and joins separately. Fix cumulative chroma counts in normal logs.
Keep rectangle grouping and prefetch details in verbose logs.

Select serial or parallel grouped key preparation by measured cost and
prepare hash slots before assigning IDs. Reuse SIMD selector counts for
RGB fitting and adapt packing batch sizes to load. Include refinements and
time outside measured stages in map replay projections.

Share tile rows dynamically and keep comparing scan modes during CPU
contention. Build luma change masks during SIMD classification and prepare
grouped dictionary keys in parallel. Keep the recent-ID cache off except
for diagnostic trials. Report worker CPU, queue and join times and use
the latest drive's workload and runnable delays in the replay analysis.

Keep measuring one and two threads under severe load. Share pending
block rows dynamically and reuse unpacked SIMD channels for RGB fitting.
Report row shares, late helpers and packing costs by path. Sample grouped
dictionary resolution with and without the recent-ID cache when statistics
are enabled.

Choose serial or two-thread native map packing by measured cost. Reduce tile
policy checks, classify uniform RGB blocks during conversion and cache
grouped dictionary IDs. Report per-stage CPU time and helper join time,
and condense active map thread statistics to one line per interval.

Use CPU RGB packing by default with at most one packing helper. Group
native map IDs at 20 fps as well as 24 fps. Report per-thread CPU time,
run-queue delay and context switches with native map statistics.

Adjust CPU parallelism to the renderer's run-queue delay and batch RGB
conversion on dense rows when frames run late. Reduce tile planning and
dictionary work. Support worker-side DMA-BUF mapping and smaller GPU
batches. Retry timed-out jobs on the CPU and back off GPU restarts.
Validate the replay model against later windows of the car session.

Reuse filtered map regions and group IDs on the native panel. Prepare
the next picture earlier and balance dictionary lookups across CPU
threads. Retry a failed GPU warm-up once while the CPU keeps drawing.
Compare the 24 fps replay against stage times from the car.

Use the Google Maps CarPlay demo at its native 24 fps as the primary
map benchmark. Check every fresh frame, upload cost, cadence and image
quality. Allow grouped IDs from 24 fps and average low-contrast patches
under bandwidth pressure.

Replay decoded navigation videos in the native map benchmark. Compare
pairs and squares on the same Waze, Apple Maps and Google Maps inputs,
counting fresh updates separately from repeated samples and refinements.

Compare native map simulations against aggregate renderer logs, including
covered areas, changing detail, peak loads and sustained upload pressure.

Send repeated groups of four map blocks together on the native panel at
24 fps and above. Keep the same compact colours, fall back to pairs or
individual blocks when needed and skip unused entries on rebuilds.
Refresh noisy colours sooner after a large first frame.

Reduce small colour variations on native maps that exceed the upload
budget. Keep the original for a full refresh when motion stops. Simplify
SIMD selector comparisons and add a reproducible map benchmark with
rotation, decoder noise, bandwidth accounting and image checks.

Use measured upload sizes to spread peripheral map detail over successive
updates. Prepare a published frame during the previous flush and reuse
a worker for adaptive dictionary lookups. On supported hardware, read
map rows from a shared DMA-BUF texture during RGB packing. Report
transfer mode, dictionary costs and upload budget in the renderer log.

Balance CPU packing by changed blocks and search existing dictionary
entries in parallel on large updates. Limit rectangle grouping to sparse
rows and defer more peripheral detail after slow updates. Keep change
detection on the CPU, allow one GPU restart and test DMA-BUF import
with a synthetic image during worker startup.

Measure each native map planning phase and compare one and two CPU
threads on the head unit.

Retry timed-out GPU packing after a pause and verify the new worker
against the CPU. Adapt the wait and work split to transfer size and
recent timings. Pipeline large jobs through alternating buffers and log
GPU timing and DMA-BUF capabilities. Remove the experimental motion
estimator and speed up repeated dictionary lookups.

Estimate packing costs per update and periodically retry the GPU. Pack
disjoint ranges on the CPU and GPU in parallel, transfer just the required
atlas rows and synchronize at readback. Report predicted and measured
times alongside CPU, GPU and split decisions.

Reuse consecutive compact dictionary IDs and send changed index pixels
separately from appended dictionary entries. Trim scattered updates to
RGBA boundaries within the existing write budget.

Try GPU RGB compression on large native iDrive 7 panel updates. Keep
the CPU in charge during warm-up and verification, on small changes
and while recovering from worker timeouts. Record decisions in the renderer log.

Speed up compact map indexing for repeated blocks and avoid scanning
unchanged dictionary rows. The ES 3 map decoder can skip a texture
read for flat colours without sharpening. The ES 2 sharpening shader
shares the centre block across neighbouring pixels.

Speed up compact map planning for 16-pixel-wide tiles. Check faint
changes in groups when the previous image rules out a black block.
The same updates remain eligible for immediate display.

Map statistics compare colour variation and exact block repetition in
aligned 4x4, 8x8 and 16x16 regions without changing the packed picture.

Reuse the initial selector counts when a compact map block retains both
RGB565 endpoints after the SIMD refit. Packed bytes stay unchanged.

Map statistics now measure how often small chroma variations could use
a simpler fit, the resulting RGB error and how often repacking barely
changes a block. Report incomplete four-block runs separately.

Pack four compact map blocks at a time from constant chroma on SSE4.1
and newer. Skip the RGB fit for flat fills and well-separated two-tone
edges. Keep the scalar output byte for byte and report block counts
with the existing map statistics.

Fuse compact map tile comparisons and block marking. Use negotiated
cover hints for exact equality checks, shortcut flat SSE blocks and
update sparse dictionary banks incrementally. Report preparation time
for fresh map writes in video stats.

Keep clean tiles out of dense compact map updates and reuse unchanged
blocks at reduced sizes too. Send weak changes over black blocks without
waiting for the side budget or the quiet-tile deadline.

Group map diagnostics into five-second windows without slowing dashboard
statistics. Skip idle windows unless verbose logging is on. Avoid locking
the shared backlog on polls with no new lines.

Decode compact map blocks with integer operations on GLSL ES 3.00
when enabled. Keep the ES 2 dictionary decoder on shader refusal.
Reuse the centre block for sharpening within its 4×4 footprint.

Use SSE4.1 endpoint selection and vector selector packing on x86.
Share larger sparse fits across the existing packing workers. Update
native dictionary IDs directly from the changed block mask and stop
planning a tile size once it exceeds the write limit.

The fixed native panel prioritises the centre and strong changes when
upload or staging is slow. Moderate changes at the sides use spare
capacity. Revisit extra deferred detail within 150 ms subject to pacing.

Skip vertical searches on sparse changes and delayed refreshes. Pack
four neighbouring blocks together with SSE2 while keeping the scalar
colours and selectors. Reuse unchanged gaps and verified vertical moves.

Measure compact map latency from offer through flush on a monotonic
clock. Log the separate costs of preparing native panel updates when
video statistics are enabled.

Compact map updates skip the unchanged gaps between separate write
regions when converting colours and packing blocks.

Map updates can now reuse repeated blocks on the full panel and HUD,
including adaptive sizes, Compact Blocks and palette maps with scrolling,
smooth motion, half-size sides and smooth enlargement.

Video statistics now include the number of times the upload budget
deferred a write during the interval. Older clients can ignore it.

The upload budget now counts the rows already accepted when a scrolled
map update is refused partway through.

The log's upload line (and the trace before a removal) counted KB/s per
sample, each sample a little over a second (the first tick 1000 ms or more
after the last): about 5 % high on the car (5830 logged for about 5540 sent).
It now counts over the time the samples covered. The cap is unchanged.

The map kit can fill the whole 1920x720 cluster panel with a map up to
1920x720 (`map_quad` and `texture_size_error` with `full_panel`), for
waze-on-cluster's experimental map on the whole cluster. Nothing changes
for producers that do not ask for it.

A map sent as packed blocks can ask to be drawn sharpened (`sharpen`,
optional, off unless asked). If the cluster refuses that shader, the map is
drawn as before.

A map sent at the size it is shown can ask to be drawn from an adaptive
palette of 64 colours (`palette`, optional, off unless asked): it goes as
indexes of 6 bits a pixel, about the bytes of packed blocks, but sharp and
with no 4x4 blocks, and its colours follow the map, day or night. If the
cluster refuses that shader, the map goes as packed blocks.

A palette map can also ask, each optional and off unless asked, to be
scrolled (a map that moved up or down sends only the rows it gained), to
glide smoothly into place between updates, and to send its sides at half
size; and to have its frames and bytes a second sent back. If the cluster
refuses that shader, the map is drawn with the plain palette.

A palette map sent smaller than it is shown can ask to be enlarged smoothly
(`upscale`, optional, off unless asked) instead of by the nearest pixel. If
the cluster refuses that shader, the map is enlarged by the nearest pixel.

## 0.11.0

An app that hosts the map can name the place for its turn card there, and the
map's producer is told where.

## 0.10.0

An app that hosts the map can name the map layout it wants there, and the map's
producer is told which one.

## 0.9.14

If the cluster stops responding while the map is moving, later drives use
a lower upload limit even when the map was only on the HUD or had just
stopped updating.

## 0.9.13

On iDrive 8, a widget that opts in is shown again after a wake, a layout
change or a cluster warning, until the driver picks another one.

## 0.9.12

`/run/cluster-render/stages.txt`, collected with the saved logs, shows in
10-second windows how long each step of the map's upload takes, in wall and
CPU time, and the frames and bytes each window carried.

## 0.9.11

The map's upload slows down when the cluster answers late or stops taking
data for a moment, and speeds up again once it keeps up.

## 0.9.10

The log records, second by second, how the connection to the cluster keeps up
with the map's upload and how fast the cluster answers.

## 0.9.9

A cluster that stops answering also lowers the upload for later drives when
the head unit is restarted before it comes back.

## 0.9.8

When the cluster stops answering mid-drive while the map uploads, later
drives upload a step slower, so a cluster that cannot keep up stops losing
the map.

## 0.9.7

Maps on cluster can send just the changed parts of a moving map, share
repeated colours and details within a frame, and restore the sharp picture
in stages when bandwidth is tight.

## 0.9.6

On iDrive 7, **Hide BMW's turn box** keeps working after repeated seat-belt
warnings. BMW's warning display still takes priority.

The renderer reports an invalid upload cap, floor or step at startup so a
typo cannot silently disable the upload limit. An explicit cap of 0 still
means no limit.

## 0.9.5

`/run/cluster-render/counters.txt` holds what the layers have uploaded since
the start, so Maps on cluster's Save logs can show the upload of each
second.

## 0.9.4

On iDrive 7, the cluster map no longer stays black after a head-unit restart: when BMW's navigation map fails to load into the map area, which makes the cluster hide that area, the map is mapped again and shows.

## 0.9.3

On iDrive 7, the log keeps RAMSES's own lines (the connections to the instrument cluster, the resources it asks for, warnings), up to 60 a minute naming our scenes and 60 others, and the scenes' states once a minute, so a map the cluster stops drawing while it still lists it as shown can be traced.

## 0.9.2

With a moving map on both the cluster and the HUD, the HUD's frames go as packed blocks while the cluster waits for upload, a third of the bytes, so the cluster map no longer drops to half its frame rate and the HUD keeps its own. Otherwise a HUD video goes exact, alone past the cap too.

## 0.9.1

The log file on the head unit's flash takes at most 512 bytes a second (64 KB in reserve), so no run of repeated lines can wear it; the journal still gets every line. A display that keeps refusing writes or flushes is logged at most once every 10 s, and the RAMSES lines past 30 a minute are counted in one line with the next line kept.

## 0.9.0

On iDrive 7, the instrument cluster gets new app shaders in bursts of up to 16 and the rest a few at a time, so a theme with many shaders, or the cluster coming back after a restart, no longer stalls it into another restart; an app with up to 16 shaders of its own shows at once.
On iDrive 7, an app whose layers keep making the cluster and the HUD restart is kept off them until the next ignition cycle, and the other apps keep drawing; it gets a `quarantine` event with the reason.

## 0.8.25

When the cluster keeps failing to load the map or HUD (as after the cluster restarts with the head unit), the renderer offers the picture again and reconnects to the cluster, instead of asking again forever with nothing on screen.

## 0.8.24

The remembered upload ceiling is kept per head-unit software version only.

On head-unit software without vsomeip 3 (2019 software), the service stays idle and answers every app with Not supported, instead of failing at each start.

## 0.8.23

On iDrive 7, the HUD map steps aside for all of BMW's HUD pop-ups, not only its lists: calls, apps' pop-ups such as Traffic Camera Information, and the xOffroad and M Drift widgets stay on the HUD while they show, and the map comes back 1.5 s after they go. Keep HUD map over BMW's pop-ups keeps the map shown over them, and on the standard HUD `hud_yield_slots = 0x322` in the local conf gives way to the lists alone.

## 0.8.22

On iDrive 7, the map on the cluster steps aside while the cluster shows BMW's assisted driving view (cruise control, Driving Assistant), as BMW's own map does, and comes back 1.5 s after the view goes. `map_yield_slots =` (empty) in the local conf keeps the map shown under the view.

## 0.8.21

On iDrive 7, the HUD map works with the F Series HUD (seen on a 1 Series F40) without any setting. With the new default `hud_slot = auto`, the HUD starts on slot 0x323 and moves to 0x373 (480x240, giving way to 0x371 and 0x372) when the cluster reports 0x373 in use and 0x323 not for 10 s. Cars with the standard HUD stay on 0x323 as before. The move is logged once and shown in the status. The HUD's clients reconnect once and get the new size. The three lines `hud_slot = 0x373`, `hud_size = 480x240` and `hud_yield_slots = 0x371,0x372` in the local conf still force it, and `hud_slot = 0x323` forces the standard HUD.

## 0.8.20

When the cluster's display service goes away while the map or another app's
layers are shown, the log keeps the 30 s before it second by second, as it
does for a removal.

## 0.8.19

Build checks guard against timed-wait clock mismatches on iDrive 7.
On iDrive 7, apps can open windows through every layer on the cluster with the new `cutout` op, so the cluster's own pop-ups (Check Control messages) show through a layout that covers the panel.

## 0.8.18

The cluster keeps every app's layers on screen again on iDrive 7, instead of dropping them about 10 seconds after they appear and showing them again 30 seconds later.

## 0.8.17

Cluster video, text, and scene rendering use less CPU, GPU, and memory while drawing and idling, with smaller installed binaries and fixes for animation cleanup on iDrive 7 and logging/shutdown races.

## 0.8.16

A drive that starts at an upload ceiling remembered from earlier drives writes within that ceiling from the first frame, which keeps the cluster from dropping the map every minute or so.

## 0.8.15

The cluster renderer uses less CPU and memory while drawing and idling, writes logs without stalling frames, and installs a smaller package.

## 0.8.14

A host from layers sent with `hide` and `shown` 0 hides the hosted picture
while its target is on screen with a layer of the app drawn there, rather
than putting it back on its own slot under the app's layers: a cluster
theme on a page without the map widget then has the map shown nowhere,
and Maps on cluster sends no frames for it. Any app's shown host of the
same picture wins over it, on any target. It goes back to its own slot, as
without `hide`, when that target leaves the screen, the app's layers there
all hide, or the host ends. The hello's `host_hide` 1 says the service
takes it.

A video layer's `fresh_ms`: when its target is written again after it was
not, a frame that came before waits up to that long for a newer one, so a
map shown again is drawn with its newest picture first; the target's
other layers are written meanwhile. The hello's
`fresh_ms` 1 says the service takes it.

## 0.8.13

The service runs in the head unit's slice for standard services, level
with the HMI.

## 0.8.12

`--skip` shows a scene file's animation sequence at its end on iDrive 7: at
once in an animation system without a clock of its own, also when nothing
plays in it, and within 250 ms in a real-time one (its last 250 ms play; one
already in its last 250 ms, or ended, is left as it is).

## 0.8.11

Text layers: an app sends a font once (an `r8` atlas and its glyph table)
and then only its strings; the service lays each line out (advances,
kerning, alignment, UTF-8) and draws each glyph as two triangles, so a
line holds up to 256 glyphs (64 by default) instead of 14, a change sends
the string alone, and a frame samples the atlas once for each pixel a
glyph covers. Fonts may be distance fields, sharp at any size. The text
helpers of both clients use them; the hello's `text` 1 says the service
takes them.

## 0.8.10

A scene file's layers can have a band of their own above the file: the
`scene` field `over_order` draws the `overlay` and `alert` layers in passes
from that render order up, while `ambient` and `content` layers stay at
`layers_order`. A file can then draw its own artwork between hosted content
and an overlay. Without the field nothing changes; the hello's `over_order` 1
says the service takes it.

## 0.8.9

On iDrive 7, the service keeps seeing which of its scenes the cluster draws
while the car's DLT logging is off, so a map the cluster stops drawing at a
route's start is asked for again within about 2 seconds instead of staying
black.

A scene file's own animations can be played: the edit line `--play NAME`
starts the animation sequence `NAME` the file was saved with and `--skip
NAME` shows its end at once. In an animation system without a clock of its
own, the service sets its time once a tick, so the play never depends on the
display's clock. These lines are applied once and never kept; the hello's
`scene_anim` 1 says the display can play them.

## 0.8.8

A video layer's frames go to the service through memory both share instead
of through its socket, which takes less CPU for each frame. Clients and
services without it keep sending and taking whole frames on the socket.

With nothing shown, requested or due, the service wakes less often, and on
iDrive 8 it dispatches the cluster's events less often while it offers
nothing. The status file is written only when its text changes.

## 0.8.7

On iDrive 7, a cluster app's finished animations no longer stay in memory
after its session ends: they used to pile up across sessions, a few hundred
KB each, until a later app animated enough to replace them. Once the cluster
has nothing of an app's to show, the service also gives the memory it freed
back to the system, about 1.5 MB after a session.

## 0.8.6

Mesh parts can draw instances on iDrive 7 as shipped: the cluster draws
GLSL ES 3.00 and instanced draws. `instancing = 0` in `cluster-render.conf`
turns them off. On iDrive 8 they stay off unless `id8_instancing = 1`.

## 0.8.5

A text helper for both client libraries: an app sends a font once (from
glyph bitmaps, a monospace grid or a BMFont) and draws strings from it in
effect layers, laid out with the font's advances and kerning, each change
of string under 700 bytes.

Shared values: an app's float or vector that uniforms of several of its
layers and mesh parts follow, set or animated once for all of them, so a
glow, a colour or a level drawn in many places stays in step.

Cube maps: an asset of six square faces that effect layers and mesh parts
sample by direction, for reflections and environment lighting, sent once.

A mesh part can draw lines, a line loop, points or a triangle strip as well
as triangles, and draw its geometry up to 256 times at once (instances),
for gauge ticks, star fields or rows of identical shapes sent once. What
the mesh layers on a target draw is bounded: a part's indices times its
instances, a layer's parts together and every mesh layer on the target.
Effect layers and mesh parts take GLSL ES 3.00 shaders.

Animations can be eased (`ease_in`, `ease_out`, `ease_in_out`) or follow a
smooth curve through their keys, played by the cluster with nothing sent
per frame. A mesh part can follow another part or a pivot that draws
nothing, so one animation moves everything attached to it. On iDrive 7,
replacing or stopping an animation (a needle sent a new value) no longer
makes every animation on the cluster again each time: a replacement sends
its own keys, and only once the replaced and stopped ones' keys outnumber
the live ones' are the live ones made again, a few at a time. Animation keys
go within a share of the upload cap of their own, split between the
targets, so animations and writes never wait on each other, and together
stay within the cap.

## 0.8.4

The cluster map no longer keeps disappearing about 2 seconds after it shows,
which could go on for minutes after a head-unit restart with a cluster theme
installed. The service no longer takes the map down as not drawn while the
car's logging has RAMSES's messages turned off, since it cannot see then
whether the cluster draws it.

The C++ client library sends every repeated map frame to a service without
repeats, also one that comes while the frame before is still being sent;
it used to drop it.

## 0.8.3

Canvases: an app's effect and mesh layers can draw into an off-screen
picture of its own, which its layers on screen then show like an asset.
A canvas can have its own depth and stencil buffer, for masks and depth
tests that never touch the display's, and can be drawn once and kept until
something it shows or samples changes. A canvas drawn every frame is
skipped while nothing shown samples it. The client libraries send canvases
only to a service that takes them.

## 0.8.2

An app that draws the cluster with layers only, such as a cluster theme,
can show another app's picture (Waze's map) inside it with no scene file:
`host` with `into`. The picture is drawn under the app's layers, and goes
back to its own place when the app hides its layers, ends the host
(`unhost`) or exits, or the panel is taken. Of several such apps the one
drawn highest over the picture wins, and an app showing a scene file that
hosts the picture wins over them; the `hosting` event tells each app why it
waits.

## 0.8.1

Effect layers and mesh parts choose how they blend (presets such as
`premultiplied`, `max` and `subtract`, or their own factors and
operations) and which colour channels they write, and a part its depth
test. Assets can be sampled with mipmaps (the service makes the levels of
`rgba8` and `r8` assets; a compressed one brings its own), mirrored, with
each axis wrapped its own way and anisotropically. A shader is at most
64 KB.

## 0.8.0

A layer can ask for upload bandwidth while it is shown (`others_fps`): the
other apps' videos are then written at most that many times a second, 15
at the least, until the layer is hidden or goes or its app exits. The apps
held are told (`fps_cap`).

## 0.7.0

A layer can ask for its target's scene to stay loaded on the cluster while
nothing shows it, so the target appears without loading again when a layer
wants it (`preload`).

