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
