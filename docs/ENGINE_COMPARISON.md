# Reconstruction engine comparison: replacing Tango3DR

Date: 2026-12-08. Base: `main` = `042443c`. Harness: [`tools/engine_eval/`](../tools/engine_eval/README.md).
This step only decides; nothing is integrated into the app.

## Summary

Both open candidates were replayed with the same 2 saved scans (the frames, poses and ARCore
points that Tango3DR fused on the phone) and compared with the app's Tango3DR models of those
scans.

- **Tango3DR ran at 4 cm voxels in these scans** (the app's default resolution setting, 0.04),
  not 2 cm: its vertices sit on a 4 cm lattice (see Setup).
- **At 2 cm voxels both engines already beat Tango3DR's output:**
  - 5-15 times more triangles and visibly finer shapes (see the images);
  - flat-surface noise at Tango3DR's level: from 3.8 mm better to 2.5 mm worse on the cleanest
    regions;
  - almost all of Tango3DR's surface kept: 0.03-0.74 m² of it missing.

  At 2 cm the fork gives the most closed meshes (2.5-3.8 % open edges) and the sharpest edge in
  this test.
- **Smaller voxels separate the two.** ARCore's depth samples are 1 cm apart at 1.2 m, and the
  fork's ray splatting only fills voxels near each sample's ray, so as voxels shrink it **misses
  more surface**:
  - Tango3DR's wall surface missing: 0.74, then 1.34, then 2.47 m² (at 2, 1.5 and 1 cm);
  - at 1 cm the wall breaks into 3,099 pieces, the largest only 69 %.

  supereight2's projective update has no such gaps. With the truncation band kept at about 6 cm
  (4 voxels at 1.5 cm, 6 at 1 cm), it misses 0.46, then 0.33, then 0.23 m², at the 2 cm noise
  level. A wider band rounds edges, the usual TSDF trade-off.
- **Live scanning speed** (integration plus incremental mesh extraction per frame; PC, single
  thread):
  - The **fork can't keep up live** with the app's space clearing on: 96-147 ms median per frame
    even at 4 cm, so an estimated 190-440 ms on the phone, where Tango3DR takes 19-40 ms.
  - **supereight2 can**: 8-12 ms median at 4 cm, 13-19 ms at 3 cm, 27-33 ms at 2 cm. That is an
    estimated 16-100 ms single-threaded on the phone, and its loops are OpenMP-parallel.
  - See [Live path vs rebuild after the scan](#live-path-vs-rebuild-after-the-scan).
- **Recommendation: one engine, two tiers: supereight2 for both.**
  - Live: 3 cm (or 2 cm once OpenMP timing is confirmed on the phone).
  - After the scan: a high-quality rebuild from the saved dataset at 1-1.5 cm with a ~6 cm band,
    the way Undo and the AI rebuild already re-fuse datasets. Settings are tuned on the phone
    bench.
  - Both tiers sit behind a Tango3DR-shaped adapter.

  Reuse from the fork:
  - the Tango3DR C-API adapter layer;
  - its paging design;
  - its texturing code, for the later texturing task.

  Estimated effort: **3 to 4 weeks**. It can land in two stages: the post-scan rebuild first,
  with Tango3DR kept live meanwhile, then the live tier. Main risks: memory (supereight2 has no
  paging) and four small patches to carry (confidence weights, the changed-block list, two
  portability fixes).
- **The fork is not a fallback for the live path.** At best it could serve as a 2 cm post-scan
  rebuild, where supereight2 is also better below 2 cm. Details in
  [Recommendation](#recommendation).

## Setup

| | |
|---|---|
| Datasets (PC copies in the git-ignored `tools/engine_eval/testdata/`) | `scans/20261206_step5/20261206_175835.dataset`: "desk", a chest of drawers on a floor, 67 frames, 866,981 ARCore points. `scans/20261206_step5/wall_20261206_1846.dataset`: "wall", posters, a door with a backpack and a cap on hooks, 135 frames, 1,560,528 points. These are the only `*.dataset` folders under `scans/`. `20261206_merged45/check5_dataset_ai_off` was made from a dataset that stayed on the phone (its logcat names `20261206_184630.dataset`; neither PC dataset aligns with that model), so it was not used. |
| Reference | The app's Tango3DR models of the same datasets: `desk_off` and `wall_off` (AI depth off), plus `desk_on` and `wall_on` (AI depth on) for information. |
| Tango3DR's voxel size | **4 cm** in these models: the app's resolution setting defaults to 0.04 (`AbstractActivity.getResolution`), and the models' vertices sit on a 4 cm lattice offset by half a voxel. Measured on y, which the export rotation leaves alone: 73-75 % of y values lie within 0.5 mm of odd multiples of 2 cm, and 1 % within 0.5 mm of multiples of 4 cm. The fork's 2 cm mesh, for comparison, has 41 % on the 2 cm lattice. Its triangles have a median edge of 4.1 cm. |
| Replay | Per frame, as `Reconstruction::Undo` does: the `.pcl` points (COLOR_CAMERA frame, 4th value = ARCore confidence), the COLOR_CAMERA pose from `.mat`, the per-frame intrinsics from `.tms`, and the JPEG. The readers in `tools/engine_eval/src/dataset.h` mirror `common/data/dataset.cc`. Frames without `.mat` or `.pcl` are skipped, as in Undo (none were missing). The app's defaults are used: depth 0.01-7 m, space clearing on, `min_num_vertices` 9, distortion off. |
| Fork core | CalculatedCausality/3DLiveScanner `196d44f` (2026-10-11), `reconstruction/core.cc` through its Tango3DR C API. `updateFromPointCloud` gets the full 1080x1920 JPEG as RGB (the app gives Tango3DR a 360x640 NV21 copy) and the points with their confidence as weight. Fork-only limits are set to the maxima its setters accept (`max_chunks` 4096, `max_update_chunks` 1024, `max_update_work` 64M); no frame was rejected. The mesh is all segments' `extractMeshSegment` results, welded at seams. |
| supereight2 | ethz-mrl/supereight2 `eb9260f` (v0.30.0) with srl_projection `386027a`, TSDF + colour, single- and multi-resolution, block size 8. supereight2 integrates depth **images**. The `.pcl` points are ARCore's 160x90 depth samples, so the harness rebuilds that image losslessly: it fits the sample grid per frame (14.45 x 12.0 colour pixels; 866,981 points became 866,981 depth pixels with 0 collisions). The rebuilt image has the colour camera's pose; the colour is the full JPEG with the per-frame intrinsics. Truncation is 3 voxels (= the fork's fixed 3h), plus runs with the band kept at 6 cm at the smaller voxel sizes; `max_weight` 100. |
| Settings | Voxels of 2, 1.5 and 1 cm for both engines; supereight2 also with a 4-voxel band at 1.5 cm and a 6-voxel band at 1 cm (the same 6 cm band as 3 voxels at 2 cm), and multi-resolution at 2 cm and 1 cm finest. |
| Output frame | Meshes are written (PLY + OBJ, vertex colours) in the app's OBJ export frame: world rotated by -yaw about y, `rotation.txt`, as `common/exporter/exporter.cc` does. Checked against the Tango3DR models: median point-to-model distance 2.0 cm (desk) and 2.2 cm (wall) with the rotation, 107 cm and 86 cm without. |
| Machine | Windows 11, 12 threads, 32 GB RAM, MSVC 14.51 Release. Both engines run single-threaded here: the fork is serial, and supereight2 is built without OpenMP (MSVC's OpenMP 2.0 rejects its `declare reduction`). |

Measures (`tools/engine_eval/metrics.py`, `report.py`; all inputs identical across engines, so
the differences come from the engines):

- **Geometry**: `tools/mesh_stats.py` `geometry_stats` with a 0.5 mm weld: triangles, pieces
  (connected components), the largest piece's share, the open-edge share and the area.
- **Agreement with Tango3DR**: the `tools/ml/compare_meshes.py` method (40,000 samples/m²).
  Columns: area shared within 1 cm, area 1-5 cm away, new area more than 5 cm away, Tango3DR area
  missing (more than 5 cm away), and area-weighted distance percentiles of each face to the
  Tango3DR surface. With identical input, the distances measure meshing and resolution
  differences, not pose differences.
- **Noise and holes on flat regions**: 6 planar regions per dataset, found once on the Tango3DR
  model: normal-guided RANSAC, 2 cm inliers, the largest 4 cm-connected piece, its convex hull
  shrunk by 5 cm. Every mesh is measured in the same regions. Noise = residual distance from a
  plane re-fitted to that mesh's surface within ±5 cm: the robust value (1.4826 × median absolute
  deviation) / the RMS. Holes = the share of the region's 1 cm cells with no surface within
  ±5 cm (90,000 samples/m², so a 1 cm cell without a sample is a real gap). The hulls include
  whatever is not flat inside them (an open drawer, things on the floor), so compare holes
  between engines, not as absolute numbers.
- **Detail at an edge**: the chest-top front edge of the desk scene, 0.38 m long, where the
  level top (y = -0.019 m, fitted with the normal along gravity) meets the chest front.
  Bevel width = surface whose normal is 30-60° from both faces within 8 cm of the edge line, per
  metre of edge (0 = perfectly sharp). Corner distance = median distance from the ideal corner
  line to the surface; it includes the top's real overhang, so compare it between meshes only.
- **Memory**: the process's peak private bytes, plus the engine's own volume (fork: peak resident
  chunks × 96 KB; supereight2: blocks × block size, not counting octree nodes).
- **Time**: for the whole replay it is information only (the rebuild after the scan may be
  slow). The live path (per-frame integration plus incremental extraction) is measured
  separately and does decide; see [Live path vs rebuild after the scan](#live-path-vs-rebuild-after-the-scan).
  A repeat of the same run varied by up to 40 % on this machine.

## Results

Exact values: [`docs/engine_comparison/results/`](engine_comparison/results/) (run and metric
JSON, made with `python tools/engine_eval/run_all.py` and
`python tools/engine_eval/report.py docs/engine_comparison/results`).

### Images

Each image shows the same viewpoint (the scan's own camera pose for that frame, moved back) for
every mesh. Top row: shaded geometry; bottom row: colour (the app's Tango3DR model with its
texture; the engines with their per-vertex colour). Panels: Tango3DR, fork at 2 / 1.5 / 1 cm,
then supereight2 ("se2") single-resolution at 2 cm (band 3 voxels), 1.5 cm (band 4 voxels, "b4")
and 1 cm (band 6 voxels, "b6"): the same 6 cm band at every size. White = no surface. The
scattered white dots are sampling gaps of the software renderer (`tools/engine_eval/render.py`).

Desk (frame 30, 0.8 m back):
![desk](engine_comparison/desk_overview.png)

Wall, posters and keyboard (frame 45, 0.6 m back):
![wall posters](engine_comparison/wall_posters.png)

Wall, backpack and cap on door hooks (thin objects; frame 105, 0.4 m back):
![wall thin objects](engine_comparison/wall_thin.png)

What the images show:

- Tango3DR is blocky: its 4 cm triangles flatten the drawer fronts, the backpack and the cap.
- **fork 2 cm** is the cleanest-looking geometry: smooth, closed surfaces, and the drawer
  outlines, backpack and cap are readable. Its colour is the blurriest: each sample's colour is
  splatted to 8 voxels.
- **supereight2 2 cm** shows similar shapes with a slightly rougher surface and more ragged
  borders.
- **Below 2 cm** the fork shows holes and loose fragments, growing from 1.5 to 1 cm: for example
  above the door, and between the backpack and the wall. supereight2 with the 6 cm band stays
  closed at 1.5 and 1 cm and keeps the backpack and cap shapes. It is
  grainier than at 2 cm: ARCore's depth noise is about the voxel size.
- supereight2 leaves **white (uncoloured) patches** where the depth field of view (wider than the
  colour image: colour pixels -103 to 1184 across) sees surfaces the colour image does not.
  Those voxels have no colour, and the harness writes them white. An integration must mark
  vertices as uncoloured and fill them later (texturing does).
- Colour from vertex colours is much softer than Tango3DR's texture at any setting. Sharp
  colour needs texturing (a later task, see [Texturing](#texturing)).

### Desk

#### Geometry and agreement with Tango3DR

| mesh | triangles | pieces | largest piece | open edges | area m² | shared <1 cm m² | 1-5 cm m² | new >5 cm m² | Tango missing >5 cm m² | d50 mm | d90 mm |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| Tango3DR (app, AI off) | 10644 | 1 | 100.0 % | 5.1 % | 6.08 | - | - | - | - | - | - |
| Tango3DR (app, AI on) | 12642 | 4 | 93.2 % | 6.6 % | 7.16 | 4.86 | 1.09 | 1.21 | 0.27 | 4.8 | 126.1 |
| fork 2 cm | 152481 | 130 | 93.8 % | 3.8 % | 6.98 | 4.07 | 2.31 | 0.60 | 0.03 | 7.8 | 43.4 |
| fork 1.5 cm | 263049 | 265 | 93.3 % | 4.0 % | 6.81 | 3.63 | 2.61 | 0.57 | 0.07 | 9.0 | 44.3 |
| fork 1 cm | 538634 | 752 | 91.2 % | 4.2 % | 6.24 | 3.00 | 2.80 | 0.43 | 0.28 | 10.6 | 42.1 |
| se2 single 2 cm | 48942 | 412 | 90.3 % | 11.0 % | 6.67 | 4.19 | 1.86 | 0.62 | 0.06 | 6.5 | 46.1 |
| se2 single 1.5 cm | 93016 | 887 | 88.2 % | 10.8 % | 7.07 | 3.84 | 2.47 | 0.76 | 0.06 | 8.6 | 53.4 |
| se2 single 1.5 cm, trunc 4 | 97460 | 695 | 86.6 % | 8.9 % | 7.41 | 4.43 | 2.18 | 0.80 | 0.04 | 7.2 | 54.2 |
| se2 single 1 cm | 235279 | 2102 | 84.7 % | 10.2 % | 7.81 | 3.46 | 3.41 | 0.94 | 0.05 | 12.2 | 58.5 |
| se2 single 1 cm, trunc 6 | 262092 | 1264 | 87.8 % | 6.4 % | 8.79 | 4.85 | 2.78 | 1.16 | 0.02 | 8.4 | 70.0 |
| se2 multi 2 cm | 48545 | 405 | 91.0 % | 10.9 % | 6.62 | 4.19 | 1.86 | 0.57 | 0.06 | 6.5 | 43.2 |
| se2 multi 1 cm | 206049 | 1915 | 85.0 % | 10.0 % | 7.30 | 3.47 | 3.15 | 0.67 | 0.05 | 10.9 | 47.4 |

#### Flat regions: noise (robust / RMS) and holes

Regions:
- P1 = the chest front (vertical, 0.72 m²; the same plane as the edge below).
- P2 and P3 = floor (horizontal, two pieces 2.3 cm apart in height: the floor is not one plane in
  Tango3DR's model either).
- P4 = a vertical plane at right angles to the chest front, probably its side panel (0.29 m²;
  the cleanest flat region).
- P5 and P6 = other vertical regions around the chest.

| mesh | P1 vert 0.72 m² | P2 hori 0.29 m² | P3 hori 0.36 m² | P4 vert 0.29 m² | P5 vert 0.25 m² | P6 vert 0.26 m² |
|---|---:|---:|---:|---:|---:|---:|
| Tango3DR (app, AI off) | 14.0 / 15.1 mm, 14.9 % | 8.9 / 13.4 mm, 28.7 % | 9.0 / 9.1 mm, 0.3 % | 5.8 / 7.3 mm, 0.0 % | 10.7 / 13.7 mm, 40.2 % | 18.0 / 17.0 mm, 3.5 % |
| Tango3DR (app, AI on) | 10.4 / 12.5 mm, 17.7 % | 8.4 / 13.0 mm, 29.0 % | 7.4 / 7.5 mm, 0.2 % | 5.9 / 7.5 mm, 0.0 % | 11.1 / 13.6 mm, 38.7 % | 19.5 / 17.6 mm, 0.3 % |
| fork 2 cm | 15.3 / 15.3 mm, 30.6 % | 9.6 / 13.7 mm, 25.5 % | 8.0 / 12.2 mm, 0.0 % | 6.2 / 7.5 mm, 0.0 % | 11.5 / 15.3 mm, 37.9 % | 16.8 / 18.0 mm, 0.4 % |
| fork 1.5 cm | 14.2 / 15.5 mm, 40.4 % | 11.7 / 15.3 mm, 25.0 % | 9.4 / 12.9 mm, 2.4 % | 6.5 / 7.8 mm, 0.0 % | 11.6 / 16.0 mm, 38.3 % | 17.1 / 18.3 mm, 2.3 % |
| fork 1 cm | 12.7 / 15.6 mm, 57.8 % | 11.1 / 16.2 mm, 24.8 % | 10.3 / 13.7 mm, 5.1 % | 7.0 / 9.4 mm, 0.0 % | 12.8 / 17.4 mm, 38.9 % | 17.1 / 17.5 mm, 6.3 % |
| se2 single 2 cm | 14.8 / 15.3 mm, 44.7 % | 9.8 / 13.9 mm, 26.0 % | 9.5 / 13.2 mm, 0.1 % | 5.7 / 7.3 mm, 0.0 % | 11.8 / 15.0 mm, 40.0 % | 18.0 / 18.8 mm, 0.4 % |
| se2 single 1.5 cm | 14.1 / 15.0 mm, 46.9 % | 10.6 / 14.5 mm, 25.2 % | 11.2 / 14.8 mm, 1.7 % | 5.7 / 7.5 mm, 0.0 % | 12.1 / 16.6 mm, 39.0 % | 17.4 / 18.7 mm, 1.3 % |
| se2 single 1.5 cm, trunc 4 | 14.4 / 15.2 mm, 34.3 % | 9.7 / 13.8 mm, 25.7 % | 10.0 / 14.1 mm, 0.0 % | 5.5 / 7.4 mm, 0.0 % | 12.0 / 15.4 mm, 38.7 % | 18.1 / 19.2 mm, 0.3 % |
| se2 single 1 cm | 15.1 / 15.2 mm, 46.5 % | 11.5 / 16.0 mm, 24.4 % | 12.8 / 14.9 mm, 6.2 % | 6.3 / 9.1 mm, 0.0 % | 13.7 / 18.1 mm, 38.0 % | 17.3 / 18.1 mm, 5.8 % |
| se2 single 1 cm, trunc 6 | 15.7 / 15.9 mm, 21.8 % | 9.7 / 13.7 mm, 25.6 % | 10.9 / 15.5 mm, 0.0 % | 5.7 / 7.4 mm, 0.0 % | 12.0 / 15.3 mm, 37.8 % | 18.4 / 19.1 mm, 0.2 % |
| se2 multi 2 cm | 14.8 / 15.3 mm, 44.7 % | 9.8 / 13.9 mm, 26.1 % | 9.6 / 13.3 mm, 0.1 % | 5.7 / 7.4 mm, 0.0 % | 11.8 / 15.0 mm, 40.1 % | 17.9 / 18.8 mm, 0.3 % |
| se2 multi 1 cm | 15.1 / 15.2 mm, 46.9 % | 11.4 / 15.9 mm, 24.6 % | 11.8 / 14.4 mm, 7.4 % | 6.4 / 9.1 mm, 0.0 % | 13.7 / 18.1 mm, 37.9 % | 17.3 / 18.1 mm, 2.2 % |

#### Chest-top front edge (0.38 m at y = -0.019 m)

| mesh | bevel width mm | corner distance mm |
|---|---:|---:|
| Tango3DR (app, AI off) | 46.5 | 32.0 |
| Tango3DR (app, AI on) | 47.4 | 29.4 |
| fork 2 cm | 25.8 | 30.7 |
| fork 1.5 cm | 40.4 | 31.3 |
| fork 1 cm | 36.0 | 29.9 |
| se2 single 2 cm | 40.2 | 24.3 |
| se2 single 1.5 cm | 45.2 | 25.7 |
| se2 single 1.5 cm, trunc 4 | 39.3 | 23.4 |
| se2 single 1 cm | 34.3 | 26.5 |
| se2 single 1 cm, trunc 6 | 50.8 | 23.4 |
| se2 multi 2 cm | 39.9 | 24.6 |
| se2 multi 1 cm | 32.5 | 26.5 |

### Wall

#### Geometry and agreement with Tango3DR

| mesh | triangles | pieces | largest piece | open edges | area m² | shared <1 cm m² | 1-5 cm m² | new >5 cm m² | Tango missing >5 cm m² | d50 mm | d90 mm |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| Tango3DR (app, AI off) | 35783 | 3 | 94.4 % | 5.0 % | 20.91 | - | - | - | - | - | - |
| Tango3DR (app, AI on) | 41419 | 3 | 90.7 % | 5.4 % | 24.10 | 15.72 | 5.02 | 3.36 | 0.73 | 5.5 | 90.1 |
| fork 2 cm | 527454 | 301 | 94.3 % | 2.5 % | 24.47 | 14.06 | 7.70 | 2.72 | 0.74 | 7.5 | 53.7 |
| fork 1.5 cm | 1029737 | 533 | 94.2 % | 2.5 % | 27.09 | 11.92 | 11.21 | 3.96 | 1.34 | 13.0 | 61.2 |
| fork 1 cm | 2112872 | 3099 | 69.1 % | 3.8 % | 24.86 | 9.74 | 12.10 | 3.02 | 2.47 | 14.9 | 54.7 |
| se2 single 2 cm | 173461 | 1101 | 87.3 % | 7.8 % | 24.20 | 14.47 | 7.27 | 2.46 | 0.46 | 7.1 | 50.5 |
| se2 single 1.5 cm | 365793 | 2435 | 87.2 % | 7.0 % | 28.49 | 13.01 | 11.55 | 3.93 | 0.41 | 11.8 | 59.6 |
| se2 single 1.5 cm, trunc 4 | 345773 | 1887 | 85.7 % | 6.3 % | 26.85 | 15.29 | 8.52 | 3.04 | 0.33 | 7.8 | 54.2 |
| se2 single 1 cm | 1003672 | 6181 | 87.1 % | 6.3 % | 34.40 | 11.30 | 16.58 | 6.53 | 0.42 | 19.1 | 65.0 |
| se2 single 1 cm, trunc 6 | 914916 | 3981 | 84.9 % | 4.6 % | 31.28 | 16.48 | 10.65 | 4.14 | 0.23 | 9.0 | 60.1 |
| se2 multi 2 cm | 173258 | 1094 | 87.4 % | 7.8 % | 24.18 | 14.47 | 7.26 | 2.45 | 0.46 | 7.1 | 50.4 |
| se2 multi 1 cm | 752583 | 5168 | 88.8 % | 6.6 % | 30.09 | 10.32 | 14.05 | 5.72 | 0.58 | 19.1 | 66.2 |

#### Flat regions: noise (robust / RMS) and holes

Regions:
- P1 = the largest wall region (vertical, 2.11 m²).
- P2, P3, P5 and P6 = other vertical regions (walls, door).
- P4 = the ceiling (horizontal, 0.96 m², at y = +0.88 m).

| mesh | P1 vert 2.11 m² | P2 vert 1.29 m² | P3 vert 0.73 m² | P4 hori 0.96 m² | P5 vert 0.47 m² | P6 vert 0.27 m² |
|---|---:|---:|---:|---:|---:|---:|
| Tango3DR (app, AI off) | 10.4 / 12.7 mm, 2.9 % | 17.1 / 17.6 mm, 1.8 % | 12.4 / 12.1 mm, 0.0 % | 14.1 / 12.8 mm, 8.9 % | 9.5 / 11.4 mm, 11.3 % | 9.9 / 11.7 mm, 4.5 % |
| Tango3DR (app, AI on) | 9.8 / 11.7 mm, 2.4 % | 15.6 / 17.4 mm, 4.0 % | 13.6 / 13.0 mm, 0.0 % | 13.9 / 14.2 mm, 7.8 % | 14.2 / 17.6 mm, 17.9 % | 7.8 / 11.3 mm, 6.9 % |
| fork 2 cm | 12.4 / 15.4 mm, 1.8 % | 18.1 / 19.5 mm, 8.4 % | 9.1 / 9.2 mm, 2.6 % | 14.5 / 14.2 mm, 8.5 % | 17.0 / 16.0 mm, 11.2 % | 36.0 / 28.8 mm, 8.2 % |
| fork 1.5 cm | 13.5 / 17.0 mm, 3.6 % | 22.1 / 20.7 mm, 11.5 % | 12.0 / 12.2 mm, 6.5 % | 14.7 / 14.8 mm, 8.4 % | 15.9 / 16.6 mm, 7.3 % | 36.6 / 29.2 mm, 15.5 % |
| fork 1 cm | 19.0 / 20.0 mm, 4.8 % | 16.4 / 16.4 mm, 32.6 % | 12.8 / 12.7 mm, 9.7 % | 15.7 / 16.6 mm, 8.5 % | 18.3 / 16.7 mm, 12.9 % | 36.5 / 29.6 mm, 24.1 % |
| se2 single 2 cm | 12.9 / 15.1 mm, 2.0 % | 18.7 / 20.1 mm, 7.1 % | 8.6 / 8.7 mm, 1.3 % | 13.6 / 13.0 mm, 9.7 % | 17.6 / 16.6 mm, 11.4 % | 36.6 / 28.9 mm, 10.5 % |
| se2 single 1.5 cm | 14.6 / 17.7 mm, 2.3 % | 23.9 / 21.8 mm, 9.2 % | 11.7 / 11.0 mm, 3.5 % | 14.0 / 14.3 mm, 9.7 % | 16.0 / 17.1 mm, 8.4 % | 27.8 / 27.5 mm, 28.0 % |
| se2 single 1.5 cm, trunc 4 | 13.1 / 15.7 mm, 1.9 % | 19.1 / 21.0 mm, 5.4 % | 9.0 / 8.9 mm, 1.2 % | 13.8 / 13.5 mm, 9.7 % | 17.3 / 16.7 mm, 11.4 % | 22.9 / 25.2 mm, 27.9 % |
| se2 single 1 cm | 20.3 / 20.2 mm, 5.4 % | 25.0 / 21.2 mm, 16.1 % | 13.4 / 12.7 mm, 11.8 % | 14.7 / 15.9 mm, 9.1 % | 20.0 / 19.1 mm, 5.5 % | 40.2 / 30.8 mm, 20.0 % |
| se2 single 1 cm, trunc 6 | 13.2 / 16.1 mm, 1.7 % | 20.2 / 21.8 mm, 4.6 % | 9.3 / 10.1 mm, 0.8 % | 14.2 / 14.4 mm, 8.6 % | 16.9 / 16.5 mm, 11.1 % | 35.6 / 28.6 mm, 9.3 % |
| se2 multi 2 cm | 13.0 / 15.2 mm, 2.1 % | 18.7 / 20.2 mm, 7.1 % | 8.7 / 8.8 mm, 1.2 % | 13.7 / 13.1 mm, 9.7 % | 17.4 / 16.6 mm, 11.4 % | 36.3 / 28.7 mm, 10.6 % |
| se2 multi 1 cm | 20.3 / 20.2 mm, 5.3 % | 20.7 / 19.0 mm, 25.9 % | 13.4 / 12.9 mm, 11.8 % | 14.7 / 15.9 mm, 9.1 % | 19.7 / 18.5 mm, 9.9 % | 40.4 / 30.8 mm, 20.3 % |

On wall P6 every engine mesh shows 25-31 mm RMS, against 11.7 mm for Tango3DR. This was not
inspected; most likely the region holds two nearby layers (something in front of the wall) that
Tango3DR's 4 cm triangles merge.

### Memory and whole-replay time (PC; the live path is measured separately)

| dataset | config | frames fused | triangles | fuse s | mesh s | engine MB | process peak MB |
|---|---|---:|---:|---:|---:|---:|---:|
| desk | fork 2 cm | 67/67 | 152481 | 8.1 | 0.05 | 27 | 42 |
| desk | fork 1.5 cm | 67/67 | 263049 | 9.1 | 0.10 | 45 | 61 |
| desk | fork 1 cm | 67/67 | 538634 | 11.2 | 0.23 | 98 | 130 |
| desk | se2 single 2 cm | 67/67 | 48942 | 0.6 | 0.05 | 6 | 23 |
| desk | se2 single 1.5 cm | 67/67 | 93016 | 0.9 | 0.10 | 11 | 36 |
| desk | se2 single 1.5 cm, trunc 4 | 67/67 | 97460 | 1.0 | 0.10 | 12 | 37 |
| desk | se2 single 1 cm | 67/67 | 235279 | 1.8 | 0.32 | 27 | 76 |
| desk | se2 single 1 cm, trunc 6 | 67/67 | 262092 | 2.2 | 0.34 | 31 | 76 |
| desk | se2 multi 2 cm | 67/67 | 48545 | 0.8 | 0.09 | 14 | 33 |
| desk | se2 multi 1 cm | 67/67 | 206049 | 2.4 | 0.40 | 61 | 108 |
| wall | fork 2 cm | 135/135 | 527454 | 16.9 | 0.28 | 57 | 104 |
| wall | fork 1.5 cm | 135/135 | 1029737 | 17.5 | 0.69 | 100 | 182 |
| wall | fork 1 cm | 135/135 | 2112872 | 22.0 | 1.16 | 231 | 391 |
| wall | se2 single 2 cm | 135/135 | 173461 | 1.0 | 0.17 | 17 | 64 |
| wall | se2 single 1.5 cm | 135/135 | 365793 | 1.9 | 0.78 | 32 | 91 |
| wall | se2 single 1.5 cm, trunc 4 | 135/135 | 345773 | 2.5 | 0.46 | 34 | 116 |
| wall | se2 single 1 cm | 135/135 | 1003672 | 2.9 | 1.04 | 77 | 275 |
| wall | se2 single 1 cm, trunc 6 | 135/135 | 914916 | 3.7 | 1.11 | 92 | 255 |
| wall | se2 multi 2 cm | 135/135 | 173258 | 1.3 | 0.31 | 39 | 105 |
| wall | se2 multi 1 cm | 135/135 | 752583 | 3.6 | 1.37 | 177 | 397 |

The process peak includes the decoded 1080x1920 JPEG, OpenCV and the harness's own mesh copy for
writing (about 120 bytes per triangle).

Fork paging, wall at 1 cm (`--paging`, 64 MB resident budget): the engine's resident volume was
64 MB instead of 231 MB, the process peak 251 MB instead of 390 MB, with 2,874 chunk reads and
2,883 writes. The mesh was byte-identical to the RAM-only run (2,112,872 triangles).
(`wall_fork_1cm_paged.json`; that repeat ran on a busier PC, fuse 30.1 s.)

### Reading the results

- **Same input, small engine differences at 2 cm.**
  - Both engines put the surface where Tango3DR does: median 6.5-7.8 mm away, against 4 cm
    triangles.
  - Both keep almost all of Tango3DR's surface: missing 0.03-0.06 m² on the desk, 0.46-0.74 m²
    of 20.9 on the wall.
  - Both add 0.6 m² (desk) and 2.5-2.7 m² (wall) of surface that Tango3DR does not have:
    Tango3DR removes small pieces and merges surfaces with its coarser triangles.
- **Noise.**
  - On the cleanest regions, 2 cm noise is at Tango3DR's level: desk P4 5.7-6.2 mm vs 5.8;
    wall P3 8.6-9.1 vs 12.4; wall P1 12.4-12.9 vs 10.4.
  - With the band at 3 voxels it grows as voxels shrink. At 1 cm: 6.3-7.0, 12.8-13.4 and
    19.0-20.3 mm. ARCore's depth noise is of the order of a centimetre.
  - supereight2 with the band kept at about 6 cm stays at the 2 cm level:
    1.5 cm / 4 voxels: 5.5, 9.0 and 13.1 mm; 1 cm / 6 voxels: 5.7, 9.3 and 13.2 mm.
- **Holes and pieces.**
  - The fork gives the most closed meshes at 2 and 1.5 cm: 2.5-4.0 % open edges (Tango3DR
    5.0-5.1 %) and a largest piece of 93-94 %.
  - supereight2 has more open edges (6.3-11.0 %; 4.6 % at 1 cm / 6 voxels) and more small
    pieces, mostly fringes at the scan's borders and in the parts seen by only a few frames.
  - **The fork loses surface as voxels shrink.** Wall: Tango3DR surface missing 0.74 / 1.34 /
    2.47 m² at 2 / 1.5 / 1 cm; holes in wall P2 8.4 / 11.5 / 32.6 %; at 1 cm 3,099 pieces with
    a largest piece of 69.1 %.
  - The cause: the fork splats each sample only into the 8 voxels around each step along its
    ray. ARCore's samples are one centimetre apart at 1.2 m (`range / 122` for its 160x90 depth
    image), so with small voxels, neighbouring rays leave unobserved voxels between them.
  - supereight2 updates every voxel of the blocks around the measured surface from the depth
    pixel that voxel projects to, so it has no such gaps. Wall surface missing: 0.46, 0.33 and
    0.23 m² with the 6 cm band at 2, 1.5 and 1 cm. Desk: 0.02-0.06 m² in every supereight2 run.
- **Edge** (one 0.38 m edge with things on the chest top, so weak evidence: the values are not
  monotonic in voxel size for either engine).
  - fork 2 cm keeps the chest-top edge sharpest: 25.8 mm bevel, against 46.5 mm for Tango3DR and
    40.2 mm for supereight2 2 cm.
  - At 1-1.5 cm both engines are in the 32-45 mm range.
  - A wider band rounds edges (supereight2 1 cm with a 6-voxel band: 50.8 mm), the usual TSDF
    trade-off between noise and sharpness.
- **Multi-resolution** (supereight2) gave no quality gain here.
  - At 2 cm it equals single-resolution (the scans are within 2-3 m, so the finest scale is
    almost always used).
  - At 1 cm it trims 0.5 m² (desk) and 4.3 m² (wall) of mostly noisy area, but uses more memory
    (18,760 vs 8,224 bytes per block; wall 177 vs 77 MB) and is slower.
  - It pays off only for scans much larger than these.
- **AI depth** (Tango3DR on vs off, for reference) adds 1.1 m² (desk) and 3.2 m² (wall) of
  surface with similar noise. Both candidates must keep AI points but weight them lower, see
  [Confidence and AI weights](#confidence-and-ai-weights).

## Live path vs rebuild after the scan

Speed matters while scanning and not after it. Live, each fused frame must be integrated and the
changed parts of the preview mesh re-extracted fast enough to keep the app's rate. After the scan,
a slower, finer rebuild from the saved dataset is fine.

**Today's live budget** (phone logs of steps 4+5):
- The app fuses about 6.8 depth frames/s.
- The whole frame job takes 24-46 ms median (`3DScanJob` lines in `scans/20261206_merged45/logcat_*.txt`).
- Tango3DR's update is 19-40 ms median of that (p90 27-53 ms), at 4 cm voxels.
- To keep 6.8 frames/s, a new engine must stay well under about 140 ms per frame on the phone,
  and near Tango3DR's 20-40 ms to keep the preview as responsive as today.

**Measured on the PC** (`python tools/engine_eval/run_live.py`; `--incremental 1`; single thread
for both engines; per fused frame; `docs/engine_comparison/results/live/`). "live" = integration
plus extraction.
- Fork: every segment `updateFromPointCloud` reports is re-extracted after each frame.
- supereight2: the blocks `integrateDepth` reports, plus their negative-side neighbours (seams),
  are meshed with `marching_cube_kernel`. Its integration time includes the depth-image rebuild.

| dataset | config | triangles | integrate ms p50 / p90 | extract ms p50 / p90 | live ms p50 / p90 / max |
|---|---|---:|---:|---:|---:|
| desk | fork 4 cm | 40210 | 136.3 / 168.2 | 5.7 / 10.4 | 142.5 / 174.9 / 298.4 |
| desk | fork 3 cm | 69272 | 111.4 / 161.8 | 8.0 / 11.5 | 120.6 / 169.1 / 211.7 |
| desk | fork 2 cm | 152481 | 130.4 / 191.9 | 13.7 / 19.9 | 146.6 / 205.0 / 248.4 |
| desk | fork 2 cm, clearing off | 233155 | 43.9 / 49.6 | 17.6 / 27.1 | 62.8 / 75.7 / 87.2 |
| desk | se2 4 cm | 10525 | 4.1 / 5.2 | 7.4 / 10.7 | 11.8 / 15.0 / 22.2 |
| desk | se2 3 cm | 19877 | 5.3 / 6.8 | 13.0 / 19.7 | 18.8 / 26.5 / 30.9 |
| desk | se2 2 cm | 48942 | 8.5 / 10.4 | 24.0 / 34.3 | 32.7 / 45.7 / 52.2 |
| wall | fork 4 cm | 121298 | 89.6 / 129.7 | 4.9 / 8.8 | 96.3 / 137.2 / 179.6 |
| wall | fork 3 cm | 222087 | 99.3 / 183.0 | 7.6 / 14.5 | 106.9 / 196.1 / 409.4 |
| wall | fork 2 cm | 527454 | 112.5 / 152.9 | 12.4 / 21.6 | 125.4 / 177.8 / 296.5 |
| wall | fork 2 cm, clearing off | 608946 | 40.1 / 50.8 | 11.8 / 25.4 | 54.1 / 70.1 / 94.2 |
| wall | se2 4 cm | 34372 | 3.4 / 4.6 | 4.9 / 10.1 | 8.3 / 14.3 / 21.1 |
| wall | se2 3 cm | 66203 | 4.5 / 6.3 | 8.3 / 16.5 | 12.9 / 23.2 / 32.7 |
| wall | se2 2 cm | 173461 | 7.0 / 11.0 | 20.4 / 39.8 | 27.3 / 50.3 / 76.6 |

**Phone factor (an estimate, not measured).**
- The PC is an i5-11400F (Rocket Lake, up to 4.4 GHz). The S20 FE's big core is a Cortex-A77 at
  2.84 GHz (Snapdragon 865). Public single-core benchmark scores put the desktop core roughly 1.8×
  faster.
- With ARCore, rendering and the dataset writer sharing the phone, **2-3×** is a fair budget
  factor.
- An NDK build of the harness run on the phone would replace this estimate; that is the first
  bench step.

**Verdict.**
- **The fork can't keep up live.** With the app's space clearing (on by default), every ray is
  walked from the camera to the surface. Integration alone is 90-136 ms median per frame on the
  PC at any voxel size from 4 to 2 cm, and live (with extraction) 96-147 ms. That is about
  190-440 ms on the phone (2.3-5 frames/s, against 6.8 today), and the fork is single-threaded
  by design (transactional, serial).
- Without clearing, the fork's 2 cm live cost is 54-63 ms median (about 110-190 ms on the phone):
  borderline, and it loses the clearing of moved objects.
- **supereight2 keeps up.** Single-threaded estimates for the phone:
  - 4 cm: 16-36 ms median, Tango3DR's level;
  - 3 cm: 26-57 ms;
  - 2 cm: 55-100 ms median, with p90 up to 150 ms.

  Its updater and marching-cubes loops are OpenMP-parallel (not measured here: MSVC), so 2 cm
  live is plausible on the phone's 4 big cores.
- Most of supereight2's live time is mesh extraction. The reason: `integrateDepth` reports every
  allocated block in the frustum, not only the changed ones (an upstream TODO). Filtering the
  changed blocks in the adapter would cut it.
- **The rebuild after the scan is affordable at fine voxels.** supereight2 on the wall (135
  frames) on the PC:
  - 1.5 cm with a 4-voxel band: 2.5 s to fuse and 0.46 s to mesh;
  - 1 cm with a 6-voxel band: 3.7 s and 1.1 s.

  That is roughly 6-15 s single-threaded on the phone, next to the AI rebuild's 24-44 s.
  Multi-resolution or all frames (not only fused ones) also fit in that budget.

**Two tiers, one engine.** supereight2 can serve both tiers with different settings:
- live at 3 cm (2 cm if OpenMP delivers on the phone), with a 3-voxel band;
- after the scan, a rebuild at 1-1.5 cm with a ~6 cm band from the saved dataset. This uses the
  same path the app uses for Undo and AI depth, which already re-fuse a dataset frame by frame.

A combination with the fork brings nothing: it is slower live and worse below 2 cm. The only
combination worth considering is temporary: keep Tango3DR live while the supereight2 rebuild
lands first.

## Android feasibility (PC-side check)

`tools/engine_eval/android/build_android.ps1`: NDK r28c (28.2.13676358), arm64-v8a, android-26,
`c++_shared`, C++17, `-Wl,-z,max-page-size=16384`.

| | fork core | supereight2 |
|---|---|---|
| Builds for arm64 | Yes, unchanged (`core.cc` alone, the app's GLM 0.9). | Yes, after 1 fix: `include/se/image/image.hpp` uses `std::fill` without `<algorithm>`, which libc++ does not include transitively. The fix is in `patches/supereight2-portability.patch`. |
| Size (code, arm64) | 72 KB (114 KB stripped .so) | ≈122 KB of supereight2 + srl_projection + Eigen code for the probe's paths (colour TSDF single + multi, integration, meshing); the probe .so is 6.2 MB stripped only because it links OpenCV, which the app already has |
| Needed libraries | liblog, libc++_shared, libm, libdl, libc | as fork + **libomp.so** (1.2 MB, in the NDK) and libz; OpenCV core/imgproc/imgcodecs + TBB (all already linked by the app from `third_party/opencv`, OpenCV 4.5.1) |
| 16 KB pages | LOAD segments aligned to 0x4000 | LOAD segments aligned to 0x4000 |
| OpenCV really needed? | No | Only for YAML config files (`cv::FileStorage`) and image/slice saving. The app links OpenCV anyway; removing it would mean stubbing `yaml.cpp`, `image_utils.cpp` and the sensors' YAML readers (about a day) |
| OpenMP | none (serial) | `-fopenmp=libomp` works; also builds without it |
| Incremental meshing | **Built in**: `updateFromPointCloud` returns the changed 16³-voxel grid indices (plus a halo), and `extractMeshSegment` meshes one segment. This is the API the app's live preview and Undo already use. Wall at 1 cm: up to 748 segments per frame; re-extracting them after every frame cost 6.3-10.2 s over 135 frames on the PC (47-75 ms per frame) | **Possible, not packaged**: `integrateDepth(..., &updated_octants)` returns the blocks allocated in the frustum (an upstream TODO says "not only updated"; up to 2,716 blocks of 8³ per frame at 1 cm). `se::algorithms::marching_cube_kernel(octree, block_list)` meshes a block list. The adapter must map blocks to Tango3DR grid indices (a 16³ segment = 2³ blocks), add the halo for seams, and filter the blocks that really changed |
| Growing scenes | **Disk paging** (opt-in, `ScannerReconstruction_enablePaging`): a resident budget, an unlinked temp file, checksummed reload. Verified above: identical mesh at 64 MB resident. RAM mode has `max_chunks` ≤ 4096 (= 384 MB); the wall at 1 cm used 2,158 | **RAM only**: an octree with a memory pool, no eviction or save/load of the volume. Wall at 1 cm: 9,877 blocks = 77 MB (single). A room 10× larger would need ~0.8 GB at 1 cm, so paging or a scan-size limit must be added |
| Confidence weight per point | **Native**: the 4th value of each point is the fusion weight (also for colour); `min_confidence` drops points below a threshold | **Not in stock**: each update adds weight 1 (`FieldData<TSDF>::update`). `weight_t` is a float, so the patch is small: a per-pixel weight image in `Measurements`, `weight += w` in the TSDF and colour updates, single- and multi-res (about 1-2 days). Until then only a confidence threshold (the harness has `--min-conf`) |
| Mesh output | indexed mesh per segment, vertex normals and colours (the Tango3DR struct) | triangle soup with per-vertex colour; needs welding (the harness does it) and normals |
| Other risks found | the Windows build needs POSIX shims for paging (Android has POSIX) | `BoundedVector` relies on the standard library growing a `std::vector` by powers of 2 into an 8-slot in-place allocator. MSVC (1.5×) throws `bad_alloc`; with libc++ it works but reallocates within the same buffer. The patch reserves the 8 slots up front and should be kept on Android too |

Not checked here: running on a phone (no phone in this task), real arm64 speed, and the
16 KB runtime check.

### Confidence and AI weights

The app's `.pcl` stores ARCore's confidence as weight (`arcore.cc`: confidence/255; hole-filled
and wall points 0.5). AI depth points get `options.weight` (`common/ml/ai_rebuild.cc`).

- **Fork**: uses that 4th value directly as the TSDF and colour weight, so AI points can already
  be weighted lower with no engine change.
- **supereight2**: needs the weight patch above. Without it, the only choice is to keep or drop
  points.

### Texturing

Neither core textures. Both give per-vertex colour, blurred by the voxel size, and supereight2
leaves vertices outside the colour image uncoloured.

The fork also has an Apache-2.0 texturer that is independent of its fusion core:
- `texturing.cc`: the Tango3DR texturing API: `TexturingContext`, `updateTexture`,
  `getTexturedMesh`.
- `dataset_texturing.cc`: streaming and disk-backed, over a mesh plus the dataset's frames.

How it textures: one best view per triangle, depth-buffer occlusion, 3D-barycentric sampling,
shelf-packed atlas pages, a 64 MiB atlas budget, no blending between views. It works on any mesh,
so the texturing task can start from it whichever core is chosen.

## Licence check

| source | licence | notes |
|---|---|---|
| supereight2 `src/`, `include/` | BSD-3-Clause (123 files) | Copyright Smart Robotics Lab (Imperial College London, TU Munich), Emanuele Vespa, Nils Funk, Sotiris Papatheodorou and others; SPDX headers on every file |
| supereight2 tracker, preprocessor, perfstats | MIT (13 files) | from SLAMBench/KFusion (2014 University of Edinburgh, Imperial College, University of Manchester) |
| `include/se/external/tinycolormap.hpp` | MIT (Yuki Koyama) | used only by image colouring utilities |
| `third_party/srl_projection` | BSD-3-Clause | ETH Zurich ASL (2015), Smart Robotics Lab (2020-2025) |
| `third_party/googletest`, `test/` data (CC-BY-3.0), `doc/*.jpeg` (CC-BY-4.0) | | tests and docs only, not shipped |
| fork `reconstruction/` | Apache-2.0 ("3DLiveScanner contributors", 2026) | 9 files have SPDX headers; `paging.h`, `paging_store.h`, `Android.mk` and `MIGRATION.md` have none but are covered by the repository's Apache-2.0 `LICENSE` |
| `tango_3d_reconstruction_api.h` | Apache-2.0 (Google, 2016) | the header the app already ships |

All of these are permissive and compatible with shipping inside Parallax's Apache-2.0 APK. They
require keeping the copyright and licence texts: add BSD-3 and MIT entries to `NOTICE.txt` and
the in-app licences, as for the other bundled libraries. Nothing is copyleft or non-commercial.

## Recommendation

**Build the new engine on supereight2's single-resolution colour TSDF and use it in two tiers**,
wrapped in the Tango3DR-shaped C API the app already calls:

| tier | when | setting (to tune on the phone bench) | cost |
|---|---|---|---|
| live preview | every fused frame while scanning | 3 cm, 3-voxel band (2 cm if OpenMP delivers on the phone) | PC 13-19 ms/frame single thread → est. 26-57 ms phone; Tango3DR today 19-40 ms at 4 cm |
| final model | after the scan, from the saved dataset (like Undo / AI rebuild) | 1.5 cm, 4-voxel band (≈6 cm); 1 cm with 6 voxels as the "best" option | PC 3-5 s for 135 frames → est. 6-15 s phone |

This test favours 1.5 cm / 4 voxels for the final model, as the balance of detail, noise, holes
and memory. One engine for both tiers means one adapter, one set of patches, and a preview that
looks like the final model, only coarser.

Why supereight2, quality first:

- Going below Tango3DR's 4 cm voxels is the point of the replacement. Both engines manage it at
  2 cm, but below 2 cm supereight2 holds up while the fork degrades:
  - Tango3DR's wall surface missing: 0.33 m² (1.5 cm) and 0.23 m² (1 cm), against 1.34 and
    2.47 m² for the fork;
  - flat-region noise at the 2 cm level (wall P1 13.1 mm, P3 9.0 mm at 1.5 cm / 4 voxels);
  - wall holes 1.2-5.4 % in P1-P3, against 3.6-11.5 % for fork 1.5 cm.
- At 2 cm the two engines are close: the fork is smoother, with fewer open edges and the
  sharpest edge measured; supereight2 misses less of the wall.
- **Live speed rules the fork out for scanning.** With the app's space clearing it needs
  96-147 ms per frame on the PC (est. 190-440 ms on the phone, at most about 5 frames/s against
  6.8 today), single-threaded by design. supereight2 needs 8-33 ms at 4-2 cm.
- Fixing the fork below 2 cm means changing its ray splatting into a footprint-sized or
  projective update, which is supereight2's design; the fork's core would then need the full
  host and device validation again.
- supereight2 is maintained by research groups (v0.30.0, July 2026). The fork's core is one
  project's experiment, marked "not accepted for live scan quality" by its authors.
- Android feasibility does not rule it out:
  - it builds for arm64 with one include fix;
  - OpenCV and TBB are already in the app; libomp adds 1.2 MB;
  - it has the hooks for incremental meshing.

  Its gaps are confidence weights, paging and the API adapter, and those are exactly what the
  fork already has, so they can be carried over.

What to reuse from the fork:

1. **The adapter layer of `core.cc`**: the Tango3DR config keys, getters and setters, the
   ownership of `Mesh`, `PointCloud` and `GridIndexArray`, `clear`, the transaction semantics (a
   rejected frame leaves the volume unchanged) and the dirty-segment list with a halo. Swap its
   voxel store and integration for supereight2's. This keeps `scanner/` and `common/` almost
   unchanged: TangoScan, Undo and the AI rebuild all call this API.
2. **Its paging design** (`paging_store.h`: resident budget, unlinked file, checksums, pinning),
   ported to supereight2's 8³ blocks, or a simpler "evict far blocks to disk" built on the same
   ideas. This is the main missing piece for long scans.
3. **`texturing.cc` and `dataset_texturing.cc`** as the starting point of the later texturing
   task.

Suggested order: build the adapter and the **post-scan rebuild** first, keep Tango3DR live
meanwhile, and compare the final models on the replay bench. Then switch the **live preview** to
the 3 cm tier once its phone timing is measured. Each stage can ship on its own.

### Estimated effort (one developer, about 3-4 weeks)

| work | days |
|---|---:|
| Tango3DR-API adapter over supereight2 (update from point clouds via the depth-image rebuild of this harness, segment extraction, colour, config) | 4-5 |
| Confidence / AI weight patch (per-pixel weight, single-res) | 1-2 |
| Incremental meshing: changed blocks only, block→segment mapping, seams | 2-3 |
| Memory: block eviction / paging with a budget, or a scan-size guard first | 3-5 |
| Android build (ndk-build/CMake into lib3dscanner, libomp, the 2 patches, optional OpenCV stub) | 1-2 |
| Replay bench on the phone (the 4 recordings), tune voxel size and truncation, compare with Tango3DR | 2-3 |
| Uncoloured vertices, normals, welding, edge cases (empty frames, far points, clearing) | 1-2 |

### Risks

- **Memory on long scans** until paging exists. Wall blocks: 77 MB at 1 cm, 34 MB at 1.5 cm,
  plus the mesh. A first release can cap the scan volume, or fall back to 2 cm voxels for large
  scans.
- **Live speed on the phone is estimated, not measured.** The estimate uses a 2-3× factor on
  single-thread PC times, and the live tier's figures assume it holds. If it doesn't, the live
  tier drops to 4 cm (PC 8-12 ms/frame, Tango3DR's resolution) while the final model keeps its
  quality. supereight2's extraction re-meshes every frustum block until the changed-block filter
  exists. First bench step: the NDK build of this harness on the phone.
- **Carrying patches** to supereight2: weights, changed-block list, the 2 portability fixes.
  Keep them small and offer them upstream.
- **1 cm is near ARCore's noise floor.** Real detail gains over 2 cm are modest. The texture and
  the truncation band matter as much as the voxel size.
- **Only 2 scenes, indoors, from one phone**, and the edge measure rests on one short edge. The
  replay bench with the 4 phone recordings should confirm the choice before integration
  starts in earnest (the adapter can be built first and compared there).
- **No phone validation in this step.** The fork's authors found their core passed host tests
  but failed real moving scans; the same can happen here, so the replay bench is the gate.

**Where the fork could still fit: a 2 cm post-scan rebuild only.**

- It is already the Tango3DR API.
- It builds unchanged for arm64, weights points by confidence, meshes incrementally and pages to
  disk.
- At 2 cm it gave the most closed meshes and the sharpest edge of this test, clearly better than
  Tango3DR's output.

As a rebuild after the scan, with Tango3DR kept live, it would take about 1-2 weeks of
integration and bench work. It cannot be the live engine: 96-147 ms per frame on the PC with the
app's space clearing, single-threaded. It stops at 2 cm, and its authors call it experimental.
It is a stopgap at most, not the recommended path.

## Reproduce

See [tools/engine_eval/README.md](../tools/engine_eval/README.md). In short:

```powershell
powershell -ExecutionPolicy Bypass -File tools\engine_eval\fetch_deps.ps1
# vcpkg install with Visual Studio's vcpkg.exe (README), then:
powershell -ExecutionPolicy Bypass -File tools\engine_eval\build.ps1
python tools\engine_eval\run_all.py
python tools\engine_eval\report.py
powershell -ExecutionPolicy Bypass -File tools\engine_eval\android\build_android.ps1
```

What was downloaded:

- Source only, pinned commits, into the git-ignored `tools/engine_eval/deps/`:
  - supereight2: 18 MB;
  - the fork: 567 MB, mostly APK artifacts in its history;
  - the vcpkg ports tree: 64 MB.
- vcpkg built Eigen 3.4.1, Boost.Pool 1.92, OpenCV 4.14.0 (core/imgproc/imgcodecs, jpeg, png),
  libjpeg-turbo, libpng and zlib from source (286 MB installed, 74 MB binary cache).
- vcpkg also fetched its standard helper tools from their official releases: CMake 4.4.5, 7-Zip
  26.06, PowerShell 7.6.10, MSYS2 and NASM (419 MB).
- No prebuilt third-party binaries are linked into the harness except what vcpkg built.
