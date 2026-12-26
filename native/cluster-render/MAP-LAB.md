# Native map lab for the 0.9.3 architecture

The release process owns the component versions. This experiment keeps
the existing wire format, 5500 KiB/s ceiling and head-unit defaults.
Only iDrive 7 native panel video layers can opt in. Run the lab before
considering changes to a car.

## Independent controls

* `map_v2 = 1` learns a fixed planning cost and a cost per dirty tile from
  successful fresh partial updates. The estimate reserves 60% of a frame
  period for these stages. Under pressure the remaining byte and time
  budgets both constrain optional side detail. The centre, high contrast
  changes and overdue tiles stay mandatory. Four priority buckets favour
  larger differences, older detail and inner bands. This is a soft limit.
  A mandatory update can still exceed a frame period.
* `map_cache_mib` accepts 0, 1, 4, 16, 32, 64 and 128. The CPU packer
  can reuse an 8-byte RGB fit only after checking all 48 RGB input bytes.
  Each 64-byte entry has a signature. Workers use disjoint halves.
  A miss or collision runs the original fit. The hybrid GPU path bypasses
  this feature. Only one layer can hold the cache, independently of the
  pixel quota. Increasing capacity can increase random DRAM traffic.
* Admission requires Linux `MemAvailable` of at least 1024 MiB plus
  128 MiB plus the requested capacity. A periodic check releases it below
  1024 MiB or if the reading disappears. A new layer can try again.
  This global estimate does not account for cgroup limits or sudden demand.
  Keep both controls at zero outside experiments.
* With native timing statistics and map diagnostics enabled, the service publishes
  `/run/cluster-render/map-frames.csv` beside `stages.txt` at the stage
  reporting interval. The service retains 2048 numeric records of successful
  writes across layers, with a sequence number, layer, monotonic completion
  time, fresh flag, bytes, tiles, stage and flush times in microseconds,
  cumulative holds and pressure class. No images or navigation text are
  recorded. The existing log collector includes files in that directory.
  Older archives supply window means only.

## Joint rate, distortion and execution time

Set `map_rd = 1` to test the joint planner on an eligible iDrive 7
1920×720 native panel at 20 fps or above. Leave `map_v2 = 0`.
The shipping configuration keeps both off. The experimental test
package opts in separately. The renderer still enforces its upload
ceiling and the normal pacer. No additional worker is required.

* After a successful moving update, track bytes relative to the map's
  90% share of the link and processing time relative to the frame period.
  Smooth both with a quarter weight on each new sample. Limit accumulated
  byte credit and debt to three frame budgets. Do not train on a failed
  upload. The calibrated replay substitutes the modeled processing time
  for host timing.
* Evaluate the multivariate cost in three local decisions. Prices are
  integer approximations for the real-time path. ColorVideoVDP runs
  offline to compare operating points. There is no neural model, frame
  queue or per-pixel floating-point cost on the head unit.
  1. For a luma block with minimum L, maximum H and rounded mean M,
     the cost of flattening is `H-L + min(M-L, H-M)`. The second term
     favours balanced edges over isolated outliers. Keep the samples
     when that loss exceeds the detail price or a hard span limit.
     Under light motion, price and limit are 24 and 16. At 72% link
     use, with debt or under processing pressure they become 17 and 12.
     Add one price unit for 94% link use or debt, and one for CPU time
     reaching 110% of a period. Scalar and SIMD decisions must agree.
  2. Quantize the candidate to a four-level grid. Compare the maximum
     absolute luma error of reuse against the new error plus a change
     penalty of three levels, or four at 110% CPU time. This hysteresis
     discourages flicker. The measured temporal residual is a separate
     diagnostic. The service does not retain a second raw video history.
  3. Average each chroma component on its 2×2 support with a two-level
     deadband. Flat blocks keep that value. For detail, a table compares
     `abs(v-q) * abs(v-128)` with the price of fine colour, 24 times
     the maximum error of the coarser grid on four-level input.
     A loss above that price preserves v. Steps are 8 on luma spans
     through 24 and 6 on stronger edges, centred on neutral. This spends
     dictionary entries on saturation and high contrast.
* For luma spans 1–36, retain the binary shape and half-contrast of
  5, 8 or 12 for spans through 16, 24 or 36. For spans 25–36, round
  the midpoint to four levels instead of eight to reduce brightness
  jumps. Larger spans retain four selectors and eight-level endpoints.
* The approximation skips bilinear chroma filtering and RGB least-squares
  fitting during motion. It can lose colour on lettering and edges.
  The ordinary RGB encoder remains the quality reference. Switching
  encoders refreshes all blocks. Quiet input allows exact refinement.
* Rebuild the table of 2×2 groups using the persistent colour IDs.
  Overflow falls back through horizontal pairs, individual IDs and direct
  blocks. The on-wire layout and shader are unchanged.

## Google24 field replay

The 0.9.3 reference covers the full native 1920×720 panel. The producer
publishes a rounded atlas into one of three slots. The renderer can hold
one immutable original during motion. Each phase claims three block rows
at a time. Scan and fit independently space probes after costly joins,
using P95 and P99 over up to 100 recent dispatches.

Run from `native/cluster-render` on Linux with Python 3.10 or later.
Allow about 1 GiB for the pinned video and 4.1 GB of temporary RGB data.
The log archive stays local. Use the same compiler and flags for paired
runs. Choose two available physical cores for the timing measurements.

```bash
set -euo pipefail
flags='-std=c++14 -O2 -g -Wall -Wextra -Werror -msse4.2 -mpopcnt -mtune=intel'
make -j4 CXX=g++ CXXFLAGS="$flags" build/host/map_bench
python3 -B -m unittest discover -s tools -p 'test_map*.py'
bash tools/map_videos.sh --google24
export MAP_ARCHIVE="$LOGS/woc-logs-20261219T185118Z.tar.gz"
export MAP_CPUS=10,11
bash tools/map_field_eval.sh
```

The default run reproduces the fixed 0.9.3 calibration. It measures host
times and exercises native code but keeps the timing model fixed. Use a
paired run to estimate the performance impact of future code changes.
Keep a copy of the 0.9.3 benchmark before building a candidate.

```bash
cp build/host/map_bench build/reference093
# After building the candidate in a separate build directory
MAP_REFERENCE=build/reference093 MAP_CANDIDATE=build/candidate/host/map_bench \
    MAP_OUT=build/field/paired bash tools/map_field_eval.sh
```

For the 0.11.1 capture use the matching 0.10.153 renderer as the
reference. Keep the same compiler flags for both binaries.

```bash
MAP_ARCHIVE="$LOGS/woc-logs-20261220T143255Z.tar.gz" \
    MAP_REFERENCE=build/reference0111 MAP_CANDIDATE=build/candidate/host/map_bench \
    MAP_INDEX_ONLY=1 MAP_OUT=build/field/dashboard bash tools/map_field_eval.sh
```

The 0.11.1 capture already contains the shared planner and packer. It starts
with unit cost factors. With `MAP_INDEX_ONLY=1` only the paired index median
changes the forecast, and the half-gain case halves that change. The renderer
log supplies 325 windows, of which 308 cover continuous motion (34,957
frames). Five contiguous holdouts yield 22.36 predicted vs 22.47 observed
fps with 0.48 fps mean absolute error. Each rate divides total frames by
total time. The 33 severe windows have 20.84 predicted vs 20.44 observed
fps and 0.77 fps mean absolute error. Inspect `validation.by_pressure` in
`calibration.json`. The scheduler bands use measured run-queue wait per
second. They describe the held-out windows and do not influence the fit.
The Google24 replay uses only pressure from the drive, so its delivery
rate can differ from this field forecast.

The original archive digest identifies the 0.9.2 drive used for calibration.
The journal recovers 284 windows. Verify the 221 overlapping log windows
before selecting the 228 with continuous motion. The data contains
175 overlapping pressure traces of 487 ticks. Nominal and peak use the
median and maximum mean pressure. Validation holds out five contiguous
groups from the same drive. The field forecast separately fits cadence
to wall time and caps it at 24 Hz.

The matched medians below convert the measured drive costs to the
0.9.3 reference. The previous renderer shared 5,119 of 19,648 dense plans.
The original comparison applied this fraction to both shared phases.
A paired run alternates the two binaries, reversing order in round two.
It multiplies each reference factor by the new median divided by the
reference median on this host. The clip, video order, remaining stages
and wire budget stay fixed.

| Stage | Drive build on host (ms) | 0.9.3 on host (ms) |
|---|---:|---:|
| Planning | 1.1136 | 0.6510 |
| Colour fitting | 0.9541 | 0.6366 |
| Indexing | 1.7623 | 1.7760 |

The QUEUE2 clock uses one row per source tick. Each row stores fixed
and per-block costs for planning and remaining work, extra dispatch
time and the CPU cost per encoded byte for upload and flush. Apply the
scheduler stretch once. The native encoder computes actual bytes and
updates its reference only after a committed frame. Stress cases cover
peak pressure, half the parallel gain, P95 dispatch delay and short
stalls from the frame history. The wire budget remains 4950 KiB/s.

Inspect `calibration.json`, `results.csv`, `new-nominal.quality.csv`,
`new-bursts.csv` and `rgb.json` in `build/field/results`. The nominal
check requires 487 fresh updates, no holds or replacements, 24.00 fps
reported, exact reconstruction and settling, mean traffic within budget,
PSNR of at least 35 dB, sampled SSIM of at least 0.97 overall and on each
of the four hard sets, and stage P95/P99 at most 50/80 ms. The hard sets
overlap. The full RGB and reference hashes must match the accepted 0.9.3
replay. Check stress results separately. The measurements exclude actual
phone delivery and panel scanout.

## Offline ColorVideoVDP

For an intentional change to the encoder, compare matched runs with
[ColorVideoVDP](https://github.com/gfxdisp/ColorVideoVDP). Review the
scores before considering any update to the pinned RGB hashes.

The optional Python environment is isolated from packaging and the MGU.

```bash
uv venv --python 3.11 build/cvvdp-venv
py=build/cvvdp-venv/bin/python
uv pip install --python "$py" --index https://download.pytorch.org/whl/cpu \
  torch==2.7.1+cpu torchvision==0.22.1+cpu
uv pip install --python "$py" cvvdp==0.5.8
"$py" -B tools/map_cvvdp.py --base build/reference093 \
  --candidate build/candidate/host/map_bench \
  --base-curve build/field/paired/reference-nominal.curve \
  --curve build/field/paired/new-nominal.curve --sensitivity \
  --out build/field/paired/cvvdp.json
```

The default crop is the central 512×384 at (704,160) for ticks 70–93.
Use `--rect 520 100 880 560 --frames 49 48` for the wider rotation or
`--frames 0 487` for the entire timeline. RGB24 data is written to a
temporary directory and deleted after scoring. Allow 4 × width × height
× 3 × frames bytes on disk. Exports happen outside the timed stages.
Each run requires 487 fresh updates at 24.00 reported fps, reconstruction
and settling. The script checks the pinned input, both reference hashes,
sizes and finite scores. It fails on a nonpositive primary JOD change.
Always run the separate throughput and SSIM check as well.

Use `--diagonal` (inches), `--distance` (m), `--peak` (cd/m²), `--ambient`
(lux) and `--contrast` for measured conditions. Defaults of 12.3, 0.70,
300, 100 and 1000 are hypotheses. The sRGB model uses the full panel
geometry even when scoring a crop. It assumes 24 Hz with replicated
temporal padding, so inspect delivery jitter separately. Higher JOD is
better. Small differences are model estimates and do not demonstrate a
visible improvement or guarantee text legibility. Do not tune on every
clip used for reporting.

## Minimalist dashboard and optical reference

Use the pinned December 22 capture with the current dashboard. In the
24 Hz segment, the CarPlay SPS and the masked atlas both report 1920×720.
The full-panel quad is 1920×646. The aligned bezel hides 72,192 source
pixels. The historical test still uses 387,344 hidden pixels and is a
separate regression control.

Run from native/cluster-render. Use a fresh build directory per flag set.
The offline Python environment needs NumPy, Pillow and the optional
ColorVideoVDP environment above. The chart uses DejaVu Sans Mono.

```bash
archive="$LOGS/woc-logs-20261222T235655Z.tar.gz"
python3 -B tools/map_resolution.py "$archive" --pretty
python3 -B tools/map_trace.py "$archive" --fps 24
python3 -B tools/map_trace.py "$archive" --fps 20
lab=build/optical
flags="-std=c++14 -O2 -g -Wall -Wextra -Werror -msse4.2 -mpopcnt -mtune=intel"
make -j4 BUILD="$lab/ref" CXXFLAGS="$flags" "$lab/ref/host/map_bench" "$lab/ref/host/map_project.so"
make -j4 BUILD="$lab/fast" CXXFLAGS="$flags -DCR_MAP_FOCUS=448" "$lab/fast/host/map_bench"
make -j4 BUILD="$lab/fine" CXXFLAGS="$flags -DCR_MAP_FOCUS=448 -DCR_MAP_EDGE=24 -DCR_MAP_LUMA_ONLY=1" "$lab/fine/host/map_bench"
lib="$lab/ref/host/map_project.so"
export OPENBLAS_NUM_THREADS=1
BUILD="$lab/ref" python3 -B -m unittest discover -s tools -p 'test_map*.py'
for trial in fast fine; do
    python3 -B tools/map_frontier.py "$lab/ref/host/map_bench" "$lab/$trial/host/map_bench" \
        --archive "$archive" --lib "$lib" --linear --out "$lab/$trial/results"
done
r="$lab/fast/results"
python3 -B tools/map_optics.py "$r/0-nominal.packed" --height 646 --lib "$lib" --out "$r/control.json"
python3 -B tools/map_optics.py "$r/1-nominal.packed" --height 646 --lib "$lib" --linear --out "$r/center.json"
python3 -B tools/map_optics.py "$r/1-nominal.packed" --height 646 --lib "$lib" --linear \
    --frames 70 24 --cvvdp-base "$r/0-nominal.packed" --out "$r/video.json"
python3 -B tools/map_chart.py generate --out "$lab/chart"
for scene in day night; do
    MAP_RD=1 MAP_PANEL_HEIGHT=646 MAP_PACKED_TRACE="$lab/chart/$scene.packed" \
        "$lab/fast/host/map_bench" --nv12 24 "$lab/chart/$scene.nv12" --heavy >"$lab/chart/$scene.csv"
    python3 -B tools/map_chart.py score "$lab/chart/$scene.packed" --root "$lab/chart" \
        --height 646 --linear --scene "$scene" --lib "$lib" --out "$lab/chart/$scene.json"
done
```

The native benchmark can return 1 for a rejected PSNR even when all
encoded bytes and settling are correct. Review the CSV. The frontier
keeps such trials visible and records the failures in `blocked_by`.
Pareto membership alone never qualifies a package. A full packed trace
uses about 321 MiB per replay.

* The control uses the current encoder. The two experiments protect strong
  luma transitions in the outer 448 columns on each side. Fast averages
  smoother areas and coarsens chroma. Fine retains original chroma policy
  and uses a smaller luma step. The separate CR_MAP_DETAIL modes 1 and 2
  keep four selectors for weak edges with raw or shared endpoints.
* Each packed record has a little-endian uint32 source tick and 691,200
  bytes of verified block data. A missed source tick repeats the previous
  picture. This measures missed updates at source time. It excludes
  absolute presentation delay and physical scanout.
* The reference is the demo NV12 input before level rounding, sampled
  bilinearly at the output coordinates. The CPU shader twin decodes the
  transmitted blocks. The linear preview mixes two decoded rows and has
  no measured panel GPU cost. It is disabled in production.
* Frontier statistics use the 1920×96 strip at y=270 in the hardest 24
  consecutive ticks, including the side fades. The full-clip center test
  scores every pixel of 512×384 at (704,160). No instruments are drawn.
  Compare these independently from the sampled packed-reference metrics.
  The SSIM implementation uses local 7×7 luma windows. The chart measures
  a synthetic slanted edge, thin strokes and closed-set glyph recognition
  before the side fades. It does not establish real road-label readability.
* The new calibration fits 17 continuous-motion windows (1,921 frames)
  and holds out five contiguous groups. Its 24 Hz prediction MAE is
  0.64 fps. Nominal and peak select from nine pressure sequences. The
  2,048-frame ring comes from the later 20 Hz layer. Only normalized
  within-window variation from it enters the separate burst sensitivity
  test. Host time ratios use three alternating runs per build.

### December 22 replay results

| Encoder | Nominal fps | Peak fps | Burst sensitivity fps | Nominal max gap | Packed PSNR |
|---|---:|---:|---:|---:|---:|
| Control | 22.96 | 22.76 | 22.51 | 64 ms | 36.12 dB |
| Fast | 24.00 | 23.75 | 23.65 | 46 ms | 29.46 dB |
| Fine | 23.25 | 23.05 | 22.76 | 61 ms | 35.22 dB |

Another fast run produced the same nominal pictures, a 47 ms maximum
gap and 23.60 fps under bursts. In the nominal center crop, fast plus
linear improved mean SSIM from 0.9457 to 0.9704 and mean MS-SSIM from
0.9823 to 0.9916. The SSIM fifth percentile reached 0.9640, below 0.97.
On ticks 70–93 the same fast trace scored 0.9582 without interpolation
and 0.9709 with it. ColorVideoVDP scored 7.78 JOD for control and 9.76
for fast plus linear on this crop and interval, including missed updates.

Day and night glyph recognition reached 100% on the fast chart, with
relative MTF50 of 1.13 and MTF10 of 1.08–1.09. On actual demo content,
mean edge contrast under the fades reached 0.91 on the left and 0.89 on the right.
High chart values can coexist with lost map detail. Keep the existing
release checks and hold these experiments until cadence, center and
side detail pass together. The archive contains no original paired
CarPlay frames for a physical equivalence test.

### Dense index and row scheduling experiment

Use the same Google24 input, build flags, projection library and December
22 archive as above. Both switches default to zero. The native RD path
keeps the 16-bit selectors and compares all eight key bytes. The larger
block and square tables reserve another 320 KiB per eligible layer. A
change in dictionary rebuild timing can change the byte feedback to the
next RD decision. Check the decoded blocks and the sequence quality.

```bash
for mode in index fused; do
    extra="-DCR_MAP_INDEX_TRIAL=1"
    if [ "$mode" = fused ]; then extra="$extra -DCR_MAP_FUSE_ROWS=1"; fi
    make -j4 BUILD="$lab/$mode" CXXFLAGS="$flags $extra" test-kit \
        "$lab/$mode/host/map_bench" "$lab/$mode/host/compositor_test"
    "$lab/$mode/host/compositor_test"
    python3 -B tools/map_frontier.py "$lab/ref/host/map_bench" "$lab/$mode/host/map_bench" \
        --pricing "$mode" --archive "$archive" --lib "$lib" --linear --out "$lab/$mode/results"
done
r="$lab/fused/results"
for sampling in native linear; do
    extra=""
    if [ "$sampling" = linear ]; then extra=--linear; fi
    python3 -B tools/map_optics.py "$r/1-nominal.packed" --height 646 --lib "$lib" $extra \
        --out "$r/$sampling.json"
done
python3 -B tools/map_optics.py "$r/1-nominal.packed" --height 646 --lib "$lib" \
    --frames 70 24 --cvvdp-base "$r/0-nominal.packed" --out "$r/hard-center.json"
# Diagnostic only. Keep admission, feedback, the on-wire limit and the
# overlay reserve. Set CPU, dispatch and byte-dependent CPU cost to zero.
awk 'BEGIN {print "QUEUE2"; for (i=0; i<487; i++) print "0 0 0 0 0 0"}' > "$r/wire.curve"
MAP_CURVE="$r/wire.curve" MAP_TRACE="$r/wire.ticks" MAP_PANEL_HEIGHT=646 MAP_RD=1 \
    "$lab/fused/host/map_bench" --nv12 24 build/map-videos/google24.nv12 --heavy > "$r/wire.csv"
```

Index-only pricing fixes the plan and pack multipliers at one. In the
fused build the scan prepares and fits the same strips with one dispatch
and one join. Charge the combined time against the sum of both calibrated
costs. Charging each counter separately would make fitting look free.
The first RD update and full refresh still use independent packing. Under
the same peak curve with the dense index, both schedules produced
byte-identical packed records. The measured pressure timeline is unchanged.

| Trial | Nominal fps | Peak fps | Burst fps | Peak stage P95 | Fresh ticks at peak |
|---|---:|---:|---:|---:|---:|
| Control | 22.96 | 22.76 | 22.51 | 52.25 ms | 462/487 |
| Dense index | 23.35 | 23.25 | 23.05 | 44.42 ms | 472/487 |
| Dense index and fused rows | 23.36 | 23.30 | 23.11 | 42.02 ms | 473/487 |

The median of three host runs reduced mean index time from 1.645 to
1.035 ms, combined join time from 64 to 39 µs per write, and stage P95
from 4.815 to 3.268 ms. These are host timings. At peak the simulator
still replaced 14 ticks, including four of the hardest 24. Making all
work serial under contention delivered 22.40 fps at peak. That policy
was discarded.

With the dense index and fused rows, zero CPU cost still delivered only
475/487 ticks. All 12 replacements occurred between ticks 70 and 175.
The wire queue remains a constraint even though nominal mean throughput
was 4,212 KiB/s against the map's 4,950 KiB/s budget. This diagnostic
also changes time feedback, so the difference in counts cannot be
attributed additively to CPU wait.

Nominal SSIM against the packed reference was 0.98046. Against the NV12
source in the center, native sampling scored mean 0.95029 and P05 0.94864.
The two-tap preview scored 0.96422 and 0.96324. Even on fresh ticks alone
its P05 was about 0.964. On ticks 70–93 native ColorVideoVDP improved
from 7.78 to 8.02 JOD. Coarsening the endpoint palettes reached 23.75 fps
nominal and peak, but the two-tap center P05 fell to 0.95896. That
variant was discarded. The retained switches are for offline comparison.

Adding both switches to the earlier fine and fast builds gave these
results with fused pricing.

| Side policy | Nominal fps | Peak fps | Burst fps | Maximum gaps in ms | Packed SSIM on hardest 24 |
|---|---:|---:|---:|---|---:|
| Fine | 23.50 | 23.50 | 23.31 | 61 / 61 / 74 | 0.967 nominal, 21 fresh |
| Fast | 24.00 | 24.00 | 24.00 | 42 / 43 / 68 | 0.905 nominal, 24 fresh |

Fast delivered all 487 frames in each run. The three packed traces were
identical. Full-clip center SSIM mean and P05 were 0.95618 and 0.94911
with native sampling, 0.97022 and 0.96411 with two taps. On the outermost
448×96 strips at y=270 over ticks 70–93, native mean edge contrast ratios
with fades were 0.786 left and 0.594 right. The almost uniform faded
regions scored above 0.99 in SSIM despite lost contrast. The fast policy
still fails both cadence regularity and detail checks.

### Compact block IDs and temporal dictionaries

The offline switch `CR_MAP_TEMPORAL=1` enables layout 4 on the unrolled
1920×720 RD path. It uses the same 960×180 RGBA8 texture. The transport
preserves all eight bytes of each fitted block. Rate feedback can still
change the next frame's fit. Both the encoder and the corresponding
shader must be built with the switch. Leave it off for the car.

* Each group of 32 blocks stores a base ID and a spill offset. One byte
  selects a frequent word, one of the last 32 insertions, or an explicit
  16-bit ID in the group's spill list. Sampling determines the frequent
  list. All dictionary lookups compare complete keys.
* A word references two independent tables for RGB565 endpoints and
  selector patterns. Only new entries are uploaded after the prefix.
  Word IDs can restart while the two component tables stay resident.
  Component exhaustion triggers a full rebuild. Overflow falls back to
  the existing layouts. A refused flush invalidates the texture.
* The encoder reserves about 1.58 MiB per eligible RD layer in addition
  to the dense trial. A clean mask sends nothing. A nonempty mask still
  pays for the full code prefix, at least 97,920 bytes before spills.
  The extra dependent texture reads have no measured MGU cost yet.

Use the existing Google24 setup above. Build each variant in a fresh
directory. The second candidate adds four-level weak edges and a finer
chroma grid. The two-tap projection remains a CPU preview.

```bash
for mode in temporal precision; do
    extra="-DCR_MAP_INDEX_TRIAL=1 -DCR_MAP_FUSE_ROWS=1 -DCR_MAP_TEMPORAL=1"
    if [ "$mode" = precision ]; then extra="$extra -DCR_MAP_DETAIL=3"; fi
    b="$lab/$mode"
    make -j4 BUILD="$b" CXXFLAGS="$flags $extra" test-kit \
        "$b/host/map_bench" "$b/host/compositor_test" "$b/host/block_gl_check"
    "$b/host/compositor_test"
    "$b/host/block_gl_check"
    python3 -B tools/map_frontier.py "$lab/ref/host/map_bench" "$b/host/map_bench" \
        --pricing fused --archive "$archive" --lib "$lib" --linear --out "$b/results"
    for case in nominal peak bursts; do
        python3 -B tools/map_optics.py "$b/results/1-$case.packed" \
            --height 646 --lib "$lib" --linear --out "$b/results/$case-linear.json"
    done
done
```

Three interleaved host runs per variant, December 22 pressure timelines,
5,500 KiB/s total and 4,950 KiB/s for the map. Rates include the last
transfer. Gaps measure the start times of fresh frames. Values depend
on host timing. The burst trace is a sensitivity test.

| Configuration | Nominal fps | Peak fps | Burst fps | Fresh frames of 487 | Largest gaps (ms) | Nominal KiB/s |
|---|---:|---:|---:|---|---|---:|
| Prior dense + fused | 23.36 | 23.30 | 23.11 | 474 / 473 / 469 | 63 / 61 / 76 | 4,212 |
| Temporal | 23.99 | 23.89 | 23.80 | 487 / 485 / 483 | 43 / 49 / 78 | 3,812 |
| Temporal + precision | 23.75 | 23.69 | 23.55 | 482 / 481 / 478 | 57 / 57 / 79 | 4,254 |

Median host index time fell from 1.783 to 1.181 ms per presented frame
against the unmodified control. With all CPU terms zero and the wire
queue intact, temporal delivered all 487 frames. Precision delivered
483. Turning down detail on the outer 448 columns with luma-only
thresholds 24 and 48 gave 23.85 and 24.00 nominal fps respectively.
The latter scored 34.18 dB and 0.96468 packed SSIM with a 50 ms gap.

The temporal run scored 0.97985 packed SSIM and 0.97151 over the hardest
24 nominal ticks. Center ColorVideoVDP on those ticks improved from
7.78 to 9.61 JOD against the control with native sampling. Center SSIM
P05 against raw NV12 was only 0.94914 with native sampling and 0.96421
with two taps. The optional sharp filter reduced native mean SSIM from
0.95640 to 0.88980.

Precision with two taps scored 0.970058 center P05 with no missed ticks,
0.969991 under nominal pressure and 0.969726 on bursts. Native nominal
P05 was 0.95537. The day/night charts had perfect template recognition,
relative MTF50 of 1.047 / 1.049 and MTF10 of 1.013 / 1.015 in the preview.
Mean edge contrast ratios under the fades in the outer 448×96 strips
at y=270 were only 0.919 / 0.878 over ticks 70–93. Neither build meets
the combined delivery and optical criteria. The archive contains no
paired raw CarPlay frames. These are demo and simulator results only.
