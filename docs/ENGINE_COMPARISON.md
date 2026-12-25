# Reconstruction engine comparison: replacing Tango3DR

Date: 2026-12-08 (revised after code review). Base: `main` = `042443c`. Harness:
[`tools/engine_eval/`](../tools/engine_eval/README.md). This step only decides; nothing is
integrated into the app.

## Summary

Two open candidates, the CalculatedCausality fork's Tango3DR-API core ("fork") and
supereight2 ("se2"), were replayed on the PC with exactly the frames, poses and ARCore points
that Tango3DR fused on the phone. They were compared with the app's Tango3DR models and timed for
the live path.

**Measured (PC):**

- **Tango3DR ran at 4 cm voxels** in these scans, the app's default resolution setting (see
  Setup).
- **Quality, at equal settings, is about a tie between the two engines.** Equal settings means:
  the same truncation band, the same ≥9-vertex piece filter, confidence weights in both, and the
  fork's weight threshold tuned to 0.25 by a sweep.
  - Both beat Tango3DR's 4 cm output from 2 cm down to 1 cm: 4-85× more triangles and finer
    shapes (see the images).
  - Both keep almost all of Tango3DR's surface: at most 0.83 m² of 20.9 missing on the wall.
  - Both have Tango3DR-level noise on the cleanest flat regions.
  - The fork is more closed (open edges 2.1-4.6 % vs 4.2-9.7 %) and keeps slightly more of
    Tango3DR's surface at 2-1.5 cm. It adds more extra surface (wall new area 3.6-7.0 vs
    2.4-6.6 m²) and leaves more pieces.
  - The first version of this report claimed "the fork loses surface below 2 cm". That came from
    its default weight threshold of 1 and is withdrawn.
- **Live path** (integration plus incremental extraction per frame, single thread; desk, wall
  and the 281-frame room scan):
  - The **fork's integration alone takes 120-270 ms median per frame** with the app's space
    clearing, and 47-74 ms without it.
  - **supereight2 integrates in 5-23 ms median** (4-2 cm) and grows with the map. Its mesh
    extraction, done the simple way (re-mesh every block in view, weld, normals), costs more than
    the integration: 4 cm room p90 67 ms, or 42 ms when only the blocks around this frame's
    surface are re-meshed.

**Estimated** (phone factor 2-3× for the CPU plus 25 % for throttling, i.e. 2.5-3.75× PC time,
not measured on a phone):

- The live budget is Tango3DR's share of today's frame job: p50 27 / p90 49 ms on the S20 FE
  (room capture).
- supereight2's integration fits at 4 cm (room p90 11-12 ms → about 28-45 ms).
- Its extraction does not fit single-threaded, even at 4 cm, unless it moves off the frame job
  and only changed blocks are re-meshed.
- The fork does not fit at any setting.

**Recommendation:**

- **Build on supereight2** in two tiers:
  - **Live**: 4 cm (Tango3DR's level) with asynchronous, changed-block-only extraction and
    OpenMP pinned to 2 threads. Go finer only after the phone measures it.
  - **After the scan**: a rebuild from the saved dataset at 1.5 cm with a 4-voxel (6 cm) band,
    where speed doesn't matter.
- One engine serves both tiers. The fork's quality is no better once tuned and it cannot serve
  the live tier, so a combination adds nothing.
- Reuse the fork's Tango3DR adapter layer, paging design and texturer.
- About **4-5 weeks**. Details in [Recommendation](#recommendation).

## Setup

| | |
|---|---|
| Datasets (PC copies in the git-ignored `tools/engine_eval/testdata/`) | **desk**: `scans/20261206_step5/20261206_175835.dataset`, a chest of drawers on a floor, 67 frames, 866,981 ARCore points. **wall**: `scans/20261206_step5/wall_20261206_1846.dataset`, posters, a door with a backpack and a cap on hooks, 135 frames, 1,560,528 points. **room**: `scans/20261208_0343_capture/A_dataset/dataset`, captured 2026-12-08, 281 frames; used for live timing only (no Tango3DR model saved). `20261206_merged45/check5_dataset_ai_off` was made from a dataset that stayed on the phone, so it was not used. |
| Reference | The app's Tango3DR models of desk and wall: `desk_off` and `wall_off` (AI depth off), plus `desk_on` and `wall_on` (AI depth on) for information. |
| Tango3DR's voxel size | **4 cm**: the app's resolution setting defaults to 0.04 (`AbstractActivity.getResolution`). The models' vertices sit on a 4 cm lattice offset by half a voxel. Measured on y, which the export rotation leaves alone: 73-75 % of y values lie within 0.5 mm of odd multiples of 2 cm, and 1 % within 0.5 mm of multiples of 4 cm. The fork's 2 cm mesh has 41 % on the 2 cm lattice. |
| Replay | Per frame, as `Reconstruction::Undo` does: the `.pcl` points (COLOR_CAMERA frame, 4th value = ARCore confidence), the COLOR_CAMERA pose from `.mat`, the per-frame intrinsics from `.tms`, and the JPEG. The readers in `tools/engine_eval/src/dataset.h` mirror `common/data/dataset.cc`. App defaults: depth 0.01-7 m, space clearing on, distortion off. |
| Fork | CalculatedCausality/3DLiveScanner `196d44f`, `reconstruction/core.cc` through its Tango3DR C API, with the full 1080x1920 JPEG as RGB. Points are weighted by confidence (native), `min_num_vertices` 9. **`min_voxel_weight` 0.25** (default 1) chosen by the sweep below: the fork splats confidence × trilinear weights, so with a threshold of 1 many thinly observed voxels counted as empty. Resource limits are at the maxima its setters accept; no frame was rejected. Weight cap 16383 (its default, in splat units). The truncation band is set in voxels through `patches/cc_fork-band.patch`, because upstream fixes it at 3 voxels. |
| supereight2 | ethz-mrl/supereight2 `eb9260f` (v0.30.0) + srl_projection `386027a`. Single-resolution colour TSDF, block size 8. supereight2 integrates depth images, so the harness rebuilds ARCore's 160x90 depth image from the `.pcl` losslessly (per-frame grid fit; 866,981 points became 866,981 pixels with 0 collisions). **Confidence-weighted** through `patches/supereight2-weights.patch`: an optional per-pixel weight in `Measurements` and `weight += w` in the single-resolution TSDF update. Colour stays one count per update, because its weight is 8-bit. **Weight cap 255**: stock is 100. Above 255, the cap's conversion to the 8-bit colour weight is undefined behaviour. Each voxel gets at most one update per frame, so with 67-135 frames the cap never binds (1.5 cm / 4 voxels gave 97,460 triangles with cap 100 and with cap 255, unweighted). |
| Settings, quality | Equal truncation band: **3 voxels** at 2, 1.5 and 1 cm, and **6 cm** (4 voxels at 1.5 cm, 6 at 1 cm). Two reference rows: the fork with its default threshold 1, and stock (unweighted) supereight2. Multi-resolution supereight2 was dropped after the first run: no quality gain at these scene sizes, more memory. |
| Settings, live | 4, 3, 2 cm with a 3-voxel band, the weights, caps and fork threshold above, and supereight2 on a **fixed 64 m map** centred on the first camera (a live adapter cannot know the scene's extent). See [Live path](#live-path-vs-rebuild-after-the-scan). |
| Output frame | Meshes are written (PLY + OBJ, vertex colours) in the app's OBJ export frame: world rotated by -yaw about y, `rotation.txt`. Checked against the Tango3DR models: median point-to-model distance 2.0 cm (desk) and 2.2 cm (wall) with the rotation, 107 cm and 86 cm without. |
| Machine | Windows 11, i5-11400F (6 cores, up to 4.4 GHz), 32 GB RAM, MSVC 14.51 Release. Both engines run single-threaded: the fork is serial, and supereight2 is built without OpenMP (MSVC's OpenMP 2.0 rejects its `declare reduction`). Other processes shared the CPU. A repeat of the full live set ran 1.3-1.8× slower than the first pass for the same configurations. |

Measures (`tools/engine_eval/metrics.py`, `report.py`; inputs identical across engines):

- **Piece filter, for every mesh**: connected pieces with fewer than 9 vertices (welded at
  0.5 mm) are removed before anything else is measured. The fork and Tango3DR already do this
  themselves (`min_num_vertices` 9); supereight2 does not. The tables show triangles and pieces
  raw → kept.
- **Geometry**: `tools/mesh_stats.py` `geometry_stats`: pieces, the largest piece's share, the
  open-edge share and the area.
- **Agreement with Tango3DR**: the `tools/ml/compare_meshes.py` method. Columns: area shared within
  1 cm, area 1-5 cm away, new area more than 5 cm away, Tango3DR area missing (more than 5 cm
  away), and area-weighted distance percentiles to Tango3DR's surface.
- **Noise and holes on flat regions**: 6 planar regions per dataset, found once on the Tango3DR
  model. Noise = residual from a plane re-fitted to each mesh within ±5 cm: robust
  (1.4826 × MAD) / RMS. Holes = the share of the region's 1 cm cells with no surface. The
  region hulls include whatever is not flat inside them, so compare holes between engines only.
- **Edge**: the chest-top front edge of the desk (0.38 m). Bevel width = surface 30-60° from both
  faces within 8 cm of the edge, per metre. This is one short, cluttered edge, so weak evidence.

## Quality results

Exact values: [`docs/engine_comparison/results/main/`](engine_comparison/results/main/) (made with
`python tools/engine_eval/run_all.py --set main`; tables with
`python tools/engine_eval/report.py docs/engine_comparison/results/main`).

### Fork weight threshold sweep

`run_all.py --set sweep`, fork at a 3-voxel band, filtered meshes. Lower thresholds keep thinly
observed surface: Tango3DR area missing and holes fall. They also keep more doubtful surface:
new area and pieces rise. **0.25** is used from here on.

| fork, band 3 | threshold | desk: missing m² / new m² / pieces kept / open edges | wall: missing m² / new m² / pieces kept / largest piece / wall P2 holes |
|---|---:|---:|---:|
| 1.5 cm | 1 | 0.08 / 0.57 / 236 / 3.9 % | 1.38 / 3.96 / 466 / 94.2 % / 11.4 % |
| 1.5 cm | 0.5 | 0.04 / 0.87 / 299 / 4.1 % | 0.80 / 4.60 / 675 / 93.3 % / 11.1 % |
| 1.5 cm | 0.25 | 0.03 / 1.11 / 318 / 4.2 % | 0.38 / 5.06 / 802 / 92.1 % / 11.0 % |
| 1.5 cm | 0.1 | 0.02 / 1.39 / 337 / 4.2 % | 0.24 / 5.57 / 877 / 90.5 % / 11.0 % |
| 1 cm | 1 | 0.32 / 0.43 / 639 / 4.1 % | 2.65 / 3.02 / 2625 / 69.2 % / 32.7 % |
| 1 cm | 0.5 | 0.08 / 0.78 / 870 / 4.4 % | 1.33 / 4.82 / 3350 / 89.4 % / 21.9 % |
| 1 cm | 0.25 | 0.04 / 1.04 / 1033 / 4.6 % | 0.83 / 6.96 / 3193 / 89.6 % / 20.4 % |
| 1 cm | 0.1 | 0.03 / 1.29 / 1003 / 4.6 % | 0.43 / 7.64 / 3390 / 89.9 % / 20.2 % |

### Images

Same viewpoint per row: the scan's own camera pose for that frame, moved back. Top row: shaded
geometry; bottom row: colour (the app's Tango3DR model with its texture; the engines with
per-vertex colour). Panels: Tango3DR, then fork and supereight2 at 2 cm (band 3 voxels),
1.5 cm (band 4 = 6 cm) and 1 cm (band 6 = 6 cm). White = no surface; the scattered white dots are
sampling gaps of the software renderer (`tools/engine_eval/render.py`).

Desk (frame 30, 0.8 m back):
(The pictures show a private room and are not published.)

Wall, posters and keyboard (frame 45, 0.6 m back):
(The pictures show a private room and are not published.)

Wall, backpack and cap on door hooks (frame 105, 0.4 m back):
(The pictures show a private room and are not published.)

- Tango3DR (4 cm) is blocky.
- At equal settings the two engines give very similar shapes: the drawer fronts, backpack and cap
  are readable at every size.
- The fork's surfaces are slightly smoother and its colour blurrier (each sample's colour is
  splatted to 8 voxels).
- supereight2 leaves **white (uncoloured) patches** where the depth field of view (wider than
  the colour image) sees surfaces the colour image does not. An integration must mark those
  vertices uncoloured and fill them (texturing does).
- 1 cm meshes of both engines are grainier than 1.5 cm ones: ARCore's depth noise is about the
  voxel size.

### Tables

Flat regions: desk P1 = chest front (also the edge plane); P2, P3 = floor (two pieces 2.3 cm apart
in height); P4 = a vertical plane at right angles to the chest front, probably its side panel (the
cleanest region); P5, P6 = other vertical regions. Wall P1 = the largest wall region; P2, P3, P5,
P6 = other vertical regions (walls, door); P4 = the ceiling. Noise cells: robust / RMS, then
holes. Wall P6 shows 23-40 mm robust noise for every engine mesh against 9.9 mm for Tango3DR; not
inspected, most likely two nearby layers that Tango3DR's 4 cm triangles merge.

#### desk: geometry and agreement with Tango3DR

| mesh | triangles raw → kept | pieces raw → kept | largest piece | open edges | area m² | shared <1 cm m² | 1-5 cm m² | new >5 cm m² | Tango missing >5 cm m² | d50 mm | d90 mm |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| Tango3DR (app, 4 cm, AI off) | 10644 → 10644 | 1 → 1 | 100.0 % | 5.1 % | 6.08 | - | - | - | - | - | - |
| Tango3DR (app, 4 cm, AI on) | 12642 → 12642 | 4 → 4 | 93.2 % | 6.6 % | 7.16 | 4.86 | 1.09 | 1.21 | 0.27 | 4.8 | 126.1 |
| fork 2 cm, band 3 | 171691 → 171634 | 187 → 179 | 89.7 % | 4.0 % | 7.90 | 4.20 | 2.59 | 1.11 | 0.02 | 9.0 | 76.5 |
| se2 2 cm, band 3 | 48971 → 47829 | 422 → 110 | 92.5 % | 9.7 % | 6.59 | 4.10 | 1.91 | 0.58 | 0.12 | 6.7 | 43.6 |
| fork 1.5 cm, band 3 | 307820 → 307727 | 336 → 318 | 90.8 % | 4.2 % | 8.02 | 3.82 | 3.08 | 1.11 | 0.03 | 10.8 | 67.5 |
| se2 1.5 cm, band 3 | 93042 → 90578 | 893 → 272 | 90.9 % | 9.5 % | 6.97 | 3.77 | 2.47 | 0.72 | 0.12 | 8.7 | 51.4 |
| fork 1 cm, band 3 | 703832 → 702544 | 1178 → 1033 | 87.9 % | 4.6 % | 8.26 | 3.44 | 3.79 | 1.04 | 0.04 | 13.3 | 58.8 |
| se2 1 cm, band 3 | 237468 → 231169 | 2116 → 698 | 88.0 % | 9.2 % | 7.80 | 3.44 | 3.44 | 0.92 | 0.07 | 12.2 | 57.4 |
| fork 1.5 cm, band 4 (6 cm) | 315211 → 315051 | 261 → 240 | 89.6 % | 3.5 % | 8.16 | 4.45 | 2.60 | 1.12 | 0.01 | 8.6 | 72.1 |
| se2 1.5 cm, band 4 (6 cm) | 97171 → 95283 | 699 → 242 | 89.0 % | 8.1 % | 7.32 | 4.35 | 2.21 | 0.76 | 0.07 | 7.4 | 52.4 |
| fork 1 cm, band 6 (6 cm) | 757095 → 756301 | 778 → 708 | 88.8 % | 3.0 % | 8.75 | 4.73 | 2.91 | 1.11 | 0.02 | 8.7 | 63.4 |
| se2 1 cm, band 6 (6 cm) | 260483 → 256306 | 1273 → 441 | 89.4 % | 6.0 % | 8.71 | 4.76 | 2.83 | 1.12 | 0.03 | 8.6 | 68.8 |
| fork 1 cm, band 3, threshold 1 | 538634 → 537621 | 766 → 639 | 91.3 % | 4.1 % | 6.24 | 3.00 | 2.80 | 0.43 | 0.32 | 10.6 | 42.1 |
| se2 1.5 cm, band 4, unweighted (stock) | 97460 → 95511 | 707 → 241 | 88.2 % | 8.1 % | 7.34 | 4.41 | 2.15 | 0.77 | 0.07 | 7.1 | 52.9 |

#### desk: flat regions (found on the Tango3DR model): noise and holes

| mesh | P1 vert 0.72 m² | P2 hori 0.29 m² | P3 hori 0.36 m² | P4 vert 0.29 m² | P5 vert 0.25 m² | P6 vert 0.26 m² |
|---|---:|---:|---:|---:|---:|---:|
| Tango3DR (app, 4 cm, AI off) | 14.0 / 15.1 mm, 14.9 % | 8.9 / 13.4 mm, 28.7 % | 9.0 / 9.1 mm, 0.3 % | 5.8 / 7.3 mm, 0.0 % | 10.7 / 13.7 mm, 40.2 % | 18.0 / 17.0 mm, 3.5 % |
| Tango3DR (app, 4 cm, AI on) | 10.4 / 12.5 mm, 17.7 % | 8.4 / 13.0 mm, 29.0 % | 7.4 / 7.5 mm, 0.2 % | 5.9 / 7.5 mm, 0.0 % | 11.1 / 13.6 mm, 38.7 % | 19.5 / 17.6 mm, 0.3 % |
| fork 2 cm, band 3 | 15.2 / 15.9 mm, 24.1 % | 9.8 / 13.8 mm, 25.5 % | 7.9 / 12.0 mm, 0.0 % | 6.3 / 7.7 mm, 0.0 % | 11.4 / 15.3 mm, 37.5 % | 16.7 / 17.8 mm, 0.4 % |
| se2 2 cm, band 3 | 15.0 / 15.4 mm, 46.9 % | 9.4 / 13.7 mm, 25.7 % | 9.0 / 12.8 mm, 0.0 % | 6.0 / 7.5 mm, 0.0 % | 11.6 / 14.8 mm, 40.0 % | 17.8 / 18.8 mm, 0.7 % |
| fork 1.5 cm, band 3 | 15.6 / 16.9 mm, 28.4 % | 11.9 / 15.6 mm, 25.1 % | 9.8 / 13.5 mm, 2.4 % | 6.6 / 8.0 mm, 0.0 % | 11.8 / 16.1 mm, 37.2 % | 17.2 / 18.3 mm, 2.4 % |
| se2 1.5 cm, band 3 | 14.3 / 15.1 mm, 50.1 % | 10.6 / 14.5 mm, 25.0 % | 10.6 / 14.4 mm, 0.9 % | 6.0 / 7.8 mm, 0.0 % | 12.2 / 15.8 mm, 38.8 % | 17.7 / 18.9 mm, 1.5 % |
| fork 1 cm, band 3 | 14.7 / 17.2 mm, 34.8 % | 11.6 / 16.7 mm, 24.7 % | 12.0 / 16.5 mm, 5.0 % | 7.1 / 9.5 mm, 0.0 % | 13.7 / 18.2 mm, 37.5 % | 17.7 / 18.0 mm, 6.3 % |
| se2 1 cm, band 3 | 15.1 / 15.2 mm, 50.3 % | 11.4 / 15.7 mm, 24.3 % | 12.5 / 14.8 mm, 5.7 % | 6.7 / 9.2 mm, 0.0 % | 13.7 / 18.1 mm, 38.4 % | 17.5 / 18.3 mm, 5.7 % |
| fork 1.5 cm, band 4 (6 cm) | 16.1 / 16.9 mm, 20.6 % | 9.6 / 13.7 mm, 25.4 % | 8.7 / 13.2 mm, 0.0 % | 6.4 / 7.7 mm, 0.0 % | 11.7 / 15.3 mm, 37.3 % | 17.4 / 18.5 mm, 0.6 % |
| se2 1.5 cm, band 4 (6 cm) | 14.3 / 15.2 mm, 37.1 % | 9.7 / 13.7 mm, 25.4 % | 9.5 / 13.7 mm, 0.0 % | 5.8 / 7.5 mm, 0.0 % | 12.0 / 15.4 mm, 38.7 % | 18.2 / 19.2 mm, 0.5 % |
| fork 1 cm, band 6 (6 cm) | 16.5 / 18.3 mm, 17.7 % | 9.6 / 14.0 mm, 25.3 % | 9.2 / 14.1 mm, 0.0 % | 6.4 / 7.7 mm, 0.0 % | 11.8 / 15.2 mm, 37.4 % | 19.6 / 19.2 mm, 0.6 % |
| se2 1 cm, band 6 (6 cm) | 15.8 / 16.0 mm, 22.8 % | 9.6 / 13.7 mm, 25.3 % | 10.0 / 14.7 mm, 0.0 % | 5.8 / 7.4 mm, 0.0 % | 12.1 / 15.3 mm, 37.7 % | 18.5 / 19.3 mm, 0.4 % |
| fork 1 cm, band 3, threshold 1 | 12.8 / 15.5 mm, 58.0 % | 11.0 / 16.2 mm, 24.7 % | 10.3 / 13.7 mm, 5.1 % | 7.1 / 9.5 mm, 0.0 % | 12.9 / 17.6 mm, 38.9 % | 17.1 / 17.5 mm, 6.4 % |
| se2 1.5 cm, band 4, unweighted (stock) | 14.3 / 15.2 mm, 37.0 % | 9.7 / 13.7 mm, 25.7 % | 9.9 / 14.0 mm, 0.0 % | 5.5 / 7.5 mm, 0.0 % | 11.9 / 15.4 mm, 38.7 % | 17.9 / 19.1 mm, 0.2 % |

#### desk: chest-top front edge (0.38 m at y = -0.019 m)

| mesh | bevel width mm | corner distance mm |
|---|---:|---:|
| Tango3DR (app, 4 cm, AI off) | 46.5 | 32.0 |
| Tango3DR (app, 4 cm, AI on) | 47.4 | 29.4 |
| fork 2 cm, band 3 | 26.9 | 30.7 |
| se2 2 cm, band 3 | 40.8 | 24.5 |
| fork 1.5 cm, band 3 | 44.4 | 30.7 |
| se2 1.5 cm, band 3 | 35.5 | 26.0 |
| fork 1 cm, band 3 | 38.5 | 30.2 |
| se2 1 cm, band 3 | 31.1 | 26.6 |
| fork 1.5 cm, band 4 (6 cm) | 39.5 | 28.2 |
| se2 1.5 cm, band 4 (6 cm) | 38.9 | 23.6 |
| fork 1 cm, band 6 (6 cm) | 43.3 | 24.8 |
| se2 1 cm, band 6 (6 cm) | 49.8 | 23.5 |
| fork 1 cm, band 3, threshold 1 | 35.8 | 30.3 |
| se2 1.5 cm, band 4, unweighted (stock) | 40.9 | 23.5 |

#### wall: geometry and agreement with Tango3DR

| mesh | triangles raw → kept | pieces raw → kept | largest piece | open edges | area m² | shared <1 cm m² | 1-5 cm m² | new >5 cm m² | Tango missing >5 cm m² | d50 mm | d90 mm |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| Tango3DR (app, 4 cm, AI off) | 35783 → 35783 | 3 → 3 | 94.4 % | 5.0 % | 20.91 | - | - | - | - | - | - |
| Tango3DR (app, 4 cm, AI on) | 41419 → 41419 | 3 → 3 | 90.7 % | 5.4 % | 24.10 | 15.72 | 5.02 | 3.36 | 0.73 | 5.5 | 90.1 |
| fork 2 cm, band 3 | 582574 → 582252 | 471 → 430 | 89.9 % | 2.8 % | 27.19 | 14.92 | 8.69 | 3.57 | 0.17 | 8.3 | 61.6 |
| se2 2 cm, band 3 | 174231 → 171165 | 1086 → 281 | 88.8 % | 6.9 % | 24.10 | 14.16 | 7.53 | 2.41 | 0.64 | 7.5 | 50.0 |
| fork 1.5 cm, band 3 | 1152537 → 1151621 | 936 → 802 | 92.1 % | 2.8 % | 30.50 | 12.94 | 12.50 | 5.06 | 0.38 | 13.8 | 67.4 |
| se2 1.5 cm, band 3 | 368664 → 361068 | 2406 → 633 | 88.7 % | 6.2 % | 28.45 | 12.79 | 11.75 | 3.91 | 0.63 | 12.1 | 59.3 |
| fork 1 cm, band 3 | 3033010 → 3028441 | 3617 → 3193 | 89.6 % | 3.1 % | 36.11 | 11.65 | 17.50 | 6.96 | 0.83 | 19.7 | 66.7 |
| se2 1 cm, band 3 | 1025037 → 1001403 | 6343 → 1970 | 89.0 % | 5.7 % | 34.78 | 11.38 | 16.81 | 6.59 | 0.53 | 19.1 | 65.1 |
| fork 1.5 cm, band 4 (6 cm) | 1069902 → 1069266 | 816 → 723 | 90.2 % | 2.6 % | 28.12 | 15.07 | 9.21 | 3.84 | 0.25 | 8.6 | 62.9 |
| se2 1.5 cm, band 4 (6 cm) | 347149 → 341152 | 1868 → 468 | 87.3 % | 5.6 % | 26.74 | 14.98 | 8.79 | 2.97 | 0.47 | 8.1 | 53.6 |
| fork 1 cm, band 6 (6 cm) | 2756559 → 2752725 | 2832 → 2491 | 91.0 % | 2.1 % | 32.34 | 16.21 | 11.64 | 4.49 | 0.56 | 10.0 | 61.8 |
| se2 1 cm, band 6 (6 cm) | 916602 → 901517 | 3964 → 1080 | 86.5 % | 4.2 % | 31.12 | 16.13 | 10.86 | 4.12 | 0.30 | 9.4 | 60.0 |
| fork 1 cm, band 3, threshold 1 | 2112872 → 2108977 | 3137 → 2625 | 69.2 % | 3.7 % | 24.85 | 9.74 | 12.09 | 3.02 | 2.65 | 14.9 | 54.7 |
| se2 1.5 cm, band 4, unweighted (stock) | 345773 → 339442 | 1906 → 463 | 87.2 % | 5.6 % | 26.65 | 15.23 | 8.44 | 2.98 | 0.48 | 7.8 | 53.7 |

#### wall: flat regions (found on the Tango3DR model): noise and holes

| mesh | P1 vert 2.11 m² | P2 vert 1.29 m² | P3 vert 0.73 m² | P4 hori 0.96 m² | P5 vert 0.47 m² | P6 vert 0.27 m² |
|---|---:|---:|---:|---:|---:|---:|
| Tango3DR (app, 4 cm, AI off) | 10.4 / 12.7 mm, 2.9 % | 17.1 / 17.6 mm, 1.8 % | 12.4 / 12.1 mm, 0.0 % | 14.1 / 12.8 mm, 8.9 % | 9.5 / 11.4 mm, 11.3 % | 9.9 / 11.7 mm, 4.5 % |
| Tango3DR (app, 4 cm, AI on) | 9.8 / 11.7 mm, 2.4 % | 15.6 / 17.4 mm, 4.0 % | 13.6 / 13.0 mm, 0.0 % | 13.9 / 14.2 mm, 7.8 % | 14.2 / 17.6 mm, 17.9 % | 7.8 / 11.3 mm, 6.9 % |
| fork 2 cm, band 3 | 12.4 / 15.4 mm, 1.7 % | 18.2 / 19.6 mm, 8.4 % | 9.0 / 9.1 mm, 2.6 % | 14.6 / 14.3 mm, 8.3 % | 17.2 / 16.3 mm, 11.1 % | 36.1 / 29.0 mm, 8.2 % |
| se2 2 cm, band 3 | 13.3 / 15.5 mm, 2.2 % | 18.6 / 20.1 mm, 7.2 % | 8.4 / 8.8 mm, 1.2 % | 13.7 / 13.2 mm, 9.7 % | 17.6 / 16.7 mm, 11.4 % | 36.7 / 29.0 mm, 10.4 % |
| fork 1.5 cm, band 3 | 13.5 / 17.1 mm, 3.5 % | 22.1 / 20.7 mm, 11.0 % | 12.0 / 12.4 mm, 6.5 % | 14.9 / 15.2 mm, 8.0 % | 16.0 / 16.7 mm, 7.3 % | 35.3 / 28.8 mm, 13.0 % |
| se2 1.5 cm, band 3 | 14.9 / 17.6 mm, 3.0 % | 24.0 / 21.8 mm, 9.2 % | 11.6 / 11.3 mm, 3.2 % | 14.2 / 14.6 mm, 9.3 % | 15.9 / 16.9 mm, 7.9 % | 26.7 / 27.4 mm, 28.2 % |
| fork 1 cm, band 3 | 19.3 / 20.3 mm, 4.7 % | 22.2 / 20.2 mm, 20.4 % | 13.4 / 14.8 mm, 9.7 % | 16.0 / 17.1 mm, 8.1 % | 17.9 / 18.2 mm, 5.1 % | 34.0 / 28.5 mm, 19.0 % |
| se2 1 cm, band 3 | 20.7 / 20.4 mm, 4.1 % | 25.0 / 21.2 mm, 16.2 % | 13.4 / 13.1 mm, 11.3 % | 15.0 / 16.1 mm, 8.8 % | 19.9 / 18.9 mm, 5.2 % | 40.4 / 31.0 mm, 20.0 % |
| fork 1.5 cm, band 4 (6 cm) | 12.6 / 15.9 mm, 1.6 % | 18.6 / 19.8 mm, 8.1 % | 9.3 / 9.5 mm, 2.2 % | 14.6 / 14.4 mm, 8.2 % | 17.2 / 16.3 mm, 11.0 % | 35.5 / 28.5 mm, 6.7 % |
| se2 1.5 cm, band 4 (6 cm) | 13.7 / 16.1 mm, 2.0 % | 19.0 / 20.9 mm, 5.4 % | 8.7 / 9.1 mm, 1.0 % | 13.7 / 13.7 mm, 9.6 % | 17.2 / 16.7 mm, 11.2 % | 23.8 / 26.0 mm, 28.4 % |
| fork 1 cm, band 6 (6 cm) | 12.9 / 16.3 mm, 1.6 % | 20.3 / 20.7 mm, 5.9 % | 9.8 / 10.9 mm, 1.7 % | 14.8 / 15.1 mm, 8.4 % | 16.8 / 16.2 mm, 10.3 % | 33.9 / 28.3 mm, 7.3 % |
| se2 1 cm, band 6 (6 cm) | 13.7 / 16.4 mm, 1.8 % | 20.1 / 21.7 mm, 4.5 % | 8.9 / 10.3 mm, 0.8 % | 14.2 / 14.6 mm, 8.7 % | 16.8 / 16.4 mm, 10.9 % | 35.5 / 28.8 mm, 9.5 % |
| fork 1 cm, band 3, threshold 1 | 19.0 / 20.1 mm, 4.8 % | 16.3 / 16.4 mm, 32.7 % | 12.9 / 12.7 mm, 9.9 % | 15.6 / 16.6 mm, 8.5 % | 18.3 / 16.7 mm, 13.0 % | 36.5 / 29.6 mm, 24.1 % |
| se2 1.5 cm, band 4, unweighted (stock) | 13.1 / 15.7 mm, 1.9 % | 19.2 / 21.0 mm, 5.4 % | 9.0 / 8.9 mm, 1.2 % | 13.7 / 13.5 mm, 9.7 % | 17.1 / 16.7 mm, 11.3 % | 23.1 / 25.3 mm, 28.4 % |

#### runs (PC, single thread, whole replay; time is information only here)

| dataset | config | frames fused | triangles | fuse s | mesh s | engine MB | process peak MB |
|---|---|---:|---:|---:|---:|---:|---:|
| desk | fork 2 cm, band 3 | 67/67 | 171691 | 8.5 | 0.06 | 27 | 42 |
| desk | se2 2 cm, band 3 | 67/67 | 48971 | 0.6 | 0.05 | 6 | 23 |
| desk | fork 1.5 cm, band 3 | 67/67 | 307820 | 11.3 | 0.14 | 45 | 64 |
| desk | se2 1.5 cm, band 3 | 67/67 | 93042 | 1.0 | 0.11 | 11 | 37 |
| desk | fork 1 cm, band 3 | 67/67 | 703832 | 11.9 | 0.25 | 98 | 136 |
| desk | se2 1 cm, band 3 | 67/67 | 237468 | 1.7 | 0.26 | 27 | 76 |
| desk | fork 1.5 cm, band 4 (6 cm) | 67/67 | 315211 | 9.8 | 0.10 | 48 | 66 |
| desk | se2 1.5 cm, band 4 (6 cm) | 67/67 | 97171 | 1.0 | 0.11 | 12 | 37 |
| desk | fork 1 cm, band 6 (6 cm) | 67/67 | 757095 | 13.8 | 0.31 | 106 | 142 |
| desk | se2 1 cm, band 6 (6 cm) | 67/67 | 260483 | 2.3 | 0.38 | 31 | 76 |
| desk | fork 1 cm, band 3, threshold 1 | 67/67 | 538634 | 12.3 | 0.20 | 98 | 130 |
| desk | se2 1.5 cm, band 4, unweighted (stock) | 67/67 | 97460 | 0.9 | 0.10 | 12 | 37 |
| wall | fork 2 cm, band 3 | 135/135 | 582574 | 13.6 | 0.20 | 57 | 104 |
| wall | se2 2 cm, band 3 | 135/135 | 174231 | 0.9 | 0.18 | 17 | 64 |
| wall | fork 1.5 cm, band 3 | 135/135 | 1152537 | 13.1 | 0.39 | 100 | 182 |
| wall | se2 1.5 cm, band 3 | 135/135 | 368664 | 1.3 | 0.33 | 32 | 92 |
| wall | fork 1 cm, band 3 | 135/135 | 3033010 | 15.3 | 1.09 | 231 | 457 |
| wall | se2 1 cm, band 3 | 135/135 | 1025037 | 2.5 | 0.95 | 77 | 276 |
| wall | fork 1.5 cm, band 4 (6 cm) | 135/135 | 1069902 | 14.6 | 0.38 | 104 | 185 |
| wall | se2 1.5 cm, band 4 (6 cm) | 135/135 | 347149 | 1.7 | 0.34 | 34 | 117 |
| wall | fork 1 cm, band 6 (6 cm) | 135/135 | 2756559 | 20.6 | 1.04 | 260 | 481 |
| wall | se2 1 cm, band 6 (6 cm) | 135/135 | 916602 | 3.4 | 0.98 | 92 | 255 |
| wall | fork 1 cm, band 3, threshold 1 | 135/135 | 2112872 | 15.8 | 0.85 | 231 | 391 |
| wall | se2 1.5 cm, band 4, unweighted (stock) | 135/135 | 345773 | 1.6 | 0.37 | 34 | 116 |

### Reading the quality results

- **About a tie.** At the same band and resolution, the two engines are within a few tenths of
  a square metre of each other on Tango3DR surface missing:
  - wall, band 3 at 2 / 1.5 / 1 cm: fork 0.17 / 0.38 / 0.83 m², supereight2 0.64 / 0.63 /
    0.53 m²;
  - wall, band 6 cm at 1.5 / 1 cm: fork 0.25 / 0.56, supereight2 0.47 / 0.30;
  - desk: 0.01-0.12 m² everywhere.
- **Noise** on the cleanest regions is within a millimetre or two between engines and of
  Tango3DR (6 cm band):
  - desk P4: fork 6.4, supereight2 5.8, Tango3DR 5.8 mm;
  - wall P3: fork 9.3-9.8, supereight2 8.7-8.9, Tango3DR 12.4 mm;
  - wall P1: fork 12.6-12.9, supereight2 13.7, Tango3DR 10.4 mm.

  A 3-voxel band at 1 cm is noisier for both (wall P1 19.3 / 20.7 mm).
- **Closed surfaces**: the fork has fewer open edges (2.1-4.6 % vs 4.2-9.7 %). After the filter,
  supereight2 has fewer pieces (e.g. wall 1 cm / 6 cm band: 1,080 vs 2,491).
- **Extra surface**: the fork adds more area that Tango3DR does not have. Wall new area, 6 cm
  band: 3.84 / 4.49 m² vs 2.97 / 4.12 m². Desk area 8.2-8.8 m² vs 7.3-8.7 m². That is partly real
  surface Tango3DR dropped, partly fringe.
- **Weights**: confidence weighting changed supereight2 little on these scans (1.5 cm / 6 cm band:
  wall missing 0.47 vs 0.48 m² unweighted). Neither the cap nor the weighting is what separates
  the engines.
- **Edge**: the fork 2 cm keeps the chest edge sharpest (26.9 mm bevel). At 1-1.5 cm both engines
  are in the 31-50 mm range, non-monotonic: weak evidence.
- **What the quality test cannot decide**: whether 1 cm or 1.5 cm looks better on the phone.
  That's for the replay bench.

## Live path vs rebuild after the scan

Live, each fused frame must be integrated and the changed part of the preview mesh re-extracted
within the frame job. After the scan, speed doesn't matter.

**Budget (measured on the phone, from logs):**
- S20 FE room capture (`scans/20261208_0343_capture/logcat_A_check.txt`, 790 `3DScanJob`
  frames): frame job p50 33 / p90 58 ms; **Tango3DR stage (update + extraction) p50 27 / p90
  49 ms** at 4 cm.
- Earlier step-4/5 logs: Tango3DR p50 19-40 ms. The app fuses about 6.8 frames/s, and its preview
  runs at about 30 fps on the GL thread.
- A replacement must fit Tango3DR's share, **about 40-50 ms at p90**, without starving ARCore
  and the renderer.

**Measured on the PC** (`python tools/engine_eval/run_live.py`; `docs/engine_comparison/results/live/`,
per-frame CSVs included). Single thread, ms per fused frame. "live" = integration + extraction.
- Fork extraction = `extractMeshSegment` of every segment the update reports (the Tango3DR mesh
  struct).
- supereight2 extraction = `marching_cube_kernel` on the reported blocks plus seam neighbours,
  then welding, vertex normals and colours into the same kind of indexed mesh. The "band" rows
  re-mesh only the blocks the truncation band of this frame's points passes through.
- supereight2 runs on a fixed 64 m map, confidence-weighted, band 3 voxels.
- "far4" caps depth and the frustum at 4 m. "x2" replays the room twice in the same place.
- The "first / last quarter" column shows growth as the map fills.

| dataset | config | frames | triangles | integrate p50 / p90 | extract p50 / p90 | live p50 / p90 / max | live p90 first / last quarter | map blocks | max blocks/frame |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| desk | fork_4cm | 67 | 43383 | 130.0 / 172.2 | 6.0 / 8.8 | 137.6 / 182.3 / 197.4 | - | - | - |
| desk | fork_2cm | 67 | 171691 | 147.9 / 215.2 | 16.4 / 28.1 | 166.7 / 235.8 / 297.0 | - | - | - |
| desk | fork_2cm_noclear | 67 | 277329 | 47.2 / 60.9 | 23.0 / 35.8 | 72.1 / 89.7 / 131.3 | - | - | - |
| desk | se2_4cm | 67 | 10382 | 4.6 / 6.0 | 10.3 / 14.0 | 14.9 / 20.0 / 22.9 | 16.0 / 21.0 | 196 | 171 |
| desk | se2_3cm | 67 | 19587 | 5.9 / 7.5 | 17.0 / 23.1 | 23.5 / 30.2 / 36.3 | 23.1 / 33.2 | 346 | 291 |
| desk | se2_2cm | 67 | 48622 | 9.6 / 14.5 | 39.1 / 55.7 | 50.8 / 67.0 / 107.4 | 88.8 / 68.6 | 780 | 639 |
| desk | se2_4cm_band | 67 | 10382 | 4.7 / 5.9 | 7.7 / 10.3 | 12.6 / 15.8 / 17.9 | 11.8 / 16.7 | 196 | 171 |
| desk | se2_3cm_band | 67 | 19587 | 6.3 / 8.1 | 12.3 / 20.3 | 19.0 / 28.9 / 34.7 | 25.2 / 31.0 | 346 | 291 |
| desk | se2_2cm_band | 67 | 48622 | 10.1 / 14.3 | 25.2 / 35.0 | 37.4 / 48.3 / 55.3 | 40.4 / 52.6 | 780 | 639 |
| desk | se2_4cm_far4 | 67 | 10382 | 4.6 / 5.7 | 9.7 / 13.5 | 14.7 / 19.0 / 31.5 | 26.4 / 17.8 | 196 | 171 |
| desk | se2_3cm_far4 | 67 | 19587 | 6.5 / 7.9 | 17.8 / 28.4 | 24.3 / 36.1 / 40.8 | 19.3 / 38.9 | 346 | 291 |
| wall | fork_4cm | 135 | 128851 | 120.7 / 196.7 | 6.4 / 14.0 | 127.2 / 206.9 / 289.2 | - | - | - |
| wall | fork_2cm | 135 | 582574 | 164.0 / 235.9 | 18.2 / 37.0 | 186.7 / 272.9 / 432.7 | - | - | - |
| wall | fork_2cm_noclear | 135 | 681039 | 61.6 / 90.4 | 24.4 / 49.5 | 87.1 / 128.8 / 221.1 | - | - | - |
| wall | se2_4cm | 135 | 34394 | 4.8 / 7.5 | 9.6 / 20.0 | 13.7 / 28.6 / 47.2 | 13.7 / 36.5 | 539 | 148 |
| wall | se2_3cm | 135 | 66473 | 6.2 / 10.4 | 15.9 / 39.7 | 22.1 / 50.0 / 84.3 | 21.7 / 64.7 | 946 | 247 |
| wall | se2_2cm | 135 | 174957 | 10.5 / 16.4 | 41.6 / 76.5 | 51.7 / 93.4 / 169.3 | 42.2 / 93.4 | 2193 | 522 |
| wall | se2_4cm_band | 135 | 34394 | 4.5 / 6.7 | 7.5 / 16.5 | 12.2 / 23.0 / 41.1 | 17.4 / 26.3 | 539 | 148 |
| wall | se2_3cm_band | 135 | 66473 | 5.8 / 10.8 | 12.1 / 28.7 | 17.3 / 37.4 / 76.9 | 20.5 / 46.0 | 946 | 247 |
| wall | se2_2cm_band | 135 | 174957 | 10.2 / 16.0 | 31.6 / 62.7 | 42.2 / 78.3 / 120.1 | 26.3 / 82.7 | 2193 | 522 |
| wall | se2_4cm_far4 | 135 | 34394 | 5.3 / 8.2 | 11.3 / 21.1 | 17.1 / 28.1 / 38.9 | 21.2 / 30.7 | 539 | 148 |
| wall | se2_3cm_far4 | 135 | 66472 | 6.1 / 9.8 | 17.0 / 34.3 | 24.4 / 45.4 / 88.5 | 29.9 / 50.9 | 946 | 247 |
| room | fork_4cm | 281 | 148931 | 204.6 / 308.0 | 17.0 / 28.3 | 222.5 / 333.5 / 461.8 | - | - | - |
| room | fork_2cm | 281 | 714440 | 270.6 / 422.5 | 43.1 / 84.3 | 320.4 / 512.9 / 1531.4 | - | - | - |
| room | fork_2cm_noclear | 281 | 1051398 | 73.6 / 141.8 | 72.2 / 143.0 | 151.3 / 284.1 / 441.6 | - | - | - |
| room | se2_4cm | 281 | 43380 | 8.1 / 12.0 | 33.4 / 53.7 | 42.8 / 66.8 / 197.9 | 35.7 / 79.5 | 598 | 336 |
| room | se2_3cm | 281 | 86202 | 12.5 / 22.4 | 64.0 / 102.3 | 79.6 / 117.7 / 202.5 | 62.6 / 124.7 | 1122 | 592 |
| room | se2_2cm | 281 | 238050 | 23.4 / 37.3 | 133.7 / 208.9 | 159.5 / 241.2 / 467.8 | 129.6 / 240.9 | 2755 | 1397 |
| room | se2_4cm_band | 281 | 43380 | 7.9 / 11.3 | 20.6 / 30.9 | 29.2 / 41.7 / 62.7 | 30.3 / 44.4 | 598 | 336 |
| room | se2_3cm_band | 281 | 86202 | 12.8 / 19.5 | 38.4 / 61.6 | 51.6 / 79.7 / 171.5 | 47.7 / 79.6 | 1122 | 592 |
| room | se2_2cm_band | 281 | 238050 | 22.8 / 36.2 | 77.4 / 122.0 | 100.3 / 152.2 / 227.6 | 98.3 / 186.8 | 2755 | 1397 |
| room | se2_4cm_far4 | 281 | 43380 | 8.5 / 13.4 | 34.8 / 50.6 | 45.2 / 63.2 / 133.9 | 36.7 / 68.2 | 598 | 336 |
| room | se2_3cm_far4 | 281 | 86202 | 10.2 / 21.9 | 50.2 / 99.9 | 61.4 / 120.8 / 337.1 | 49.5 / 85.6 | 1122 | 592 |
| room | se2_4cm_x2 | 562 | 43471 | 8.3 / 13.1 | 39.5 / 61.2 | 49.0 / 74.8 / 131.2 | 63.8 / 54.2 | 598 | 355 |
| room | se2_3cm_x2 | 562 | 86336 | 12.4 / 20.0 | 68.6 / 110.9 | 81.9 / 130.1 / 224.4 | 79.6 / 123.6 | 1122 | 656 |

**What the live numbers show (measured):**

- **The fork's integration is too slow**, before any extraction:
  - with space clearing (the app's default), median 120-148 ms on desk and wall and 205-271 ms
    on the room;
  - without clearing, 47-74 ms median (p90 61-142).

  The fork walks every ray from the camera and is serial by design.
- **supereight2's integration is cheap**: 4 cm median 4.6-8.1 ms (p90 6.0-12.0), 2 cm 9.6-23.4 ms.
  The fork does the same work at a 12-28× higher cost.
- **supereight2's extraction is the expensive part** and grows with the map, because
  `integrateDepth` reports every allocated block in the frustum (an upstream TODO):
  - room 4 cm live p90 rises from 36 to 80 ms between the first and last quarter of the scan;
  - re-meshing only the band blocks cuts room 4 cm live p90 from 67 to 42 ms, and 3 cm from 118
    to 80 ms;
  - welding plus normals are about 14 % of extraction (room 4 cm: 1.4 of 9.5 s);
  - capping the frustum at 4 m gave no consistent gain (indoors few points are beyond 4 m);
  - a second pass over a finished map (x2) stays at the full-map cost (4 cm p90 75 ms over both
    passes).
- Spread: the first live pass, which had no band rows, was 1.3-1.8× faster for the same
  configurations (e.g. room supereight2 4 cm p50 24.4 vs 42.8 ms). The PC was shared with other
  processes. The comparisons within one pass hold; absolute values carry this spread.

**Estimated for the phone** (2-3× CPU factor + 25 % throttling = 2.5-3.75× PC p90):

| | PC p90 (room) | phone p90 estimate | budget ~40-50 ms |
|---|---:|---:|---|
| supereight2 4 cm, integration only | 11.3-12.0 | 28-45 | fits |
| supereight2 4 cm, live, band-only extraction | 41.7 | 104-156 | does not fit on the frame job |
| supereight2 3 cm, live, band-only extraction | 79.7 | 199-299 | does not fit |
| supereight2 4 cm, live, band-only extraction, desk / wall (small scenes) | 15.8 / 23.0 | 40-59 / 58-86 | borderline / does not fit |
| fork 4 cm, live (clearing on) | 333.5 | 834-1251 | does not fit |
| fork 2 cm, live (clearing off) | 284.1 | 710-1065 | does not fit |

**Verdict for the live tier:**

- No candidate fits as measured with extraction on the frame job.
- supereight2's integration fits at 4 cm.
- Its extraction must be made cheaper and moved off the frame job, which Tango3DR's closed binary
  evidently does efficiently:
  1. Track changed blocks in the updater: a block whose zero crossing moved, not every block in
     the frustum.
  2. Run extraction on its own worker, so the preview may trail by a frame.
  3. Use OpenMP for integration and meshing, **pinned to 2 threads** so ARCore and the renderer
     keep their cores.
  4. Mesh each block with shared vertex indices instead of a hash weld.
- **The live tier is 4 cm (Tango3DR's level) until the phone measures it**; 3 cm only if the
  phone shows room to spare.
- The fork cannot be the live engine at any setting.

**After the scan (measured, PC single thread):**

| rebuild (wall, 135 frames) | fuse s | mesh s |
|---|---:|---:|
| supereight2 1.5 cm / 6 cm band | 1.7 | 0.34 |
| supereight2 1 cm / 6 cm band | 3.4 | 0.98 |

Estimated about 5-17 s on the phone, next to the AI rebuild's 24-44 s. The fork needs 15.0 / 21.6 s
on the PC for the same (fuse + mesh), about 37-81 s on the phone: also acceptable after the scan, since its
quality ties.

## Android feasibility (PC-side check)

`tools/engine_eval/android/build_android.ps1`: NDK r28c (28.2.13676358), arm64-v8a, android-26,
`c++_shared`, C++17, `-Wl,-z,max-page-size=16384`.

| | fork core | supereight2 |
|---|---|---|
| Builds for arm64 | Yes, unchanged (`core.cc` alone, the app's GLM 0.9). | Yes, with `patches/supereight2-portability.patch`. Two of its four fixes matter on Android: `image.hpp` needs `<algorithm>` for libc++, and `BoundedVector` must reserve its 8 in-place slots (otherwise it relies on the standard library's growth factor). |
| Size (code, arm64) | 72 KB (114 KB stripped .so) | ≈122 KB of supereight2 + srl_projection + Eigen code for the probe's paths. The probe .so is 6.2 MB stripped because it links OpenCV, which the app already has. |
| Needed libraries | liblog, libc++_shared, libm, libdl, libc | as fork, plus **libomp.so** (1.2 MB, in the NDK) and libz. **OpenCV** (core, imgproc, imgcodecs) is used only for YAML config (`cv::FileStorage`) and image/slice I/O, and is already in the app; it could be stubbed out in about a day. **TBB** is optional in supereight2 (`SE_TBB`: a parallel sort of block keys only; not found in this build). It was linked only because the app's static OpenCV 4.5.1 needs it. |
| 16 KB pages | LOAD segments aligned to 0x4000 | LOAD segments aligned to 0x4000 |
| OpenMP | none (serial) | `-fopenmp=libomp` builds; also builds without it. In the app, pin it with `omp_set_num_threads(2)` (or `OMP_NUM_THREADS`) on the reconstruction worker. |
| Incremental meshing | **Built in**: the update returns changed 16³ segments (plus a halo), and `extractMeshSegment` meshes one, the API the app already uses. | **Possible, to be built**: `integrateDepth(..., &updated_octants)` returns every allocated block in the frustum. `marching_cube_kernel(octree, blocks)` meshes a list. Needed: changed-block tracking in the updater, block→segment mapping, seams (see the live verdict). |
| Growing scenes | **Disk paging** (opt-in): a resident budget, an unlinked file, checksummed reload. Verified: byte-identical mesh with 64 MB resident instead of 231 MB (wall 1 cm, band 3, threshold 1). | **RAM only**: no eviction or save/load. Room at 2 cm: 2,755 blocks; wall at 1 cm: 77-92 MB of blocks. Long scans need paging or a size limit. Extraction cost also grows with the blocks in view, see the live path. |
| Confidence weight per point | **Native** (also for colour). | **With `patches/supereight2-weights.patch`** (single-resolution, depth only; 4 files, about 40 lines), used in all runs above. |
| Mesh output | indexed mesh per segment, normals, colours | triangle soup with per-vertex colour; welding and normals needed (included in the live timing) |

Not checked here: running on a phone, real arm64 speed and OpenMP scaling, and the 16 KB runtime
check.

### Texturing

Neither core textures; both give per-vertex colour. The fork's Apache-2.0 texturer
(`texturing.cc`: the Tango3DR texturing API; `dataset_texturing.cc`: streaming, disk-backed)
works on any mesh plus the dataset frames:
- one best view per triangle, with depth-buffer occlusion;
- atlas pages, with a 64 MiB budget;
- no blending between views.

It is the starting point for the texturing task whichever core is chosen.

## Licence check

| source | licence | notes |
|---|---|---|
| supereight2 `src/`, `include/` | BSD-3-Clause (123 files) | Smart Robotics Lab (Imperial College London, TU Munich) and contributors; SPDX headers |
| supereight2 tracker, preprocessor, perfstats | MIT (13 files) | from SLAMBench/KFusion (2014 University of Edinburgh, Imperial College, University of Manchester) |
| `include/se/external/tinycolormap.hpp` | MIT (Yuki Koyama) | image colouring utilities only |
| `third_party/srl_projection` | BSD-3-Clause | ETH Zurich ASL, Smart Robotics Lab |
| **Eigen 3.4** (header-only, needed by supereight2) | **MPL-2.0** | weak, file-level copyleft: modified Eigen files must stay available under MPL-2.0; using it unmodified in an Apache-2.0 APK only needs the notice |
| **Boost.Pool** (header-only) | **BSL-1.0** | permissive |
| libomp (LLVM OpenMP runtime, NDK) | Apache-2.0 with LLVM exception | permissive |
| OpenCV 4.5.1, TBB | Apache-2.0 | already bundled by the app |
| supereight2 googletest, test data (CC-BY-3.0), doc images (CC-BY-4.0) | | tests and docs only, not shipped |
| fork `reconstruction/` | Apache-2.0 ("3DLiveScanner contributors", 2026) | 9 files with SPDX headers; `paging.h`, `paging_store.h` covered by the repository's `LICENSE` |
| `tango_3d_reconstruction_api.h` | Apache-2.0 (Google) | the header the app already ships |

- Everything can ship inside Parallax's Apache-2.0 APK: nothing is non-commercial, and there is
  no strong copyleft.
- The only copyleft is Eigen's MPL-2.0, at file level: keep Eigen unmodified, or publish the
  modified Eigen files.
- Add the BSD-3, MIT, MPL-2.0 and BSL-1.0 notices to `NOTICE.txt` and the in-app licences.

## Recommendation

**Build on supereight2's single-resolution colour TSDF, in two tiers**, wrapped in the
Tango3DR-shaped C API the app already calls:

| tier | what | setting | status |
|---|---|---|---|
| live preview | every fused frame while scanning | **4 cm**, 3-voxel band, confidence weights; extraction on its own worker, changed blocks only; OpenMP pinned to 2 threads | integration measured: 4.6-8.1 ms p50 on the PC (est. 28-45 ms p90 on the phone). Extraction as built here does **not** fit; the listed changes are needed. **The phone must measure it** before 3 cm is considered. |
| final model | after the scan, from the saved dataset (as Undo and the AI rebuild do) | **1.5 cm, 4-voxel (6 cm) band**; 1 cm / 6 voxels as the "best" option | quality measured (tie with the fork, both clearly above Tango3DR's 4 cm); time measured 1.7-3.4 s on the PC for 135 frames (est. 5-17 s on the phone) |

**Why supereight2 (measured unless marked):**

- **Live speed decides; quality does not.** At equal settings the quality ties. Integration is
  12-28× cheaper than the fork's at the same voxel size, with OpenMP-parallel loops. The fork
  needs 120-271 ms median per frame with space clearing, which the live tier cannot afford
  (estimated 2.5-3.75× that on the phone).
- **One engine for both tiers.** One adapter, one set of patches, and a preview that is a coarser
  version of the final model. The fork could serve the post-scan tier (its quality ties), but
  then the app would carry two engines and still need supereight2 live.
- supereight2 is maintained by research groups (v0.30.0, July 2026). The fork's core is one
  project's experiment, marked "not accepted for live scan quality" by its authors.

**What to reuse from the fork:**

1. The adapter layer of `core.cc`: config keys and getters, `Mesh` / `PointCloud` /
   `GridIndexArray` ownership, transaction semantics, and dirty segments with a halo. This keeps
   `scanner/` and `common/` almost unchanged.
2. Its paging design (`paging_store.h`), ported to supereight2's blocks, or a simpler "evict far
   blocks to disk".
3. `texturing.cc` / `dataset_texturing.cc` for the texturing task.

**Order:**

1. Adapter + **post-scan rebuild** first, with Tango3DR kept live. Compare final models on the
   phone replay bench.
2. Then the **live tier**: measure the NDK build of this harness on the phone; build
   changed-block tracking and asynchronous extraction; switch the preview when it meets the
   budget.

Each stage can ship on its own.

### Estimated effort (one developer, about 4-5 weeks)

| work | days |
|---|---:|
| Tango3DR-API adapter over supereight2 (point clouds → depth image as this harness, segment extraction, colour, config) | 4-5 |
| Weights patch (single-res depth weights, as `patches/supereight2-weights.patch`) into the app build | 1 |
| Live extraction: changed-block tracking in the updater, block→segment mapping, seams, own worker | 4-6 |
| Memory: block eviction / paging with a budget, or a scan-size guard first | 3-5 |
| Android build (into lib3dscanner, libomp pinned to 2 threads, the 2 Android-relevant patches, optional OpenCV stub) | 1-2 |
| Phone replay bench: timing of both tiers on the S20 FE, tune voxel size and band, compare with Tango3DR | 3-4 |
| Uncoloured vertices, normals, edge cases (empty frames, far points, clearing) | 1-2 |

### Risks

- **The live tier is unproven on the phone.** The budget judgement rests on an estimated phone
  factor and a shared PC. If 4 cm with asynchronous, changed-block extraction still misses the
  budget, the fallback is to keep Tango3DR live and ship only the post-scan rebuild.
- **Memory on long scans** until paging exists, and extraction cost that grows with the map in
  view.
- **Carrying patches** to supereight2 (weights, changed blocks, portability). Keep them small and
  offer them upstream.
- **Only 2 quality scenes, indoors, one phone**, and the edge measure rests on one short edge.
- **No phone validation in this step.** The fork's authors found their core passed host tests
  but failed real moving scans; the replay bench is the gate.

## Reproduce

See [tools/engine_eval/README.md](../tools/engine_eval/README.md):

```powershell
powershell -ExecutionPolicy Bypass -File tools\engine_eval\fetch_deps.ps1   # sources + patches, idempotent
# vcpkg install with Visual Studio's vcpkg.exe (README), then:
powershell -ExecutionPolicy Bypass -File tools\engine_eval\build.ps1
python tools\engine_eval\run_all.py --set sweep
python tools\engine_eval\run_all.py --set main
python tools\engine_eval\run_live.py
python tools\engine_eval\report.py tools\engine_eval\out\main
powershell -ExecutionPolicy Bypass -File tools\engine_eval\android\build_android.ps1
```

Downloaded:
- Source only, pinned commits, into git-ignored `tools/engine_eval/deps/`: supereight2 18 MB,
  the fork 567 MB (mostly APK artifacts in its history), the vcpkg ports tree 64 MB.
- vcpkg built Eigen 3.4.1, Boost.Pool 1.92, OpenCV 4.14.0 (core/imgproc/imgcodecs, jpeg, png),
  libjpeg-turbo, libpng and zlib from source (286 MB installed).
- vcpkg also fetched its standard helper tools from their official releases: CMake 4.4.5, 7-Zip,
  PowerShell 7.6.10, MSYS2 and NASM (419 MB).
