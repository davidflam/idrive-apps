# iX3 right card and gear window

The app now draws only the segmented layout described at the end. The
continuous band and the live tests A–F, which changed it in place, are
gone. Their measurements stay here as the reason for that layout.

## The two rectangles

All coordinates use the top left of the 1920 × 720 panel as the origin.

* The **upper** rectangle covers part of the right instrument. On the
  parked iX3 in P, the 2026-12-21 photos show the map around a black
  centre in D and the same centre over an opaque checker in E and F.
  Measuring the inner edges relative to the known 215 × 140 patch in
  each photo gives approximately (1422, 323), 185 × 114. Camera angle,
  edge blur and colour thresholds account for several pixels of uncertainty.
  Outside the parked tests, keep moving detail out of the whole patch at (1400, 310). The map
  encoder can skip only fully hidden blocks. D removes the right cover
  as well as making the card transparent.
* The **lower** rectangle is a window through the app at the native gear
  letter. [M Track's geometry](https://github.com/markwwd/BMW-Apps/blob/a0955e0c4aae56629880ccf3a2b50aebb0ac9c95/apps/markwwd_mtrack/mt_config.js#L23-L24)
  defaults to (1380, 660), 80 × 60.
  [The view](https://github.com/markwwd/BMW-Apps/blob/a0955e0c4aae56629880ccf3a2b50aebb0ac9c95/apps/markwwd_mtrack/mt_view.js#L214-L229)
  allows an X offset. [The background shader](https://github.com/markwwd/BMW-Apps/blob/a0955e0c4aae56629880ccf3a2b50aebb0ac9c95/apps/markwwd_mtrack/mt_shaders.js#L172-L182)
  makes this window or the stock bottom row transparent. Our
  [cutout](../../../native/cluster-render/PROTOCOL.md#cut-outs) excludes
  both dashboard and map layers. Changing only the dashboard alpha would
  leave the map underneath.

Extrapolating the left and right checker edges down to the white P in
photos E and F puts its bright pixels around x = 1395–1420. This is an
estimate of the glyph, with extra uncertainty from extrapolation. It
fits horizontally inside F (1380–1460). A simple X offset of the letter
looks less likely than a larger reserved area. The P was visible even
in E, so it cannot confirm that the full F window was open.

[The original X3 M40i report](https://github.com/bimmer-lab/apps/issues/5#issuecomment-6887159835)
links covering the lower letter to the upper box. [Cluster Themes](https://github.com/bimmer-lab/apps/blob/main/apps/cluster_themes/README.md)
also describes cars that need the whole bottom strip kept clear.
[The G80 report](https://github.com/robertnisipeanu/idrive-apps/issues/199)
used a shorter layer from the start. A live cutout cannot establish
whether a box is latched at first presentation.

## Evidence and limits

All 18 exported renderer status snapshots from Dec 14–20 show slot
0x203 at status 2 and 0x200 at status 0. That agrees with
[panel arbitration](../../../native/cluster-render/README.md#arbitration).
The normal right HMI widget is an unlikely source. The observations are
consistent with a native selector overlay. The snapshots predate A–F
and cannot identify a specific KOMBI process or show obscured pixels.

Of 644 timestamp-distinct statusGearboxDrive observations with both
named stages in the samples and waze-on-cluster logs, 37 had different
actual and target stages, including 23 N/P pairs. These are samples,
not counts of physical shifts. The old 2 s note interval can miss
intermediate stages. The new selector notes preserve changes in the
reported pair and display program with monotonic time, independently
of raw note throttling. A transition might cause the cluster to redraw
the selector, but these signals alone cannot establish that a mask
disappeared. No new vehicle queries are needed.

## Parked comparison

In the original series C showed the native strip but the card itself
was black. B had the same ambiguity. Both now use the checker. Keep
the same theme and remain stopped in P for the entire comparison.

| Mode | Opening | Interpretation if this is the first full checker |
| --- | --- | --- |
| E | None | Mask already absent, so the run cannot establish a window effect. |
| F | 80 × 60 | The default M Track opening suffices in this state. |
| B | 128 × 96 | Extra space above or left of the letter matters. |
| C | 1920 × 96 | A larger part of the bottom strip matters. |

If the centre clears, return to E to check reversibility. If it stays
black throughout, these live openings did not clear it. G–K test the initial geometry of a newly created scene.

## Native selector timing on the iX3

In the first parked recording the checker fills the rectangle in the
samples at 1.20, 1.23 and 1.27 s as the lower P disappears. The test
pattern itself is gone at 1.30 s. Its absence after that point cannot
measure how long the mask stayed clear. Do not shift to reproduce this.

In the second recording, after **Show on → Off**, the map is gone by
4.78 s. Around 5.03 s the custom cards fade out but the black rectangle
remains over the original gauge. ECO PRO returns to the right before
the gear. The large P appears inside the rectangle around 10.71 s, briefly
sharing a frame with the lower P. The black patch recedes as the lower P
disappears. This strongly suggests a native selector transition. The
recording does not identify its trigger or establish a fixed timeout.

G–K close the dashboard connection and release the cluster map feed.
The eight-second wait starts at the first off acknowledgement, allowing
margin over the roughly six seconds observed. The acknowledgement
confirms the producer state only. Check the large P visually. Each
selection starts its own 60-second deadline including preparation. Log
markers are `panel probe:` in the producer and `panel test:` with the
delay until all required layers are shown in the app.

Use G as the reference. H changes only the separator, I opens more of
the strip, J confines the map to the centre and K removes the map.
All five omit the custom bottom readouts and keep the checker. A full
checker in K alone would implicate map placement or map layer presence.
If even K stays black, the dashboard alone may be sufficient to trigger
the native change. A video showing whether the large P first returned
is essential for distinguishing that case from an incomplete reset.

## Restoring the bottom readouts

On the iX3 the recorded K sequence showed the large P returning at
about 7.0 s, followed by a complete checker at 10.3 s. The parked
photos for G, H, I and J also showed a complete checker. H concealed
the residual outlines at the lower edge. These samples establish
visibility at the times recorded. They cannot establish persistence
or distinguish which part of the teardown and geometry change mattered.

Use the same theme and stay in P at zero speed. For each letter, watch
the return of the large P during preparation and record the right card
for at least 15 seconds after it appears. Every test expires 60 seconds
after selection, including the eight-second wait after release.

* L keeps H's separator and uses the usual range and battery readings
  inside the previously occluded rectangle. Look for both numbers and
  the charge bar. Missing readings use the normal placeholders.
* M starts again from H with the checker and adds the left readouts
  from x = 0 to 588. N adds the right side from x = 1460 to 1920.
* O adds the centre from x = 680 to 1332. Its upper edge starts at
  y = 658 to meet H's step. The gaps from 588 to 680 and 1332 to
  1460 below the separator are left to the belt and gear displays.
  No full-width background or late cutout is used in M, N or O.
* P requests a 1920 × 720 map with the usual band from y = 624.
  Compare with the photos of E to see whether a fresh full-size composition can
  display the same checker. As in the other fresh scenes, the map
  service omits cover optimizations, host overrides and turn cards.
  A positive result alone cannot isolate a single compositor mechanism.

Bounds above are half-open. None of these choices changes the saved
layout, the range estimator, or the normal dashboard on return.

## Segmented dashboard

The five parked iX3 photos from the L–P series show the 147 km and 42%
readings in L, a complete checker in M through O and a black centre in P.
O and P both had the release delay. P changed the map height and the
band together, so the photos do not isolate the trigger or measure
how long the readings stay visible.

The normal segmented layout combines L's readings with O's stepped
separator. The centre ends at x = 1196, leaving the car's mode and
gear together until x = 1460. This avoids the partial second ECO PRO
label seen at O's edge. The belt gap remains [588, 680). The map uses
the normal performance profile and turn cards. The dashboard reports
only the opaque card interiors and bezel for cover optimization.

The first live dashboard message requests `panel_layout=stepped`.
The normal speed and layer checks still precede that message. The
eight-second preparation remains exclusive to G–P. Check the first
appearance and a reconnect on the car. The software renderer cannot reproduce the native mask.
