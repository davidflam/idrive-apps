# cluster-render

Cluster renderer draws apps' content, such as the
[Maps on cluster](../../apps/robertn_waze_cluster) map, on the instrument
cluster and the head-up display of a BMW with iDrive 7 or iDrive 8.

You don't install or use it on its own. The Store installs it with the apps
that need it, and there is nothing to set up. If something an app draws doesn't
show, follow that app's instructions; for Maps on cluster, see
[If the map doesn't show](../../apps/robertn_waze_cluster/README.md#if-the-map-doesnt-show).

## Experimental native panel update planning

The 1920×720 iDrive 7 panel plans changes in 16×16 tiles of the YUV
atlas. Eligible scans use either the compositor alone or the compositor
and one persistent thread claiming tile rows from the same queue. The
compositor withdraws work if it finishes before the helper wakes. Only
the compositor updates deadlines, final block masks and the upload budget.
Normal and contended scans learn independently, with separate histories
for early-exit scans and scans building exact change masks. Each alternates the first eight eligible calls,
discards the first pair for warm-up and uses two threads when their
smoothed total planning time is at least 5% lower. Every 32nd call tries
the other mode. Hidden regions use the serial path.

For native shared slots, the compositor samples its own run-queue delay
from `/proc/thread-self/schedstat` at most four times per second. Two
samples above 50% of the interval select the contended scan history,
a single dictionary pass and delayed prefetch until flush.
Two samples below 35% restore normal scheduling. Unavailable or reset
counters restore the normal policy. Missing counters are retried after 5 s.
Two consecutive samples with at least 600 ms/s of runnable delay select
the severe load history. Two below 500 ms/s leave it. All three load
bands can try both modes starting at 8,192 blocks. No process priority or system-wide scheduling setting changes.

Eligible native CPU packs compare elapsed microseconds per block for one
and two threads. Histories are separate by load, batching and block count
(cuts at 16,384, 24,576 and 40,960). Alternate ten eligible calls, discard
the first pair for warm-up and try the other mode every 32nd call. A
helper must save 5% to win and must remain faster to stay selected.
Small jobs and unavailable helpers do not train the comparison.
Both threads claim four block rows at a time on the native panel.
The caller drains unclaimed rows even when the helper starts late or
loses its CPU. It waits for an outstanding claim before returning.

With native map statistics enabled, the renderer samples the main thread
and map helpers under `/proc/self/task` every five seconds. After a
baseline, one `thread load` line lists the main thread and active map
helpers. For each name and TID the four deltas are CPU and run-queue
microseconds, then voluntary and involuntary context switches. New
threads and counters that move backwards need a fresh baseline.

`cpu layer` reports main-thread CPU microseconds per write. Preparation
includes marking and shift search. Upload includes remaining staging
work. Flush covers the interval through commit. CPU time and run-queue
delay overlap the existing stage wall times. `pack layer` gives calls,
blocks and elapsed microseconds for serial and dual CPU packs. `severe`
splits severe calls by serial/dual dispatch. `rows` splits dual block rows
by caller/helper. `late` counts dual dispatches with no helper rows.
`join_us` is included in dual time. `fast_policy_tiles` counts direct
admissions under contention.

`codec layer` splits packing calls/blocks/us by full, masked and batched
masked dispatch. `rgb_flat` counts uniform shortcuts and `rgb_fit` the
remaining fits. With statistics enabled, grouped dictionary resolution
alternates the recent-ID cache off/on for eight passes per layout, reuse
mode and size band, then enables it once per 16 passes. Compare
`cache_off` and `cache_on` calls/groups/us at similar group counts.
These times are part of indexing. With statistics off the cache stays off.

Grouped dictionary keys are prepared in 256-group batches by the caller
and the existing index worker for at least 4,096 selected groups. If the
worker starts late the caller can finish every batch. The release and
allocation passes still walk the original group order to keep IDs stable.

In `helpers layer`, each triple for `scan`, `pack` and `keys` gives
worker CPU time, worker runnable delay during the job, and caller join
time in microseconds. Wait counters require Linux schedstat. Missing
or reset counters contribute zero. These times overlap stage wall time.
The `rows` and `groups` pairs give caller/worker work shares for the
tile scan and grouped keys. `prep` gives parallel dispatches, total
preparations and their elapsed microseconds.

For exact masks, unchanged tiles skip the policy and changes above 32
bypass the side budget when its maximum threshold is 32. Weak changes
retain the normal settling and budget decisions. On SSE2 a full 16×16
luma tile produces its sixteen 4×4 change flags during the delta scan.
The bounded policy tests the vector against 32 before computing the
exact peak for weak changes. The chroma footprint and partial tiles
keep their exact per-byte masks.

When smoothed processing time exceeds one frame interval, convert dense
masked rows in one RGB span and fit only the marked blocks. This avoids
small conversion tails. A row needs at least one third of its blocks marked.
Fully marked rows keep the constant-chroma shortcuts. Stop batching below
80% of the interval. Both paths preserve the same packed pixels.
`load layer` reports successful scheduler samples, plans under contention,
single-pass indexing requests and CPU rows converted in batches.

In the renderer log, `planner layer` counts all plans including empty
ones. Times are in milliseconds. `slot` covers acquiring the frame,
`sample` the initial density estimate, `scan` the separate parallel scan,
`policy` the ordered tile decisions (including comparison on serial
calls), and `merge` the budget pass, rectangle construction and deadlines.
`serial_total` and `parallel_total` are means for each mode, excluding
slot acquisition. Zero calls in a mode produce a zero mean. Compare
similar scenes. The older `native layer` plan time covers only writes
and includes preparation outside the planner.

On C++ clients that publish shared frames after copying, the renderer
can prepare one waiting atlas while it flushes the previous frame.
On fresh patches with at least 8,192 marked blocks it also looks for a
published successor before RGB packing and again before indexing.
The `early` count records copies started before the flush pass. The
helper never releases a slot or changes the displayed frame.
Only the slot message makes it eligible to display. Read `prefetch layer`
for copies started, matching pictures used and copies ready at arrival.
A copy started in one reporting window may be used in the next.

On large masked updates the renderer probes immutable dictionary entries
with one or two threads. It reuses a helper and compares time per block.
With two threads the helper and compositor claim chunks of 512 candidate
indices. A 16-bit tag rejects unrelated keys before fetching the block.
A match still requires exact equality. Misses are inserted on the
compositor thread in a stable order.
`dictionary layer` compares the direct fallback plan with the selected
plan in bytes. Switching out of an indexed texture may require a full
direct upload. The two byte counts describe those alternatives before
the flush. Probe times are totals in microseconds and form part of
`native layer` index time.

On encoded rows up to 25% dirty, dynamic programming compares contiguous groups
of changed spans. The cost is bytes plus 64 equivalent bytes per write.
The renderer compares complete plans after vertical coalescing and
keeps the original on a tie. The 64-write limit and coarse fallback
remain in effect. `rectangle DP layer` reports the reduction in planned
writes and the extra clean bytes included in selected groups.

### Grouping block IDs on the native panel

At a requested rate of 20 fps or higher, a fixed 1920×720 map with
dictionary support can send one ID per 2×2 square of 4×4 blocks. A
square stores two horizontal pairs of original block IDs. The shader
reads only the pair for the current row. Colours and selectors stay
unchanged. Both grouped layouts cost one extra texture lookup compared
with individual IDs and share up to 525.25 KiB of additional CPU storage
when the cache is enabled.

The 960×180 RGBA texture keeps its colour dictionary at row 45. Both
ES 2 and ES 3 use `u_indexed` to select a layout. Each group ID is a
little-endian 16-bit value.

| Value | Layout | ID rows | Group table |
|---|---|---|---|
| 3 | 21,600 squares | 0–11 | Rows 12–44, up to 15,840 squares |
| 2 | 43,200 horizontal pairs | 0–22 | Rows 23–44, up to 21,120 pairs |
| 1 | 86,400 individual blocks | 0–44 | None |
| 0 | Direct blocks | None | None |

Sparse patches retain the current groups. The CPU releases references
from changed selectors before allocating replacements. Only unreferenced
IDs can be recycled. The `pair_recycled` counter includes both layouts.
After more than 8,192 deleted hash entries, the CPU compacts its search
table without changing the IDs visible to the shader. If the group
table fills up, the encoder rebuilds it from all current IDs, trying
squares first, then pairs and finally individual IDs. It restores unused bytes from the
texture mirror so a failed append cannot force uploads of discarded
entries. A full colour dictionary can still fall back to direct blocks.

In `dictionary layer`, `paired` counts both grouped layouts within
`indexed`, and `squares` counts the subset using two rows per group.
`pair_rebuilds` counts retries after exhausting the table or probe limit,
and `pair_fallbacks` counts attempts that still needed individual IDs.

On entering noise filtering after a large direct upload, the renderer
refreshes the filtered reference in one pass so the first frame's chroma
noise cannot keep filling the dictionary until the settle deadline.

### Reducing map noise under upload pressure

If a fresh update exceeds 90% of the current per-frame byte allowance,
the native indexed map can smooth small variations before planning the
next update. For ungrouped maps a 4×4 group in each Y, U or V plane with a range up to eight
levels uses its midpoint. With a range over sixteen, the two bands within
eight levels of either extreme are treated separately. Other samples
remain unchanged. A component moves by at most four levels before RGB
packing. The final RGB error also depends on the codec and tile decisions.

For grouped maps, a large direct upload first triggers the narrow
filter above. If an indexed upload exceeds its budget, the renderer
uses a stronger filter until rest. It averages each 4×4 patch when its
range is at most 40 luma levels or 28 chroma levels. It preserves the
individual samples in patches with greater contrast, then rounds luma
to multiples of eight and chroma to multiples of four with saturation.
Patches that were already constant retain their original value.
This favours repeated colours at the cost of some low-contrast detail.
When this filter is available the native planner uses a threshold of
three to catch four-level changes on moving edges.

The filter needs a dictionary, cache space for one additional atlas,
a dirty threshold of at least eight and settling enabled. The renderer
retains the original frame. After 250 ms without another filtered write
(or the configured settle time, if shorter), the next eligible update
restores the original compact image, subject to the same pacer. A failed
flush retries with the original. The log reports filtered frames and
mean filtering time under `map filter layer`, included in planning time.

The filter compares the incoming rounded atlas with the last original
during slot acquisition. A 64×4 strip spans whole filter kernels and
never crosses the U/V seam. The retained result is reused only for a
byte-identical strip in the same mode. A second unprocessed offer or
a whole buffer swap invalidates the comparison. `reused_strips` reports
skips out of 8,100 strips per filtered frame. The comparison uses the
existing frame buffers and a 270-word mask.

### Native map experiments

The [0.9.3 map lab](MAP-LAB.md) describes the native map planner,
shared slots, pressure replay and perceptual checks. The service ships
with the experimental planner disabled. The 0.9.3 test package enables it.

### Primary benchmark — Google Maps CarPlay at 24 fps

Use the full [Google Maps navigation demo](https://blog.google/products-and-platforms/products/maps/ask-maps-immersive-navigation/)
at its original 1920×720 and 24 fps. From this directory run

```sh
bash tools/map_videos.sh --google24
make -j6 build/host/map_bench
MAP_RD=1 build/host/map_bench --nv12 24 build/map-videos/google24.nv12 --heavy >build/google24.csv
python3 -B tools/check_google24.py build/google24.csv
```

Preparation uses curl, sha256sum and FFmpeg (or set `FFMPEG` to an
absolute path). It verifies the source clip and writes about 1 GiB
under `build/map-videos`. The evaluator verifies the decoded NV12 bytes
as well. A different decoder or colour conversion may produce a different
hash. The reference was decoded with FFmpeg n9.0.2-17-g2a571b6068.
See [the field replay](MAP-LAB.md) for calibrated timings and stricter quality checks.

The first 12 of 499 frames warm up the renderer. All 487 measured ticks
must produce fresh writes, with no holds, no gaps over 42 ms, at most
4950 KiB/s mean map traffic, sampled PSNR of at least 32 dB and exact
block and settling checks. The clock uses absolute deadlines so that
24 ticks take 1000 ms. The 5500 KiB/s cap reserves 10% for other layers,
leaving 206.25 KiB per map frame. This tests the simulated upload budget.
It does not measure wall-clock throughput or the car's display latency.

### Reproducing the native map benchmark

From this directory run `make -j6 map-bench` on a host with a C++14
compiler. Run `build/host/map_bench --soak` for a simulated minute of
dense turns at 25 fps (1,500 measured frames) with noise and the
decoder's default two-bit rounding. Run `build/host/map_bench --extra`
for three additional cases with reverse rotation and a dark map palette
using a different noise seed. All use the same pacing and quality checks.
The benchmark is separate from general tests because host speed matters.

The test feeds synthetic 1920×720 YUV street maps to the real video layer,
planner, CPU packer, dictionary and upload pacer. A fake graph applies writes
and flushes. Each of the six cases has 12 warm-up frames and 120 measured
offers at 40 ms intervals, followed by 1.2 seconds to settle. The pacer
charges a constant 10% of 5500 KiB/s for other layers, leaving 198 KiB
per map update. The test requires every offer to flush and the sum of mean
host work and simulated transfer time to fit within 40 ms. It reports p95
host work separately. For each offer, the benchmark also adds host work
to that offer's simulated transfer time and reports the p95, p99 and
number over 40 ms. These estimates expose bursts even when the pacer
has enough credit to flush every frame. Input generation and verification
are outside timing.

Each flush must preserve the current marker's luma and match a scalar
encode of every block in the admitted atlas. RGB sampled every 53rd block
must reach 32 dB PSNR relative to an unfiltered compact encode over the run.
Once stopped, every block must match that unfiltered reference exactly.
The simulation excludes phone capture, decoding, hardware GPU work,
RAMSES transport, panel scanout and competition from other car processes.
Use logs from the car to assess those costs and real map content.

### Inspecting native map traffic

Read a local WOC archive with Python 3.10 or later. Select the frame rate
configured on the car. The first command reports the latest session. The
second groups the measured windows by workload and CPU scheduling delay.

```sh
python3 -B tools/map_trace.py logs.tar.gz --fps 24
python3 -B tools/map_trace.py logs.tar.gz --fps 24 --empirical >build/distribution.csv
```

### Replaying navigation videos

From this directory, prepare the three public demos with Bash, curl,
sha256sum and FFmpeg (`FFMPEG` can specify its absolute path). The
preparation script downloads about 35 MiB, checks the source hashes
and writes about 2.8 GiB of decoded data under `build/map-videos`.
The renderer consumes uncompressed frames directly.

```sh
bash tools/map_videos.sh
make -j6 build/host/map_bench
for clip in waze apple google; do
    MAP_RD=1 build/host/map_bench --nv12 25 "build/map-videos/$clip.nv12"
done
```

| Public demo | How the 8:3 input is obtained |
| --- | --- |
| [Waze school zones](https://blog.google/waze/conversational-reporting-waze/) | From 6.6 seconds, enlarge a 384×144 map crop of the phone demo after the editorial zoom. |
| [Apple Maps](https://www.apple.com/maps/) | Centre-crop the 2880×1800 3D showcase to 2880×1080, then downsample. Includes cuts and flyovers. |
| [Google Maps immersive navigation](https://blog.google/products-and-platforms/products/maps/ask-maps-immersive-navigation/) | Keep the full 1920×720 CarPlay view, including its controls. The source runs at 24 fps. |

Compare revisions **within** each clip. The crops, original pixel density,
scene complexity and source frame rates differ. A native panel recording
is preferable for predicting car behaviour. To test a local 8:3 clip on
one host build, use the following commands. For other aspect ratios,
crop to the active map at 8:3 before scaling.

```sh
make -j6 build/host/map_bench
python3 -B tools/test_map_video.py
ffmpeg -i map.mp4 -map 0:v:0 -vf 'fps=25,scale=1920:720:out_color_matrix=bt601:out_range=full,format=nv12' -f rawvideo build/map.nv12
build/host/map_bench --nv12 25 build/map.nv12
```

The input is tightly packed full-range BT.601 NV12 at 1920×720. Specify
20, 24 or 25 fps consistently in the conversion and benchmark. The first 12
frames warm up the renderer. The test converts each frame to the usual
atlas with two-bit rounding and panel masking. It leaves the video free
of synthetic markers. Identical visible frames advance the clock without
another offer. The renderer can still spend that tick on pending work.

The CSV reports measured `ticks`, changed inputs, fresh frames from the
renderer counter, all writes including refinements, and budget holds.
`fresh_fps` uses the full measured duration, including repeated samples.
Gap metrics are simulated milliseconds between consecutive fresh writes,
zero with fewer than two. The mean KiB/s can briefly exceed the map's
4950 KiB/s share by spending accumulated credit. Each measured write is
checked against the scalar encode of the admitted atlas. Visible sampled
PSNR must reach 32 dB relative to compact encoding of the source. A run
also requires a fresh update and exact settling after 1.2 seconds.
The simulated clock excludes decoding, host processing delays, transport
latency and scanout. It measures the upload policy under real image changes.

## Experimental native panel RGB packing

RGB packing uses the CPU by default on iDrive 7. Set `hybrid_rgb = 1`
in the renderer local configuration to try the GPU worker. This switch
does not change video decoding or scaling. In hybrid mode the fixed native
1920x720 compact map uses one isolated worker per renderer. It compiles
the compute shader and warms up while the CPU continues to draw.
Other sizes, initial fills, palette pictures and refinements use the CPU.

The worker uses a private shader cache under `/run/cluster-render/gpu-cache`
when available. Look for `startup context`, `startup warm-up` and
`startup ready` in the journal. The worker has a 45-second startup
watchdog. The parent checks a 50-second deadline while polling for
readiness. If initialization fails, one retry is allowed after one
second on an eligible update. These limits are separate from the
millisecond deadline for individual packing jobs.

At startup, `dma_buf_verified 1` means a synthetic 16×16 RGBA pattern
survived GBM mapping, DMA-BUF export, EGL import and GLES readback.
Zero means unavailable or failed. After a successful test the worker
can export a linear 480×1080 texture with four atlas bytes per texel.
The parent maps that DMA-BUF, synchronises CPU access and copies the
selected rows directly into it. The GPU reads them in the packing shader.
Block IDs and results still travel through the shared control mapping.
When parent mapping or synchronisation fails, the worker can map the
owning GBM buffer, copy the selected shared rows and unmap before dispatch.
This adds a CPU copy. If that mapping also fails, the same job can read
the shared memfd through an SSBO. The CPU still verifies the output.

The worker uploads the IDs of selected 4x4 blocks and only the atlas rows
between the first and last selected block, including the chroma filter halo.
It returns eight bytes per selected block through anonymous shared memory.
Unchanged and motion-copied blocks stay intact. The CPU retains indexing,
the dictionary, the upload budget and presentation.

Production frames use CPU change detection only. The fused shader
comparison remains available to the worker tests. The first two jobs
and every 60th job thereafter compare all materialized blocks with
the CPU and keep its result. For live jobs the renderer checks
up to 32 distributed blocks before copying the output. This sampling
cannot catch every possible mismatch. A mismatch or worker error
disables the GPU until the next service start. A job timeout discards
the worker and its mapping. The CPU completes any missing blocks.
Timeouts delay the next eligible restart by 1, 2, 4, 8, 16, 32 and then
60 seconds. The CPU continues drawing while the worker warms up. Each
restart after a timeout retains the cost model and requires a full CPU
audit before using GPU output. Eight successful jobs reset the delay.
The adaptive 12–32 ms worker budget includes
parallel CPU time. When the budget expires, poll once without waiting.

Below 8,192 changed blocks the CPU handles the whole update. The first
eligible job requests all changed blocks for comparison. The second
checks half and the third tries a live 50/50 split. Every request is capped
at 32,768 GPU blocks. The CPU handles the rest. The cost model then
estimates microseconds for GPU shares of 0, 25, 50, 75 and 100 percent.
It models the selected atlas rows, upload rate, recent prediction
errors and CPU cost below and above 32,768 changed blocks.
It adds staging overhead to the slower of the concurrent CPU and GPU
branches and requires a predicted 5% saving over CPU alone. After 47
eligible CPU-only choices it retries a half split. The CPU works on
the outer ranges of changed block IDs while the GPU takes the middle.

In `cluster-render.log`, look for `hybrid RGB:` and `rgb GPU worker disabled`.
Check `dma_buf_input` for texture support and `dma_source` on jobs for
the effective input path (`parent-map`, `worker-map` or `memfd`). The
decoder still produces a CPU atlas. With `async_pipeline`, up to four
chunks of 8,192 blocks alternate between two buffer sets within one
update. Each slot waits on its own fence before reuse.

`worker_us` includes upload, dispatch and synchronized readback.
`dispatch_us` measures submission. `read_wait_us` includes fence wait
(`sync_us`) and mapped output readback (`copy_us`). Without fences the
latter includes implicit synchronization. `gpu_ns` measures GPU elapsed
time for the dispatches when supported and available, otherwise zero.
It can overlap host work. The renderer also reports staging, waiting
for the worker and checking/merging the result in microseconds.
Audit wall time includes the parallel CPU reference.
Live wall time includes copying, verification and merging. CPU block
classification counters exclude GPU-only conversions. Run
`make test-hybrid-gl` on a host with Mesa GLES 3.1 to compare the merged
output byte for byte, including unchanged and moved blocks.

## For developers

The one renderer every app on a BMW iDrive 7 or iDrive 8 head unit (MGU)
draws through on the instrument cluster and the HUD: maps and video,
widgets, overlays, 2D and 3D, and whole-cluster content. Apps and native
producers are its clients ([PROTOCOL.md](PROTOCOL.md)); it is the head
unit's one custom RAMSES participant and display client (Dcsm2 on
iDrive 7, RAMSES 27's DCSM on iDrive 8, "iDrive 8"), shares the display
slots between its clients, and spends one upload budget for all of them.
`kit/` is the pixel path it shares with producers that prepare frames.

| Part | What | Who links it |
|---|---|---|
| `kit/` | the pixel path: 4:2:0 atlas, dirty tiles, packed blocks, SIMD conversion and rounding, pacer, frame clock, map geometry | the service, and any producer that prepares frames |
| `src/` | the service: slot arbitration, the layer stack, layers, the upload governor, the iDrive 7 and iDrive 8 backends, the socket | — (one process, `hmi_5000`) |
| `include/`, `client/` | the C++ client and protocol, `libcluster_render_client.a` on the unit | native producers |
| `js/cluster_render_client.js` | the Node 8 client | OAP apps |
| `js/cluster_render_text.js`, `include/cluster_render/text.h`, `client/text.cpp` | the text helper, for both clients (PROTOCOL.md "Text") | apps that draw text |
| `dcsm/`, `abi/`, `tools/`, `docker/` | the Dcsm2 client ([dcsm/DCSM.md](dcsm/DCSM.md)), the units' RAMSES 19, RAMSES 27 and vsomeip ABI ([abi/ABI.md](abi/ABI.md), [abi/ABI27.md](abi/ABI27.md)), the ABI checks and the unit's toolchain | the service's build |

Frames cross a socket: a whole 1088x480 video frame is 783 KB. An app's
content is made of the layer kinds and assets below, or, on a target that
takes them, a whole scene file a root install put in place ("Layers").

### Clients

- **Native producers** link `libcluster_render_client.a` and include
  `include/cluster_render/client.h`.
- **OAP apps** copy `js/cluster_render_client.js` into their sources (Node 8,
  only the `net` and `events` builtins). The installed copy is
  `/var/opt/cluster-render/current/cluster_render_client.js`.
- **Text:** `js/cluster_render_text.js` (installed beside the client) and
  `include/cluster_render/text.h` (in `libcluster_render_client.a`) send a
  font's atlas and table once and draw strings from it in text layers,
  laid out by the service; a change of string is one message of the
  string (PROTOCOL.md "Text").
- Any other language speaks [PROTOCOL.md](PROTOCOL.md) over the socket.

A client needs only the socket's group, `tm_oap_app`, which every OAP app
has: no participant, no Dcsm2 client and no `hmi_5000`. A tool or app that
draws through the service requires `cluster-render` in its catalog entry
(`"requires"`).

`js/showcase.js` puts content of every layer kind on a target through the
service and prints every event: a 3D cube in a mesh layer the renderer
turns, plasma in an effect, labels in text layers (one of them a line of
82 characters, one changing ten times a second), a
needle, an alert and a video:

```sh
node showcase.js [--socket PATH] [all|cube|text|needle|plasma|alert|video|glow] \
    [--target panel|map|hud|guide|widget] [--size WxH]   # iDrive 8's map: --size 874x749
```

`js/example_gauges.js` is a small custom cluster built only from layers, to
copy from: a background a shader draws, two dials sampling one mipmapped
asset, two needles the renderer turns, and a seven-segment readout over an
`r8` font. It prints the bytes it sends while idle (none), while the
needles sweep (one message each, once) and while new values come 4 times a
second (about 1.2 KB/s), and what the service wrote for it:

```sh
node example_gauges.js [--socket PATH] [--target panel] [--phase-ms 10000]
```

### Targets

A **target** is one slot with one scene. On iDrive 7:

| Target | Slot | Size | Where |
|---|---|---|---|
| `map` | 0x100 | 1088x480 | the central map area, under the gauges |
| `panel` | 0x203 | 1920x720 | the whole cluster, over the gauges |
| `hud` | 0x323, or 0x373 | 800x480, or 480x240 | the head-up display |

**The HUD.** The F Series HUD (seen on a 1 Series F40) is slot 0x373,
480x240, its pop-ups in 0x371 and 0x372. The KOMBI lists the slots of both
HUDs, enabled (status 1 or 2) for the HUD the car has and disabled (status
0) for the other. With `hud_slot = auto`, the default, `hud` starts on 0x323
and moves to 0x373 for the rest of the run once the slot table has reported
0x373 enabled and 0x323 disabled or not listed for 10 s on end. A report of
0x323 enabled first, or `hud` shown there, keeps it on 0x323 for the run
(logged once: `target hud: stays in slot 0x323 for the rest of the process,
no move to 0x373: ...`), so it never moves back and forth, and a standard
HUD's car is as before. When it moves:

- the log has `target hud: moves to its alternate slot 0x373, 480x240, yield
  slots 0x371,0x372, ...` once, and `client N (...): closed: target hud is
  480x240 in slot 0x373 now` for each client with anything on `hud`, or
  with nothing yet after its hello;
- those clients connect again, and their `hello` says `hud:480x240`. Lay
  out from the hello's size after every hello;
- the status's target line reads `target hud: slot 0x373 scene 0x1000400
  480x240: ... (auto: moved from 0x323)`. Before the move it ends in
  `(auto: 0x373 480x240 once the slot table has it enabled and 0x323 not)`,
  and that goes once 0x323 is reported enabled. The slot lines (`slot 0x373
  status 1: ...`) show what the KOMBI reports.

What is set in the local conf is taken as it is, with no move: a
`hud_size` or `hud_yield_slots` of other values than 800x480 and
0x321,0x322 keep `hud` on 0x323 as before `auto`, `hud_slot = 0x373`, `hud_size =
480x240` and
`hud_yield_slots = 0x371,0x372` force the F Series HUD, and `hud_slot =
0x323` the standard one. `hud` takes no other slot. `hud_slot = auto` need
not be in the local conf (it is the default); there, a cluster-render from
before it would leave the HUD out.

iDrive 8's targets are in "iDrive 8". The service's `hello` event names the
targets and their sizes.

### Arbitration

Every client's layers on a target are drawn in that target's scene.

- **Order.** Every layer is drawn at once, bottom to top by class
  (ambient, content, overlay, alert), then the client's `z`, then the newest
  on top. A layer marked `exclusive` hides the layers below it while it is
  drawn, from the flush after its first write went; they are suspended, not
  removed, and come back when it goes.
- **Slots.** A target is requested while at least one visible layer has
  content (or is `prewarm`) and released when none has for
  `<target>_linger_ms` (`map` 0, `panel` and `hud` 3 s), after a fade-out.
  A client that comes back within the linger is shown at once.
- **Preloading** (iDrive 7). While a layer on a target has `preload` 1,
  visible or not, the cluster keeps the target's scene loaded without
  showing it (`loaded`), and the service keeps drawing into it. A layer
  that then wants the target is shown with no load of the scene, which
  otherwise takes the cluster a moment before anything shows. When nothing
  wants it any more, after the linger, the scene goes off screen and stays
  loaded; with no `preload` layer left, it is released. A loaded scene is
  not on screen: its slot shows other content. While `panel` is shown the
  cluster takes the stock HMI's media widget (slot 0x200) off screen, and
  puts it back as soon as `panel` goes off screen, before its scene is
  released (seen on the car). On iDrive 8 `preload` has no effect.
- **Fades.** A target's video and image layers fade in over `fade_ms`
  (250) once it is shown and out the same way when nothing wants it. Effect
  and mesh layers do not fade. A layer a client drops, or whose client goes,
  goes at once.
- **Other content.** The KOMBI shows one content per slot; a later one waits
  behind it (`parked`). Content of the stock HMI or another app is waited
  for, unless the layer has `contend` 1: then the service asks for the
  slot again after the stock HMI takes it, and on `map` takes the slot from
  the stock map (`map_take_over_stock`). Each `target` event says the
  target's state and who holds the slot (PROTOCOL.md "Service to client").
- **Warnings** (iDrive 7). During a warning or with a door open, the cluster
  locks a group of slots (the middle, the right side or the HUD), takes
  everything in it off screen and keeps what it has loaded. A shown target
  taken off by a lock (or a parked `contend` one) keeps its scene loaded
  and stops drawing; nothing is asked for while the slot is locked. When
  the slot unlocks, the scene is put back at once, so it can show before
  the stock HMI's, and drawing resumes once it shows. If the cluster
  refuses that or has dropped the scene, it is asked for in full. So is a
  scene locked out for over 3 minutes, or when the cluster stops answering
  heartbeats. If the stock map still shows first, `map` takes over from it
  at once, then on its usual steps.
- **The HUD** and **giving way.** `hud` gives way while the stock HMI shows its lists on the
  HUD (0x322: the media source list, playlists, recent calls) or its
  pop-ups (0x321: calls, apps' pop-ups such as Traffic Camera Information,
  the xOffroad and M Drift widgets), and comes back `hud_yield_ms` (1500)
  after they go; never for route guidance. A layer with `yield` 0 keeps it
  shown over them. On the standard HUD, `hud_yield_slots = 0x322` gives way
  to the lists alone (it keeps `hud` on 0x323, "The HUD").
  `map` gives way the same way
  while the cluster shows BMW's assisted driving view (slot 0x111), as the
  stock map does, and comes back `map_yield_ms` (1500) after it goes;
  `map_yield_slots =` (empty) in the local conf keeps it shown under the
  view.
- **Guide hold** (iDrive 7, `guide_hold = 1`, the default). While `map` is
  shown and the stock HMI's CarPlay turn box (content 0x01000310) is in its
  slot (0x105 or 0x103, found by itself with `guide_slots = auto`), the
  service covers that slot with an empty scene, so the box is hidden while
  the map shows. BMW's seat-belt warning takes priority. The hold resumes
  when the warning clears and the box returns. A layer on `map` with
  `guide_hold` 0 keeps the box shown.
  A car that needs a fixed slot sets `guide_slots = 0x103` (or any slot) in
  `cluster-render.local.conf`.
- **Scene ids** come from `scene_ids_allowed`: `map` 0x010004f0, the guide
  hold 0x010004f1, `hud` 0x01000400 and `panel` 0x010004f8. When the KOMBI
  refuses the panel's id as unknown, the panel falls back to
  `panel_fallback_scene_id` (0x01000400, the HUD's) until the service
  restarts; `hud` and such a panel are never shown at once.
- **Restarts.** On iDrive 7, if the service dies, the KOMBI drops its
  content within about 10 s (its per-client watchdog) and systemd starts
  the service again; clients reconnect by themselves and send their layers
  again ("Lifecycle").
- **Start-up** (iDrive 7). When the KOMBI's display service comes up, the
  first request waits until the KOMBI reports the stock HMI's content
  mapped, 10 s at most: a request racing the KOMBI's own first fetches can
  be accepted and never fetched. When the service restarts with the car
  running, the KOMBI already shows the HMI's content and the request goes
  at once.
- **Stalled fetches** (iDrive 7). A fetch the KOMBI accepts and does not
  complete within 5 s, or a request after one that gets no answer, is asked
  for again on the retry steps. So is a fetch the KOMBI keeps failing while
  it holds none of the service's other scenes, as after the KOMBI restarts
  with the head unit. From the second in a row the scene is published again, and every third in a row
  the service reconnects to RAMSES, at most once a minute. Each is logged
  as an `INCIDENT` line.
- **Hidden map area** (iDrive 7). The KOMBI hides the map's area whenever
  a content it remembers in that slot is unmapped, even while ours is
  shown there: after a head-unit boot, a navigation map the HMI asks for
  before it is ready fails to load, its unmap hides the area, and the map
  shows black while the KOMBI still reports it shown. When content that
  is not ours is unmapped within 60 s of a failed fetch (and not fetched
  since) and the shown map's slot lists it, the map is unmapped and mapped again (no
  fetch), which shows the area again; logged as `INCIDENT` lines.

### Upload budget

Every head-unit participant shares one link to the KOMBI, and too much
upload makes the cluster drop scenes. Every layer of every client writes
within one budget (`src/governor.h`, `kit/upload_pacer.h`):

- The cap starts at the ceiling: `upload_kb_per_s` (5500 KB/s), or the
  remembered ceiling below it. When the link shows congestion (a shown
  scene removed, heartbeat replies stalling or slow, the display not
  taking data, refused or slow flushes) it
  steps down by 500 KB/s, to 2000 KB/s at the least, and recovers slowly, up
  to the ceiling. A shown scene the KOMBI removes while the cap is above
  4000 KB/s lowers the ceiling for the rest of the drive. Clients get a
  `budget` event when the cap changes.
- **Link loss.** The renderer watches for the display service to disappear
  within 5 s of a heartbeat silence while a target is shown. That target
  must have written during active upload in the last second or shown two
  video updates at most a second apart, the last within 3 s of the silence
  report. The report itself takes at least 2 s. This includes video on the
  HUD even when the cluster map is off. HUD writes give no congestion points.
  If the display stays away for 2 min with the head unit awake, the loss
  counts as a removal. Sleep or a return within 2 min cancels the wait.
  A step down without a removal in the 30 s before the loss counts toward
  the same loss, so the cap falls just once. A pending loss is kept in
  `upload-ceiling.lost` beside the remembered ceiling and counted at the
  next start within 10 min if the head unit restarts during the wait.
- **Remembered ceiling.** A removal also lowers the ceiling for later
  drives to one step below the level it came at, kept in
  `/var/opt/cluster-render/state/upload-ceiling`. After 3 clean drives at
  it (each with a target shown 10 min in all and no removal) the next drive
  tries one step higher, and keeps it if that drive is clean; a removal
  there keeps the old ceiling and starts the count over. A firmware update
  forgets it. `upload_kb_per_s` set in the local
  conf is the ceiling, and the remembered one is not used.
- **What the log keeps.** One `INCIDENT` line each time a shown target is
  lost (why, the cap and ceiling, how long it was shown) and when it is
  back (put back after a lock, asked for in full, or shown again by the
  cluster). On a removal, and when the display service goes away while a
  target is shown, the 30 s before it second by second: KB written, budget
  holds, offer-to-flush time and the deepest TCP send queue on the head
  unit with its peer; once a minute, a summary of the same. With them, on
  iDrive 7:
  - The TCP connection the writes go over (the one whose send queue held
    the most in a second of writes), read from `/proc/net/tcp` every
    100 ms while writes go (`src/link_probe.h`): how low its queue came,
    how long it went without draining to 16 KB, its retransmission
    timeouts in a row, time with a window probe pending, and its
    congestion window.
  - The head unit's TCP segments retransmitted (`/proc/net/snmp`).
  - The slowest reply to a DCSM heartbeat.

  A second with a sign a healthy link does not show is evidence that the
  link to the display falls behind (3 points, as a heartbeat silence; two
  within 30 s step the cap down): a heartbeat reply of 500 ms to 1.5 s
  (14-40 ms on a test unit at full upload; slower ones are left to the
  heartbeat silence), a retransmission timeout on that
  connection, or window probes pending 500 ms or more in the second.
- Within the cap the top layers write first. A video frame whose exact
  write the budget cannot cover (on the HUD: while the cluster's writes
  wait, below) goes as packed 4x4 blocks (with `pan_blocks`), the exact
  picture follows when the budget allows, and only the newest frame waits.
- **Map updates.** A map can ask for smaller uploads with `map_updates` 1.
  The service keeps at most one waiting shared slot and releases superseded
  pictures without copying them. It trims exact writes to changed bytes,
  subdividing small regions along 32-pixel luma and 16-sample chroma
  boundaries when the savings cover the extra writes. Packed maps of any supported block
  size can reuse 4×4 tiles through a table of 16-bit indices. This works
  for transient banks, Compact Blocks and palette maps. A palette map
  keeps separate tables for the centre and half-size sides. It updates
  the physical rows after scrolling, before the shader applies glide
  and smooth enlargement. The table and its tiles fit inside the same
  texture. Direct uploads remain available when indexing costs more,
  memory is tight or a shader is unavailable. The video status reports
  `map: indexed`, `sparse` or `direct` and the side plane's mode when used.
  A whole exact refresh can span several
  flushes while the packed picture stays visible. At 30 fps the map leaves
  at least 16 ms between ordinary writes even when a deadline was missed.
- **Always packed.** A video layer sent with `always_packed` 1 (optional,
  PROTOCOL.md; only to a service whose hello has `always_packed` 1) writes
  every update as packed 4x4 blocks, never the exact atlas, for about a
  third of the bytes. Updates are planned as exact ones (the tiles,
  `dirty_threshold`, `settle_ms`), and only the blocks in them that changed
  are written, in place, in at most 64 rects. The whole packed buffer goes
  with the layer's first write in a scene and after a failed write; a still
  picture writes nothing. waze-on-cluster's `always_packed` key uses it
  (its README, "Experimental: hosted_vpp_scale and always_packed"). Layers
  without it write as above. With `sharpen` 1 as well (only to a service
  whose hello has `sharpen` 1) the packed picture is drawn sharpened, each
  pixel against its four neighbours (contrast-adaptive sharpening), for a
  map sent at the size it is shown; where the renderer refuses that shader
  the map is drawn as before and the log says so once. With `palette` 1
  instead (only to a service whose hello has `palette` 1; `vw` and `vh`
  multiples of 4) the picture is drawn from an adaptive palette of 64
  colours: an R8 buffer of 6-bit indexes, 4 pixels in 3 bytes, and a 64x1
  RGBA8 palette, both read by one shader. The palette is fitted from the
  picture (a histogram of every other pixel, then k-means) and fitted anew,
  with the whole picture written, once the error of recent writes passes
  1.5 times the error just after the last fit, at most every 2 s. The
  stats line counts the fits, their time and the error. With the palette
  a video can also ask for `scroll` (a picture that moved up or down is
  written as the rows it gained, the display's rows rolled by a uniform),
  `smooth` (with scroll, the display slides the picture into place between
  updates with an animation of a uniform) and `fovea` (the sides, a
  quarter of the width each, from a half-size buffer), all drawn by one
  more shader; where the renderer refuses it the plain palette draws the
  map and the log says so once. The stats line counts the scrolls, the
  glides and the bytes of the half-size sides. `stats` 1 sends the client
  `video_stats` about once a second. `upscale` 1, for a palette picture
  sent smaller than its quad, draws it with a third shader that mixes the
  four texels round each screen pixel (bilinear) instead of taking the
  nearest; where the renderer refuses it the nearest texel is used and the
  log says so once.
- **Compact map decoder.** With the existing ES 3 capability switch
  enabled (`instancing=1` on iDrive 7), the renderer first tries a
  GLSL ES 3.00 effect. It fetches the same normalized RGBA8 texels
  by integer coordinates and unpacks RGB565, selectors and dictionary
  IDs with shifts and masks. Sharpening shares a decoded block among
  neighbours in that block. Look for `map ES 3 integer block decoder ready`
  on first use. With the switch off or compilation refused it uses the
  ES 2 effect. The existing direct fallback still applies if dictionary
  support is unavailable. The switch also controls instanced meshes
  and text derivatives.
- **Native packing.** Sparse updates use one thread below 8192 blocks
  needing a fit. Larger batches may enlist one
  persistent helper according to the load and measured costs above.
  On SSE4.1 the RGB row transposition recognizes uniform blocks and packs
  them directly. Nonuniform blocks reuse unpacked channel vectors in both
  selector passes. The two-entry cache of recent pair or square IDs is
  enabled only for the diagnostic trials above. `pair_cache_hits` counts avoided
  hash lookups. Indexed updates reuse exact block masks, including
  vertically moved blocks. A dictionary rebuild always considers the
  full image. The upload budget and wire format stay the same.
  For a masked compact update on SSE2, a fully marked run of 16
  identical blocks shares one dictionary lookup. When IDs stay stable,
  the upload planner skips complete comparison tiles containing only
  old dictionary entries. Retained compact dictionaries reuse consecutive
  identical IDs. Their changed index pixels and appended entries are
  planned independently. New rows include padding to keep the texture
  mirror accurate for later rebuilds.
- **GPU block decoding.** On ES 3 with sharpening off, equal RGB565
  endpoints determine the pixel without reading the selector texel.
  Sharpening keeps the original interpolation to preserve rounding.
  The ES 2 sharpening shader now reuses the centre block for neighbours
  within the same 4x4 square, as the ES 3 shader already does. These
  changes run on the display GPU. The host CPU maintains the dictionary
  and can share RGB packing with the head unit GPU as described above.
- **Native panel detail.** Fixed 1920×720 compact maps with
  `native_detail` use 16×16 atlas tiles. A hold, a fresh upload over
  90% of the per-frame allowance or a smoothed staging time above 60%
  of a frame interval triggers 250 ms of side prioritisation. At 20 fps
  and 5500 KiB/s the soft targets are 30 ms and 247.5 KiB. The time is
  elapsed wall time on the renderer, not a CPU utilisation limit.
  The middle half of each plane keeps its usual threshold. With the
  default threshold of 8, side differences of 9–16 can wait and 17–32
  use the remaining estimated space after the centre, stronger changes
  and due tiles. The renderer estimates bytes per tile from committed
  encoded writes. It prioritises changes of 25–32 before 17–24 and
  rotates the starting tile. Slow writes can reduce the soft target to
  one quarter. `detail budget layer` compares target and final bytes
  for pressured writes. Extra delayed tiles are due within 150 ms even
  without another picture. The pacer
  charges actual uploads and can delay the write further.
- **Map diagnostics.** With statistics enabled, the log groups samples
  into five-second windows, skipping completely idle windows. A short
  final window can be lost when a layer is removed. Set `verbose=1` for
  one-second logs including idle windows. Dashboard and adaptive
  `video_stats` events still run once per second in both modes.
  Each `map layer` line reports
  fresh frames, bytes including refreshes, holds and mean time from
  the renderer receiving a picture through its successful local flush.
  This excludes upstream capture, network delivery and physical display.
  The `native layer` line averages elapsed milliseconds per attempted
  write, including deferred refreshes. `plan` covers slot intake and
  tile selection, `mark` checks changed blocks, `shift` searches for
  reusable rows, `pack` includes span merging and encoding, `index`
  prepares the upload plan, and `upload` stages writes. `flush` covers
  the remaining time through successful commit, including other layers
  on the same target. The line also counts searches and fresh updates
  over the staging target after the initial fill.
  A `chroma layer` line samples up to 64 marked positions on a fresh
  compact-map update, at most twice a second. It includes all packing
  paths. On SSE4.1 the `tail` field of `map layer` counts the subset of
  `rgb` blocks left outside complete groups of four in a run. Other RGB
  blocks belong to groups that failed the joint constant-chroma check.

  - `same` counts repacked blocks identical to their previous eight bytes.
    Among the remaining blocks, `near2` and `near4` count those where no
    decoded channel changed by more than two or four levels respectively.
    These counts overlap. `mean us` is the extra cost per diagnostic
    sample, excluded from the staging budget.
  - For each 4x4 block, measure the larger of the U and V ranges including
    filter taps. At each inclusive limit (`t0`, `t1`, `t2`, `t4`, `t8`),
    replace each plane by its rounded midpoint in a private trial fit.
    The four values give eligible blocks, byte-identical fits, mean absolute
    error over all 48 RGB channels per eligible block, and blocks with any
    channel error above eight. The trial never changes the map.

  Normal logs retain `t8` and `s4` for trace calibration. Verbose logs
  include every threshold and size. Idle prefetch counters are also
  omitted in normal logs.

  The `regions layer` line uses the same anchors as the chroma trial. For
  each sampled 4x4 block, it inspects the aligned 4x4, 8x8 and 16x16
  squares containing it in the current packed image. `mean us` is the
  extra time per diagnostic sample, excluded from the staging budget.
  Each size reports samples, flat, within two, four and eight levels, and
  repeated blocks.
- **Bandwidth for a layer.** A layer sent with `others_fps` (PROTOCOL.md
  "Bandwidth for a layer"; only to a service whose hello has `others_fps`
  1) holds every other client's videos to at most that many writes a
  second, 15 at the least, while it is shown, so a client drawing its own
  cluster gets the bandwidth a map at 30 a second would take. The hold
  ends as soon as the layer is hidden, waits, goes or its client goes, and
  nothing of it is kept. The held clients get an `fps_cap` event; the
  status lists who asks.
- **Fresh frames.** A video layer sent with `fresh_ms` (PROTOCOL.md; only
  to a service whose hello has `fresh_ms` 1): when its target is written
  again after being off screen, a frame of the layer from before waits up
  to that long for a newer one, and only that frame waits; the target's
  other layers are written as usual. waze-on-cluster uses it so a map seen
  again is drawn with its newest picture first.
- **The HUD's share.** While `hud` has a layer, its layers and assets write
  from up to half of the budget, only as much as they spend; what the HUD
  leaves goes to the cluster. With the cluster idle the HUD gets the whole
  cap. Together they never exceed it. A new HUD video frame (with
  `pan_blocks`) goes as packed blocks while the cluster's side of the budget
  is in debt, and exact otherwise, so a moving map on both keeps the HUD at
  its rate and leaves the cluster most of the cap.
- Video tiles wholly covered by opaque layers drawn above them are not
  written while they stay hidden (`src/occlusion.h`). Opaque means a video,
  or an image where its pixels have alpha 255, drawn unturned, unanimated
  and at full opacity, not fading; effect and mesh layers never cover.

`cluster-render status` and `/run/cluster-render/status.txt` show the cap,
why it is what it is, and the remembered ceiling.
`/run/cluster-render/counters.txt` holds the bytes, frames and budget holds
every layer has written since the start (`upload: bytes=… frames=…
holds=…`), rewritten each second something is written, for the upload's
rate a second.

### Stage timing

`/run/cluster-render/stages.txt` shows where the video layers' uploads
spend their time, in windows of 10 s. It holds the last 30 windows that had
any upload or flush, oldest first, a blank line between them, and is
rewritten as each window closes. It lives in RAM and "Save logs" collects
it with the other files of `/run/cluster-render`. A window:

```
window: unix=1797606266 ms=10000 frames=287 writes=290 bytes=31457280 loop_cpu_ms=1734
take: n=287 wall_mean=812 wall_p95=1203 wall_max=2101 cpu_mean=800 cpu_p95=1190 cpu_max=2080
tiles: n=290 ...
pack: n=12 ... pool_mean=4100 pool_p95=5200 pool_max=6020
```

- `window:` the time of day it closed (`unix`, seconds), its length in ms,
  the new frames and the writes (frames, settled tiles, the exact atlas
  coming back) that flushes carried, their bytes, and the CPU time of the
  service's loop thread over the window.
- One line a step that ran in the window: `n` samples, then the mean, 95th
  percentile and largest of their wall time (`wall_…`) and of the CPU time
  of the loop thread they ran on (`cpu_…`), all in µs. The 95th percentile
  is taken from the window's first 4096 samples of a step; the count, mean
  and largest from all of them.

| Step | What it times |
|---|---|
| `take` | copying a frame into the layer, rounding its levels on the way (one pass): out of its shared slot when the layer stages it, or out of the client's message or slot when it arrives |
| `tiles` | comparing the frame with what the buffer holds, 64x64 tile by tile, and planning the write (whole, rects, quiet tiles); also the packed picture's comparison and held tiles' check |
| `trim` | narrowing a map's planned rects to the bytes that differ (`map_updates`) |
| `pack` | packing 4x4 blocks: the picture's blocks on the loop thread and two helpers, or with `always_packed` finding the blocks that changed and packing those; `pool_…` is the CPU time of every packing thread together |
| `map` | the map's block dictionary and its diff with the bank written before (`map_updates`) |
| `write` | handing the rects to the renderer (`setData`), each rect's rows gathered first |
| `stage` | a layer's update once its frame clock and the budget let it go, the steps above included (`take` only for a frame from a shared slot); updates that find nothing to write count too |
| `flush` | every target's flush to the display, all its layers' writes together |

Timing costs a few clock reads a step and is always on.

### Layers

| Kind | What the client sends | What the service does |
|---|---|---|
| video | 4:2:0 atlases (`w*h*3/2` bytes) | one persistent buffer; only 64x64 tiles that changed past a noise filter are written, settled after `settle_ms`; packed 4x4 blocks for motion the budget cannot cover; newest frame only |
| image | RGBA rectangles that changed | one persistent RGBA8 buffer, written in those rectangles at most `fps` a second |
| effect | a fragment shader (GLSL ES 1.00, or 3.00 with a vertex shader of its own), uniforms (arrays too), binds to assets, its blending and colour mask | a quad drawn by it; `u_time` at `time_fps`, or from the renderer's own clock |
| text | a font once (an `r8` atlas and its glyph table), then strings | the line laid out (advances, kerning, alignment, UTF-8), two triangles a glyph in vertex buffers the scene keeps, rewritten in place when the string changes, at most 30 times a second within the budget; up to 256 glyphs a layer |
| mesh | parts: shaders, geometry (`M`), transforms, uniforms, binds to assets, each part's depth test, blending and colour mask | a render pass of its own over its rect, with its own perspective or orthographic camera; geometry replaced at most once a second within the budget; depth cleared, never colour |

Beside the layers:

- **Assets:** RGBA8, R8, `etc2rgba` or `etc2rgb` textures a client uploads
  once and its effect layers and mesh parts on the same target sample, such
  as a glyph atlas or sprites. Not drawn, so they never make a target
  wanted. A compressed asset is sent whole once: a 2048x1024 atlas takes
  2 MiB as `etc2rgba` and 1 MiB as `etc2rgb`. On iDrive 7 the KOMBI draws
  `etc2rgba` atlases up to 2048x2048 on the cluster and the HUD
  ([TEST-ETC2.md](TEST-ETC2.md)); `etc2rgb`, and both on iDrive 8, have not
  been tried on a car. `tools/etc2_test/etc2_encode.py encode IN.rgba W H
  OUT.etc2 [etc2rgb]` encodes them. Which format to use: PROTOCOL.md
  "Choosing a pixel format"; artwork sent once animates with no more pixels
  sent: PROTOCOL.md "Animating preloaded assets". An asset sampled with
  mipmaps has its mip levels, made by the service for `rgba8` and `r8`
  and sent with a compressed one; its sampler may mirror, wrap each axis
  its own way and sample anisotropically (PROTOCOL.md "Mipmaps and
  samplers").
- **Shared values:** a client's float or vector that uniforms of its layers
  and mesh parts follow, set or animated once for all of them, which the
  display holds once, so they never drift apart (PROTOCOL.md "Shared
  values").
- **Canvases:** a client's off-screen pictures (render targets): its
  effect and mesh layers draw in a canvas in passes of its own, and its
  layers on screen sample it as an asset. A canvas may have a depth-stencil
  buffer of its own, the one place stencil tests are offered, and may be
  drawn once and again only when what is in it changes, for artwork the
  display then keeps; one drawn each frame is skipped while nothing shown
  samples it. Its pixels are premultiplied: sample it with `blend`
  `premultiplied` (PROTOCOL.md "Canvases").
- **Render state:** an effect layer or mesh part blends by a preset
  (`alpha`, `add`, `none`, `premultiplied`, `max`, `min`, `subtract`) or
  by its own factors and operations, writes only the colour channels it
  names, and a part tests depth its own way (PROTOCOL.md "Render state").
  Every value and shader is checked before the display sees it; a shader is
  at most 64 KB.
- **Several videos:** clients have up to 8 video layers together, and the
  display holds the buffers of at most two. Past two, the videos on a
  target drawn unturned, at their frame's size and at even x and y are
  composed on the head unit into one video; a turned, scaled or odd-placed
  video always takes a buffer of its own (PROTOCOL.md "Client to service").
- **Turns:** video, image and effect quads rotate and scale about a pivot
  (a needle).
- **Animations:** keys the renderer plays by itself on a quad's rotation,
  offset and scale, a part's pose, a mesh camera, or a uniform, linear,
  stepped or eased (`ease_in`, `ease_out`, `ease_in_out`, `smooth`); nothing
  is sent per frame.
- **Cube maps:** an asset of six square faces a shader samples by direction,
  for reflections, skies and lit gauge bezels (PROTOCOL.md "Cube maps").
- **Draw modes and instances:** a mesh part draws triangles, a triangle
  strip, lines, a line loop or points, and its geometry up to 256 times in
  one draw by `gl_InstanceID` (PROTOCOL.md "Draw modes and instances").
  Instances are on as shipped on iDrive 7, whose cluster draws GLSL ES 3.00
  and instanced draws; `instancing = 0` in `cluster-render.conf` turns them
  off, and with them the GLSL ES 3.00 shader for distance-field text. On
  iDrive 8 they are off (`id8_instancing = 0`): whether its cluster draws
  them is not known.
- **Part hierarchies:** a mesh part can follow another part or a pivot that
  draws nothing, so one animation turns a whole assembly (PROTOCOL.md "Part
  hierarchies").
- **Scene files** (PROTOCOL.md "Scene files"): on a target with
  `<target>_scene_files` 1, a RAMSES scene file and its resource files,
  authored beforehand, loaded as the target's whole scene and changed live
  by edit lines (`--hide`, `--rotate`, `--uniform`, `--set`, ...); an
  animation sequence saved in the file is started (`--play`) or shown at
  its end (`--skip`) by one line, the renderer interpolating it at the time
  the service sets once a tick (PROTOCOL.md "Playing a file's
  animations"). Taken
  only from under `/var/opt/`, owned by root and writable by no one else,
  with the SHA-256 the client gives. With `layers` 1 the target's layers
  are drawn over the file (RAMSES 19 only), and the scene may host another
  target's content (PROTOCOL.md "Hosting another target"), with an
  optional edge: the hosted picture's top and bottom rows drawn on past its
  rect, blurred and darkened, for a picture shorter than the shape it shows
  in.
- **Hosting from layers** (PROTOCOL.md "Hosting from layers"): an app that
  draws a target with layers only, a cluster theme on `panel` for example,
  hosts another target there with no scene file (`host` with `into`): the
  hosted picture (Waze's map, for example, which marks its layer `hosted`)
  is drawn at the rect it names, just under the app's lowest drawn layer
  (over it when that one is exclusive), so its frame and readouts sit over
  it. The picture goes back to its own target while none of the app's
  layers over the rect is drawn, the panel is not on screen, or a scene
  hosts it, and when the app ends the host or exits. A host sent with
  `hide` and `shown` 0 hides the picture while that target is on screen
  with a layer of the app drawn there, instead of putting it back on its
  own slot under the app's layers; any app's shown host wins over it. Of several apps
  hosting the same target into one target the one drawn highest over the
  picture wins, so a background app's early host loses to the visible
  theme; across targets the one holding it keeps it while it can, so a
  host on another target waits (the service cannot tell which screen the
  driver wants: an app first on another screen keeps it there); the
  `hosting` event tells each whether it is live and why not. Both
  backends.

Each target's changes are flushed together once a tick, so the cluster never
shows a half-written frame: a video or exclusive image left half written
holds its target until its whole rewrite goes.

### Lifecycle

- `cluster-render.socket` listens from boot; the first client starts the
  service. Clients reconnect by themselves (0.25, 0.5, 1, then every 2 s)
  and make their assets and layers again with their last settings, images
  and assets sent whole, a video layer's last frame sent whole.
- A client's layers go with its connection, then its assets. A video layer
  whose frames (or repeats) stop for `stall_ms` stops wanting its slot.
- On SIGTERM every target is released.

### Shader pacing

On iDrive 7 the KOMBI's renderer runs under a watchdog that restarts the
cluster and the HUD when one pass of its render loop takes 1.2 s. Uploads
and scene changes are spread over its frames, but each app shader it has not
had since its display service came up is compiled inside one pass, and
compiled shaders stay until it restarts. Many new shaders at once (a theme
of dozens of pieces, each with a shader of its own, or every scene mapped
again after a restart) add up to one long pass. cluster-render therefore
lets up to `shader_burst` (16) new shaders reach it at once, then one every
`shader_pace_ms` (125 ms) across targets: an app with up to a burst of
shaders of its own shows at once, and a layer or mesh part bringing one past
that waits its turn (`a new shader waits its turn on the display`). A layer
whose shaders the KOMBI already has goes at once. A new shader goes into a
target's scene only while the KOMBI fetches it or has it; what goes in
while it fetches counts against the burst until it has it, and if the fetch
fails the layers that brought it wait their turn again for the next.
When the display service goes away the scenes go too, and they are published
again the same way. `shader_pace_ms = 0`: no pacing. Nothing is refused:
pacing only spreads new shaders out. A single shader too costly to compile
or draw is left to the loss guard, which counts a layer's paced arrival as
its app's change.

### Loss guard

An app's layers too heavy for the KOMBI make it restart 1-3 s after they
reach it (iDrive 7, seen on the car): the cluster and the HUD go dark, the
display service (Dcsm2) goes away and comes back 8-60 s later, and the same
layers are mapped again. The loss guard (`src/loss_guard.h`) keeps such an
app off the display so the loop ends, while the other apps keep drawing:

- **Suspects.** When the display service goes away, an app is a suspect
  when, within `loss_guard_window_ms` (10 s) before it, a target it draws on
  (a visible layer or a scene) was mapped (or fetched for a preload), or it
  made a layer, asset, canvas or scene on a target asked for, or sent a
  layer's first content. Every target is mapped again when the display
  service comes back, so a loop always has suspects.
- **Strikes.** The display service back within `loss_guard_ignition_ms` (2
  min) is a strike against a lone suspect. With two or more suspects no one
  is struck.
- **One at a time.** After a loss with any suspect, the apps come back one
  at a time: the first (fewest strikes, then the one connected first) keeps
  its connection; every other app's connections close, so their layers leave
  the scenes, and their reconnects are not answered until their turn. The
  next app's turn comes once the one before has had its content on the
  display (a visible layer or a scene shown, each target it wants shown, no
  layer waiting for its first frame) longer than the window, or at the
  latest after 30 s (20 s past the window when that is longer). A loss
  meanwhile can strike only the app let in last, one let in before that
  which made something within the window, or one whose turn ended before its
  content was shown. Two of them in the window strike nobody; a second such
  loss in a row strikes the one whose event came last before it (of two at
  once, the one let in later), so the loop ends. A loss with no suspect (the
  KOMBI restarting by itself) strikes nobody and leaves every app connected.
- **Quarantine.** `loss_guard_strikes` (2) strikes within
  `loss_guard_span_ms` (10 min) quarantine the app until the next ignition
  cycle or service start: its connections close, and its reconnects get a
  `quarantine` event with the reason in place of the hello, and nothing they
  send reaches the display. One log line names the app and the timings;
  `cluster-render status` lists strikes, quarantines and the apps waiting
  their turn.
- **Ignition cycle.** The display service away `loss_guard_ignition_ms` or
  more, or the head unit asleep that long, forgets every strike, ends every
  quarantine and lets every app back at once. What came before a sleep is
  never a suspect.
- Nothing is kept on disk. `loss_guard_window_ms = 0` or `loss_guard_strikes
  = 0` turns the guard off. iDrive 8's DCSM never reports going away, so the
  guard only acts on iDrive 7.

### Identity and packaging

`hmi_5000` (the one uid allowed Dcsm2 and the RAMSES offers), participant
801, vsomeip application `cluster-demo` and clientID `"\0cluster"`, on
iDrive 7 and iDrive 8. A standalone renderer with the same identity
(`cluster-demo.service`) cannot run beside it, so the service conflicts
with it (`Conflicts=`). One systemd unit serves both generations: it runs
`cluster-render`, which starts `cluster-render-idrive7` or
`cluster-render-idrive8` in its place.

### Supported head units

Every iDrive 7 and iDrive 8 head-unit variant, on head-unit software with
vsomeip 3 (`libvsomeip3.so.3` in `/usr/lib`, which `cluster-render-idrive7`
links and `cluster-render-idrive8` loads through RAMSES 27's
`libvsomeip.so.2`; 2019 software has only vsomeip 2). On a head unit whose
variant cannot be read (a kernel command line with no `hwvariant=`, or two
that disagree), or whose software has no `libvsomeip3.so.3`, the service
draws nothing: it stays up holding only its socket, a
status request gets `not supported on this car (head unit: ...)` and any
other message an `error` event with that reason.

### Install

From the Store ([robertnisipeanu/mgu-store](https://github.com/robertnisipeanu/mgu-store)),
as a requirement of the apps that use it: the binaries, its settings and
the Node client in `/var/opt/cluster-render/`, `cluster-render.socket`
enabled. The same kit installs on iDrive 7 and iDrive 8; `cluster-render`
starts `cluster-render-idrive7` or `cluster-render-idrive8`.

To install a kit built from the working tree over SSH, with mgu-store's
deploy tool (from this repository's root):

```sh
node release/tool_artifact.js native/cluster-render --out /tmp/kit   # runs make target, writes /tmp/kit/cluster-render@<version>.tgz
<mgu-store>/deploy/hu install --artifact /tmp/kit/cluster-render@<version>.tgz
```

### Configure

[`cluster-render.conf`](cluster-render.conf) lists every setting with its
default: the generation (`auto`, `7` or `8`), the identity, the targets
(slot, content class, scene id, size, linger; on iDrive 8 the `id8_` ones),
the targets that take scene files, the guide hold, the upload budget,
shader pacing, the loss guard and the tick. A unit's own settings go in
`/var/opt/cluster-render/cluster-render.local.conf`, which updates keep;
each key there replaces the shipped value, and `key += a,b` adds to a list.
`-s key=value` on the command line overrides both. An error in the shipped
file, local_conf or the command line stops the service (exit 2).

`cluster-render status` prints the targets, the display service's state,
every client's layers and the upload cap. The log is in
`/var/opt/cluster-render/log/cluster-render.log` (and `.log.1`), in UTC.

### iDrive 8

iDrive 8 draws its cluster and HUD with RAMSES 27, which has DCSM built in:
the head unit offers content in a category and the cluster decides when to
show it ([abi/ABI27.md](abi/ABI27.md)). A target's slot is a category and
`id8_<target>_content` the content offered in it. An offered target is
`parked` until the cluster shows it; the cluster shows some categories by
itself (the middle, the HUD, and the head unit's own guiding panel) and a
widget once it is picked in its widget menu. On `23w50`, KOMBI takes back
the shown widget on a layout change and leaves it parked. With `remember`,
the service requests focus to restore the saved widget for the new layout.
There is no take-over and no guide hold, and `panel` does not exist (a layer
on it is refused).

| Target | Category | Content | Size | Where |
|---|---|---|---|---|
| `map` | `Ca_ComCenter_IC` 43100201 | 43204041 | 874x749, all shown | the middle of the cluster, between the gauges; the cluster draws its media placeholder over it |
| `hud` | `Ca_ComCenter_HUD` 43100202 | 43204012 | 353x203, all shown | the HUD, above its speed bar |
| `guide` | `Ca_GuidingPanel_IC` 43100401 | 43204051, a dynamic content | 702x213, all shown | the top centre of the cluster, over the map in the normal layout |
| `widget` | `Ca_Widget_IC` 43100301 | 43204001, a dynamic widget (43202001-43205000) | canvas 2240x896, most of it shown (below) | the middle of the cluster once picked in its widget menu, with the entry `id8_widget_description`, `_order` and `_preview` |
| `popup` | `Ca_Widget_IC` 43100301 | 43204003, a dynamic widget | canvas 2240x896, as `widget` | the middle of the cluster, on a black middle, by itself while a client draws on it: a focus request with the offer |

- **The widget's canvas** is the whole cluster. Shown, in canvas
  coordinates: about x 400-1720, y 143-765 in the normal layout and x
  690-1530, y 185-700 in the M layout, with a black notch at the top middle
  down to about y 167, dimmed behind the gauge panels and the bottom bar. A
  big picture fits best at 1140x480 at 550,220 in layout 4. The safe rect
  moves with the layout (layout 4: 630x570 at 805,125; layout 5: 612x527 at
  814,170); clients are not told it.
- **Widget options:** `id8_<target>_background_id` (43400001, 43400004,
  43400005 or 43400006 black out the cluster's own artwork behind the
  widget), `_layouts` (a mask of the cluster views it is shown in; 1 is
  ROAD) and `_focus` 1 (the cluster switches to the widget by itself
  when it is offered).
- **Remember a widget.** Set `remember` to 1 on a layer of a dynamic widget
  with `_focus = 0`. The default is 0. A visible layer that is ready or
  prewarmed opts its target in, and `set` can change this while it is offered.
  The service saves the last widget shown in each layout in
  `/var/opt/cluster-render/state/widget-selection`; showing a dynamic widget
  with no layer opted in clears that layout's entry. It asks the cluster for
  the saved widget 300 ms after the first layout report of a new offer (start
  or wake), a layout change, a release of the widget while a system overlay
  hid it, the end of a static-focus pop-up that interrupted it, or the layer
  opting in while the widget is parked. The request stays, the widget hidden
  or not, until the cluster releases the shown widget, the layout changes,
  another widget shows, the layer opts out, the offer stops or a static-focus
  pop-up is offered. A refused request waits for the next of the moments
  that ask for the widget. When the cluster reports `NotFocused` while the
  widget is shown and then releases it, the driver picked another widget:
  2 s later, unless it is focused again or the layout changes, that layout's
  entry is cleared, at once if the offer ends or the layer opts out first.
- **Your own widget.** A target is its keys: `id8_<name>_<field>` for any
  name of lowercase letters and digits, with the fields `category`,
  `content`, `scene_id`, `size`, `linger_ms`, `description`, `order`,
  `preview`, `background_id`, `layouts` and `focus`. A tool installed under
  `/var/opt/<id>/current` adds one with a drop-in there,
  `cluster-render.d/<name>.conf`, which goes with the tool on uninstall;
  the unit's own drop-ins go in `/var/opt/cluster-render/conf.d/`
  (`cluster-render.conf` has an example). A drop-in adds its targets and
  scene ids with `+=` (`id8_targets += mywidget`, `id8_scene_ids_allowed +=
  0x4d4755000020`) and sets only those targets' keys. Each target it adds
  is a widget: category `Ca_Widget_IC` 43100301, a dynamic widget content
  (43202001-43205000, never the head unit's own 43202020-43202120) and a
  scene id `0x4d4755……`, none of them another target's; the drop-ins
  together add at most 8 targets. `_preview` is a regular file of at most
  1 MB. A drop-in is read only as a regular file owned by root and writable
  by no one else; a bad one is skipped whole, with a warning in the log,
  and the service runs without it. `cluster-render status` lists each
  drop-in, `loaded` or `skipped` and why.
- Whether the cluster shows `guide`'s content, and which content it shows
  there during route guidance while the head unit offers its own guiding
  panel in the same category, is not known yet.
- What the head unit does when `cluster-render.service` exits or is
  restarted on iDrive 8 is not known: don't stop or restart it on an
  iDrive 8 car.
- Content ids the head unit offers itself (`C_NaviMap_IC` 43200501,
  `C_GuidingPanels_IC` 43201101, `C_Media_IC` 43202120, ...) are never
  offered: two providers of one content fight.

### Building and testing

In `native/cluster-render`:

```sh
make test                       # every host test
make test-x86                   # the C++ tests with the unit's gcc 7.5 in Docker (SSE2 paths)
make target                     # build/target/cluster-render, cluster-render-idrive7, cluster-render-idrive8
                                # and libcluster_render_client.a, every import checked against the units' libraries
make test-ramses ROOTFS=…       # every layer kind and a scene file on the unit's own libramses
make test-ramses27 ROOTFS=…     # the same on an iDrive 8 unit's libramses 27
```

The host tests need a C++14 compiler and Node; the rest need Docker
(linux/amd64, the image `cluster-render-build` from `docker/Dockerfile`).
`ROOTFS` is a copy of the unit's root filesystem, which is not part of this
repository.

Releases: [release/README.md](../../release/README.md).

### License

The service is GPL-3.0-or-later ([LICENSE](LICENSE)). What apps compile in
or copy, `include/`, `client/`, `kit/`, `js/cluster_render_client.js`,
`js/example_gauges.js` and [PROTOCOL.md](PROTOCOL.md), is MPL-2.0
([LICENSES/MPL-2.0.txt](LICENSES/MPL-2.0.txt)), so apps under any license
can use them; they reach the service over a socket. `abi/include/ramses19/`
declares the API of RAMSES (BMW Car IT, MPL-2.0) and the symbol lists name
the exports of RAMSES and vsomeip, so they are MPL-2.0 too;
`abi/include/ramses27/` is RAMSES 27.0.116's own headers, unchanged, with
their notices (BMW Car IT, MPL-2.0);
`dcsm/third_party/vsomeip/` is COVESA's vsomeip, MPL-2.0, with its own
notices. Source, script and build files name their license in an SPDX
header; the rest is GPL-3.0-or-later.
