# Parallax's own engine: test results

Date: 2026-12-22, live scan and textures 2026-12-23. Engine: [`engine/`](../../engine/README.md). Tools: [`tools/engine_eval/`](../../tools/engine_eval/README.md).
Raw numbers: [`results/`](results/) (`own` = ours, `se2` = supereight2).

## In short

- **At the same 4 cm, it is about as good as Tango3DR.** It is slightly closer to the measured depth, but
  leaves more small holes and more loose pieces.
- **At 2 to 1.5 cm it does show finer real detail, but modestly**, and mainly on nearby objects. On flat
  walls the extra triangles are mostly noise.
- **2 cm is enough.** 1.5 cm is no more accurate and has about twice the triangles. 1 cm adds nothing.
  The limit is ARCore's depth, not the engine.
- **It is better than the supereight2 it started from** in most measures at the same settings: fewer holes,
  usually fewer pieces, less memory, and about 3 times faster (on the PC, both on one core). Accuracy is
  the same.
- **On the phone it leaves plenty of room for 30 fps at 4 cm**, measured outside the app. 3 cm fits on an
  idle phone, but not always on a busy one.
- **Our own textures are clearly sharper than Tango3DR's**. Wrong spots: about as many. Seams: a little more visible.

## The model after a scan (what the app saves now)

2 cm voxels, plus two steps the tables further down do not have yet:

- **Depth beyond 1 m counts less**, the further the less (`sure_depth`).
- **Two passes.** ARCore's depth is often a few centimetres off from one frame to the next, as a whole. The first
  pass makes a model; each frame's depth is then moved onto it (`AlignToModel`) and everything is fused again.

Left-out frames as explained under "Is the finer detail real?"; Tango3DR had seen those frames, which helps it.

| | typical error, mm | fine shape | within 5 cm | loose pieces | open edges |
|---|---:|---:|---:|---:|---:|
| desk, Tango3DR 4 cm (before) | 12.5 | 0.62 | 87 % | 1 | 5.1 % |
| desk, 2 cm, one pass | 11.0 | 0.72 | 86 % | 16 | 5.9 % |
| **desk, now** | 11.1 | **0.73** | 86 % | 5 | 5.4 % |
| desk, now, having seen all frames too | 10.8 | 0.75 | 89 % | | |
| wall, Tango3DR 4 cm (before) | 17.6 | 0.51 | 89 % | 3 | 5.0 % |
| wall, 2 cm, one pass | 18.6 | 0.40 | 80 % | 37 | 4.4 % |
| **wall, now** | 18.9 | **0.53** | 81 % | 12 | 4.3 % |
| wall, now, having seen all frames too | 15.9 | 0.64 | 89 % | | |
| room, Tango3DR 4 cm (before) | 19.3 | 0.54 | 78 % | 4 | 4.9 % |
| room, 2 cm, one pass | 18.5 | 0.58 | 77 % | 66 | |
| **room, now** | 18.8 | **0.59** | 77 % | 12 | 4.6 % |
| room, now, having seen all frames too | 18.1 | 0.64 | 79 % | | |

Roughness of the flat areas, mm (lower is better):

| | 1 | 2 | 3 | 4 | 5 | 6 |
|---|---:|---:|---:|---:|---:|---:|
| desk, Tango3DR | 15.0 | 13.6 | 9.2 | 7.2 | 13.7 | 16.9 |
| **desk, now** | 14.8 | 13.2 | 9.0 | 6.9 | 14.4 | 19.1 |
| wall, Tango3DR | 12.7 | 17.6 | 12.2 | 12.7 | 11.4 | 11.7 |
| wall, 2 cm, one pass | 15.0 | 19.6 | 9.2 | 12.7 | 14.1 | 24.3 |
| **wall, now** | 14.0 | 14.7 | 9.6 | 12.5 | 11.9 | 14.1 |
| room, Tango3DR | 14.9 | 19.1 | 15.1 | 21.1 | 17.8 | 16.5 |
| **room, now** | 19.4 | 20.6 | 15.5 | 21.3 | 17.4 | 17.0 |

The same with AI depth (other areas, chosen on the Tango3DR models with AI depth):

| | 1 | 2 | 3 | 4 | 5 | 6 |
|---|---:|---:|---:|---:|---:|---:|
| desk, Tango3DR | 14.1 | 7.6 | 12.5 | 14.4 | 7.1 | 11.5 |
| **desk, now** | 16.3 | 11.8 | 12.6 | 17.8 | 7.1 | 13.4 |
| wall, Tango3DR | 11.8 | 13.7 | 17.4 | 15.7 | 10.5 | 6.9 |
| **wall, now** | 13.8 | 15.3 | 17.4 | 14.6 | 9.4 | 8.0 |
| room, Tango3DR | 13.7 | 14.6 | 18.1 | 20.6 | 20.1 | 12.2 |
| **room, now** | 19.7 | 16.0 | 20.2 | 22.0 | 21.8 | 14.3 |

**Where it is still not as good as before:** 10 of the 18 flat areas are rougher, mostly by 0.2 to 2.4 mm, one in the room by 4.5 mm
(the other 8 are smoother). With AI depth it is 14 of 18, by up to 6 mm. There are more loose pieces, **the open edges are about twice as long** (desk 27 → 66 m, wall 88 → 160 m, room 106 → 218 m; the shares above
hide that, because there are 4 to 5 times more triangles), and thin things are still too thick (see "Tried and dropped"). The two steps
raise the typical error by 0.1 to 0.3 mm compared with one pass; they were kept for the finer shape, the smoother walls and
the fewer loose pieces.

From the phone, textured by the app, before (left) and now:

![Desk, app](app_desk.png)
![Wall, app](app_wall.png)
![Room, app](app_room.png)

Tried for this and dropped: smoothing the mesh (fine shape got worse), closing small holes (see below), a higher weight cap,
3 or 4 cm voxels (a little smoother, but larger error and less fine shape on all three scans). For the AI depth: a lower weight, aligning it
to the model too, using it only where the model has nothing; each made some areas smoother and others rougher.

**Closing small holes** was tried again because of the longer open edges. It doesn't help: holes under 5 cm across are only 6 % of the open edges and 0.2 % of the surface
(room: 255 holes, 0.05 m²). Under 8 cm it is 13 to 17 % and 0.6 to 1.1 %. And only 40 to 60 % of what would close the holes under 5 cm lies where Tango3DR
has surface at all, so the rest would be invented. The long edges are the ragged borders of what was scanned.

Raw numbers of the app's models: [`results/app_phone.txt`](results/app_phone.txt). Texture detail:
[`texture_detail.py`](../../tools/engine_eval/texture_detail.py), holes and open edges: [`holes.py`](../../tools/engine_eval/holes.py).

## The textures (photos on the model)

Since 2026-12-23 our own code (`engine/texture.h`) puts the photos on the model; the app calls no Tango3DR function any more. How it
works: [`engine/README.md`](../../engine/README.md). Below, the same models and the same photos: textured by Tango3DR on the phone, and by ours on the
PC with the app's settings (4 pages of 2048 pixels). On the phone ours come out the same (detail 1.02 / 0.87 / 0.96, same pixels).

Photo, Tango3DR, ours:

![Desk](texture_desk.jpg)
![Wall](texture_wall.jpg)
![Room](texture_room.jpg)

| | desk, Tango3DR | desk, ours | wall, Tango3DR | wall, ours | room, Tango3DR | room, ours |
|---|---:|---:|---:|---:|---:|---:|
| strength of fine detail (1), photo = 1 | 0.69 | **0.99** | 0.72 | **0.86** | 0.53 | **0.93** |
| fine detail where ARCore's poses put it (2), 1 = exactly | **0.31** | 0.05 | **0.39** | 0.09 | **0.30** | 0.05 |
| typical pixel on the surface, mm | 1.06 | 0.98 | 1.56 | 1.39 | 1.85 | 1.61 |
| match with the photos, up to 16 pixels beside (3) | 0.79 | 0.80 | 0.87 | 0.89 | 0.76 | 0.76 |
| places that match badly, up to 16 pixels beside | **7.1 %** | 9.2 % | **3.0 %** | 4.2 % | **11.9 %** | 14.9 % |
| match, up to 48 pixels beside | 0.83 | **0.85** | 0.88 | **0.92** | 0.81 | **0.85** |
| places that match badly, up to 48 pixels beside | 2.6 % | 2.5 % | 1.1 % | 0.8 % | 4.2 % | 3.6 % |
| colour step at seams (4) | **7.2** | 8.3 | 5.2 | 5.4 | **4.6** | 7.7 |
| the same at other triangle edges (4) | 6.3 | 7.9 | 4.4 | 4.7 | 3.7 | 5.7 |
| length of seams per m² of surface (4) | 8.5 m | 8.5 m | 7.5 m | **6.0 m** | 8.4 m | 8.5 m |
| size of the pages, MB | **7** | 11 | **12** | 16 | **9** | 16 |

1. How strong it is, not whether it is right: noise and detail in the wrong place count too.
2. Low for ours because the photos were moved. The same textures without that step get 0.27 / 0.36 / 0.31, but then neighbouring photos
   meet less well: colour steps at seams 9.8 / 6.1 / 8.4 instead of 8.3 / 5.4 / 7.7. Bad places without it, up to 16 pixels beside: 9.4 / 3.0 / 18.8 %
   instead of 9.2 / 4.2 / 14.9 %; up to 48: 3.2 / 0.5 / 4.6 % instead of 2.6 / 0.8 / 3.9 %. So moving helps the room most, the desk hardly, and
   the wall gets slightly more bad places but smaller steps. Putting back photos that don't agree better at their new place would change
   nothing: all 483 photos do, and their difference to the others about halves.
3. 10 photos per scan. An older version of this table had only 4, which looked better for us.
4. Only between triangles that a photo shows. An older version counted all; what no photo shows is smooth and made our steps look smaller
   than Tango3DR's, and its many small pieces made our seams look two to three times as long. Neither is true.

**Better:** clearly sharper, and hardly any double pictures. Tango3DR mixes several photos that don't quite agree; ours first moves the
photos into place and then uses one photo per triangle.

**Worse:**

- **Seams show a little more**, most of all in the room, where the steps are also larger in comparison with other edges. The desk
  picture shows one: a slightly bluish patch with an edge on the white door. In the room it is mostly content that doesn't meet, not brightness: along
  a seam the step changes its sign more than it stays the same (6.7 against 4.4), a tenth of the length makes 55 % of it, and it is largest between
  photos taken long after each other (9.4, against 5.4 for the next photo). Correcting colours harder brings at most 0.3.
- **Places that match badly** are more for ours if the picture may be 16 pixels beside, and about as many if it may be 48 (with 40, desk is worse for ours: 3.3 against 2.5 %).
  Most of them show the right thing, but beside its place, as that photo's own pose is off. Tango3DR's blur forgives that. Real errors remain: where the
  shape is wrong, one photo can show a piece of something else, for example a white strip of the door on the blue wall next to it.
  Letting photos that disagree with the others count less (three variants) changed the share by -0.4 to +0.1 points: not clearly better, so not used.
- **Files are a third to three quarters larger.** Finer detail compresses less.
- **Colours are duller.** Ours keeps the colours of the photos; Tango3DR made them brighter and bluer.
- 16 to 25 % of the surface is seen by no usable photo (backs, hidden, or never in view). They get the colours around them, so they look smooth.

| on the PC | desk (67 photos) | wall (135) | room (281) |
|---|---:|---:|---:|
| time | 12 s | 25 s | 48 s |
| memory, at most | 78 MB | 143 MB | 164 MB |

| on the phone (Galaxy S20 FE) | desk (67 photos) | wall (135) | room (281) | long scan (684) |
|---|---:|---:|---:|---:|
| normal, 4 pages | 19 s, 137 MB | 35 s, 200 MB | 60 s, 211 MB | 138 s, 257 MB |
| Poisson | 21 s, 160 MB | 40 s, 214 MB | 68 s, 247 MB | 161 s, 216 MB |
| 1 page | 18 s, 116 MB | 28 s, 170 MB | 52 s, 188 MB | 168 s, 230 MB |
| pixel in the texture, 4 pages / 1 page, mm | 0.50 / 1.41 | 1.22 / 2.88 | 1.25 / 3.32 | 1.92 / 4.74 |

Up to four threads for moving the photos, one for the rest. The PC's memory is for texturing alone. The phone's is the most of a whole test program
([`live_check`](../../tools/live_check/run.ps1), the app's release library), which had 36 to 80 MB before texturing; the app itself comes on top. One run each, battery 29 to 34 °C,
Android killed nothing of ours. For comparison: the whole app with Tango3DR's textures reached 1225 MB with the long scan ([TESTING.md](../TESTING.md)); the whole app with ours
is not measured yet.

**Many triangles, few pages:** the room at 1 cm (996,000 triangles) gets pixels of 4.9 / 2.8 / 2.1 / 1.7 mm with 1 / 2 / 3 / 4 pages. The first version
ran out of room: no texture at all with 1 page, 14.6 mm with 2.

How it was measured: [`texture_detail.py`](../../tools/engine_eval/texture_detail.py) (detail, pixel),
[`texture_match.py`](../../tools/engine_eval/texture_match.py) (small parts of 10 evenly spaced photos per scan, not `--steady`; `--shift 48` for the larger distance),
[`seams.py`](../../tools/engine_eval/seams.py) (difference of the colours 2 mm left and right of an edge, 0 to 255; `--seen`).

**The settings:** number of pages and "simplify" work as before. "Poisson" also: it closes the holes, and what no photo sees there is transparent. **"Photos analysis" is
gone**: it compared the photos first and left out bad ones, which now always happens.

## The live scan (what is on the screen while scanning)

Since 2026-12-23 the live scan, Undo and Clear run on this engine. In the app on the phone (S20 FE)
it reached 29 fps at 4 cm (median, [TESTING.md](../TESTING.md), "With the phone in the hand"). The numbers here are from the PC unless they say
otherwise, with the app's settings (4 cm, 4 m, noise filter 9).

Both live meshes were made from the same frames: Tango3DR's was stored by the phone during the scan (`live_mesh.py`), ours comes from
replaying the scan through the app's code (`eval_parallax --app 1`). Both have seen all the frames they are compared with.

| at the end of the scan, 4 cm | wall, Tango3DR | wall, ours | room, Tango3DR | room, ours |
|---|---:|---:|---:|---:|
| triangles | 36,521 | 34,837 | 44,950 | 43,796 |
| typical distance from the depth, mm | 17.4 | 17.0 | 19.6 | 18.7 |
| fine shape (1 = perfect) | 0.45 | 0.47 | 0.54 | 0.54 |
| within 5 cm of the depth | 89.2 % | 88.3 % | 77.8 % | 78.2 % |
| loose pieces | 28 | 26 | 51 | 56 |
| holes under 5 cm | 52 | 17 | 74 | 23 |
| surface only Tango3DR / only ours has, m² | 0.67 | 0.35 | 0.86 | 0.28 |

So it is about as good: a little closer to the depth, a third of the small holes, slightly less surface at the edges. Single triangles are a bit
rougher on flat walls.

![Room](live_room.png)
![Wall](live_wall.png)

**Undo** fuses the kept frames again. The result has exactly the triangles the scan had at that frame. Looking back through the frames before
deciding needs no fusion: 10 frames took 0.4 to 8 ms at 4 and 3 cm, up to 28 ms at 2 cm,
without reading the preview files from the storage (they were in memory).

| Undo of half the scan, 4 cm, PC | frames fused again | time | of that, reading the pictures |
|---|---:|---:|---:|
| room, 281 frames | 141 | 2.2 s | 1.7 s |
| long scan, 684 frames | 343 | 5.8 s | 4.6 s |
| the room three times, 843 frames | 422 | 6.7 s | 5.2 s |

A phone will be slower. Undo runs in the background with a progress sign, as before. Most of the time is spent on the pictures, only needed for the
colours.

**Work per depth frame** (about 10 a second), fusion and mesh with the noise filter, PC, median / 90 %. Other programs were running, so read these
as rough:

| | 4 cm | 3 cm | 2 cm |
|---|---:|---:|---:|
| desk, ms | 3.9 / 4.7 | 5.2 / 7.1 | 10.4 / 13.2 |
| wall, ms | 2.9 / 4.2 | 4.0 / 6.8 | 7.3 / 14.6 |
| room, ms | 5.8 / 8.7 | 8.9 / 13.1 | 20.1 / 30.7 |
| 843 frames, ms | 6.2 / 9.4 | | |

- This is on the worker thread. The drawing thread only waits while finished meshes are swapped in. The swap takes at most 0.25 ms on the
  PC. The longest wait really measured, by `live_check` on the emulator: 0.2 to 0.6 ms with the release build, 7 to 16 ms with
  the debug build (slow there, as ARM code is translated).
- The noise filter, off in the phone timings further down, costs about a fifth more (4 cm: 4.6 without, 5.5 with).
- 1 cm is too heavy for a live scan: 81 / 136 ms per frame and 4.4 MB of preview per frame in the room (281 frames, PC). So the live scan
  uses 2 cm when 1 cm is chosen; the model after the scan and the point cloud export keep 1 cm.
- Memory of the map: 1 to 4 MB at 4 cm, 11 MB for the 843 frames, 5 to 17 MB at 2 cm. At most 40,000 blocks, about 256 MB, are
  kept in memory. Beyond that the farthest blocks out of view wait in a temporary file and come back when they are needed, so nothing changes in
  the scan, in Undo or in the point cloud. Checked with the 684 frames at 4 cm and only 600 blocks in memory: exactly the same mesh.
- A stored dataset at 1 cm (point cloud export, fallback model): the 684 frames need 171 MB. With only 10,000 blocks (59 MB) in memory the mesh
  is the same, and fusing took 5 % longer.
- Files for looking back: 273 KB per frame in the room at 4 cm (Tango3DR 320 KB), 1.1 MB at 2 cm.

**The noise filter is exact now.** The first version looked only at the blocks that changed, so 62 specks stayed on the screen in the room and Undo could
differ by a few triangles. It now follows a small piece into the blocks next to it.

**The app's own code** (threads, dataset files, looking back, Undo, Clear, point cloud export, damaged files) was run with recorded frames on an
emulator: [`tools/live_check`](../../tools/live_check/run.ps1), debug and release library, all checks passed. ARCore doesn't run there, so
that was checked with a real scan: 29 fps ([TESTING.md](../TESTING.md), "With the phone in the hand").

The same on the phone (S20 FE, release library, without ARCore or the display, 2026-12-23), all checks passed. "Frame" is the whole job of the scan thread for one
depth frame, with writing the files; the screen never waited longer than 1 ms for it. The number of frames doesn't slow it down.

| | frame, median / 90 % / longest | Undo |
|---|---:|---:|
| room, 281 frames, 4 cm | 12.7 / 17.1 / 22.9 ms | to 141 frames: 3.1 s |
| room, 281 frames, 2 cm | 32.9 / 47.1 / 57.8 ms | to 141 frames: 5.0 s |
| long scan, 684 frames, 4 cm | 12.1 / 18.3 / 23.9 ms | to 342 frames: 10.4 s |

Raw numbers: [`results/live/`](results/live/).

## What was compared

Three real scans from the phone, replayed with the same pictures, poses and depth points:
**desk** (67 frames), **wall** (135) and **room** (281). Tango3DR's models of desk and wall came from the
app, at its default 4 cm. The tables from here on have no Tango3DR model of the room (it was made later, for the section above).

There is no laser-scanned truth to compare with. "Missing" and "new" are relative to Tango3DR's model.

## Pictures

Left to right: Tango3DR 4 cm, ours 4 cm, stock supereight2 1.5 cm, ours 1.5 cm. Compare the shapes in the
top rows. Tango3DR's colours are sharper because its model has textures (photos on the surface). Ours has
one colour per point so far; the textures came later (see above).

![Desk](desk.png)
![Backpack and cap on a door](wall_backpack.png)
![Posters](wall_posters.png)

## Shape

Missing: Tango3DR surface with nothing of ours within 5 cm. New: the reverse. Open edges: share of triangle
edges at a border or hole. "Same settings" rows drop pieces under 9 points, for both engines. "Default"
rows are what the app would get.

| desk (6.1 m²) | triangles | missing m² | new m² | pieces | open edges |
|---|---:|---:|---:|---:|---:|
| Tango3DR 4 cm | 10,644 | | | 1 | 5.1 % |
| supereight2 4 cm | 10,297 | 0.20 | 0.29 | 18 | 11.7 % |
| **ours 4 cm**, same settings | 10,938 | 0.13 | 0.30 | 15 | 8.2 % |
| supereight2 1.5 cm | 95,283 | 0.07 | 0.76 | 242 | 8.1 % |
| ours 1.5 cm, same settings | 99,645 | 0.06 | 0.77 | 181 | 6.3 % |
| **ours 2 cm, default** | 50,769 | 0.10 | 0.55 | 16 | 5.9 % |
| **ours 1.5 cm, default** | 99,675 | 0.06 | 0.71 | 23 | 4.6 % |

| wall (20.9 m²) | triangles | missing m² | new m² | pieces | open edges |
|---|---:|---:|---:|---:|---:|
| Tango3DR 4 cm | 35,783 | | | 3 | 5.0 % |
| supereight2 4 cm | 34,132 | 0.61 | 0.55 | 34 | 7.7 % |
| **ours 4 cm**, same settings | 34,837 | 0.53 | 0.47 | 26 | 6.1 % |
| supereight2 1.5 cm | 341,152 | 0.47 | 2.97 | 468 | 5.6 % |
| ours 1.5 cm, same settings | 347,218 | 0.39 | 2.91 | 472 | 4.7 % |
| **ours 2 cm, default** | 169,294 | 0.42 | 1.49 | 37 | 4.4 % |
| **ours 1.5 cm, default** | 328,727 | 0.35 | 1.95 | 43 | 3.6 % |

Room at 1.5 cm, same settings: supereight2 has 850 pieces and 6.2 % open edges, ours 793 and 5.2 %
(3,820 and 3,395 pieces before dropping those under 9 points). Our default: 68 pieces and 4.0 %.

Without the noise filter the live preview shows every piece, also the smallest. At 4 cm
that is 62 pieces on the desk, 161 on the wall and 319 in the room.

**Flat areas** (roughness in mm, and share of the area with holes; lower is better):

| | Tango3DR 4 cm | supereight2 1.5 cm | ours 4 cm | ours 1.5 cm default |
|---|---:|---:|---:|---:|
| desk, P4 | 5.8, 0 % | 5.8, 0 % | 5.6, 0 % | 5.1, 0 % |
| desk, largest area P1 | **14.0, 15 %** | 14.3, 37 % | 15.1, 32 % | 15.9, 28 % |
| wall, largest area P1 | **10.4, 3 %** | 13.7, 2 % | 11.8, 4 % | 12.5, 3 % |
| wall, P3 | 12.4, 0 % | 8.7, 1 % | 11.0, 0 % | 8.4, 1 % |
| wall, P5 | **9.5, 11 %** | 17.2, 11 % | 9.8, 11 % | 11.7, 12 % |
| wall, smallest area P6 | **9.9, 5 %** | 23.8, 28 % | 17.5, 3 % | 22.5, 20 % |

All areas are in the raw numbers. **Tango3DR is smoother on several wall areas**, clearly so on P6.

**Edge sharpness** could be measured on one edge only (the chest's top), so it proves little. Rounded
width: Tango3DR 47 mm, ours 30 mm at 4 cm and 38 to 50 mm at 2 to 1.5 cm, supereight2 34 to 41 mm.
There is no clear winner.

## Is the finer detail real?

Test: leave out every 8th depth frame and its neighbours, build the model from the rest, then compare it
with the frames left out. Noise can't pass this test; real shape can. "Fine shape" is how well small bumps
and dents agree (1 = perfectly).

The typical error (median) only counts places where every model is within 10 cm of the depth. Missing surface
and larger errors are left out of it. The share within 5 cm counts all places, missing ones as a miss.

| typical error, mm / fine shape / within 5 cm | Tango3DR 4 cm * | ours 4 cm | 3 cm | 2 cm | 1.5 cm | 1 cm |
|---|---:|---:|---:|---:|---:|---:|
| desk | 12.4 / 0.62 / 87 % | 11.6 / 0.64 / 85 % | 11.1 / 0.70 / 86 % | 10.9 / 0.72 / 86 % | 10.8 / 0.72 / 86 % | 10.8 / 0.73 / 86 % |
| wall | 17.5 / 0.51 / 89 % | 19.2 / 0.43 / 79 % | 18.7 / 0.44 / 80 % | 18.5 / 0.41 / 80 % | 18.5 / 0.44 / 80 % | 18.5 / 0.39 / 80 % |
| room | no model | 19.2 / 0.52 / 77 % | | 18.4 / 0.58 / 77 % | 18.4 / 0.58 / 77 % | |

\* Tango3DR had already seen the left-out frames, which helps it. When ours sees all frames too:

| typical error, mm / fine shape / within 5 cm | Tango3DR 4 cm | ours 4 cm | ours 2 cm | ours 1.5 cm | supereight2 1.5 cm |
|---|---:|---:|---:|---:|---:|
| desk | 12.5 / 0.62 / 87 % | 11.4 / 0.65 / 87 % | 10.4 / 0.74 / 89 % | 10.4 / 0.75 / 89 % | 10.1 / 0.75 / 89 % |
| wall | 17.1 / 0.50 / 89 % | 16.7 / 0.50 / 88 % | 15.6 / 0.48 / 90 % | 15.5 / 0.49 / 90 % | 14.7 / 0.40 / 89 % |

**On the wall, Tango3DR's fine shape is as good as or better than every setting of ours.**

A harder version leaves out every 12th frame and three neighbours on each side. It shows the same pattern:
desk 14.5, 13.5 and 13.4 mm at 4, 2 and 1.5 cm; wall 20.0, 19.5 and 19.5 mm.

supereight2 follows the depth a little closer here because it used a thinner band around the surface (6 cm).
With 6 cm ours gets 10.1 and 14.6 mm. The default is 8 cm because it gives smoother walls and fewer loose
pieces. On the wall it also raises our fine shape from 0.44 to 0.49.

So the finer detail is **real but small on objects** (desk, room), and on the wall it is **mostly more
triangles and noise**. The gain ends at 2 cm. One pixel of ARCore's depth covers about 0.8 cm at 1 m
distance and 2.4 cm at 3 m, with about 1 cm of noise on top.

These depth frames come from the same phone camera, so an error ARCore always makes would not show.

## Speed on the phone

Galaxy S20 FE, engine alone in a small command-line program, one thread. Per frame: fuse the depth, then
re-mesh what changed. Milliseconds: median / 90 % of the frames are faster than this. Nothing else was
being tested on the phone; it was cool (26 to 28 °C, no throttling) and the screen was on.

| room scan | fuse | re-mesh | together | 90 % value, last quarter of the scan |
|---|---:|---:|---:|---:|
| **4 cm** | 2.2 / 2.8 | 2.4 / 3.5 | **4.5 / 6.1** | 6.0 |
| **3 cm** | 3.0 / 4.1 | 3.8 / 5.8 | **6.9 / 9.8** | 9.7 |
| 2 cm | 5.7 / 8.4 | 9.0 / 13.6 | 15.0 / 21.7 | 21.7 |
| 4 cm, scan replayed three times (843 frames) | 2.2 / 2.9 | 2.4 / 3.7 | 4.7 / 6.5 | 6.9 |
| 4 cm, all cores kept busy by other work | 3.0 / 10.9 | 3.4 / 10.5 | 7.2 / 17.9 | 21.1 |
| 3 cm, all cores kept busy by other work | 4.8 / 16.9 | 6.0 / 16.2 | 12.3 / 30.0 | 31.8 |
| 4 cm, only the phone's slow cores | 11.8 / 14.8 | 10.5 / 15.4 | 22.8 / 30.0 | 30.6 |

Desk and wall are faster: 3.1 / 3.8 and 2.4 / 3.7 ms at 4 cm.

- 30 fps allows 33 ms per frame. Tango3DR takes 27 / 49 ms in the app, **but that was measured in the
  running app**, with ARCore, the display and a warm phone. Ours ran alone on a cool phone. The busy and
  slow-core rows are a rough stand-in. Only a test in the app will tell.
- The app's other work per frame, 7 to 9 ms, comes on top. With it, the room scan on the busy phone would miss
  33 ms in about 1 frame of 40 at 4 cm, and 1 of 6 at 3 cm. On the idle phone neither misses any.
- Replaying three times shows that more frames don't slow it down. It does not test a larger space; the
  time grows with how much is in view.
- Rebuild at 1.5 cm after the scan: desk 0.5 s, wall 1.0 s, room 3.3 s, without reading the files.

## Memory

| engine's voxels, MB | desk 1.5 cm | wall 1.5 cm | room 1.5 cm | room 4 cm |
|---|---:|---:|---:|---:|
| supereight2 | 12 | 34 | 43 | |
| ours | 10 | 30 | 36 | 3.6 |

supereight2 is shown with a 6 cm band around the surface, ours with its default 8 cm. Tango3DR's memory
could not be measured separately.

## Tried and dropped

- **Making thin things thinner.** A board scanned from both sides comes out too thick, because the band
  behind each side pushes the other side out. In a test where the views alternate and face the board
  squarely, a 5 cm board becomes 9.7 cm thick at 2 cm voxels and 14.0 cm at 4 cm; with slanted views, as in
  a real scan, a review measured about 7.4 and 9.2 cm. Counting depth less the deeper a voxel lies behind
  the surface helps, but costs quality on the real scans, where most things are seen from one side. The
  mildest version:

  | | board of 5 cm | desk: fine shape, open edges | wall: missing, new surface |
  |---|---:|---:|---:|
  | 2 cm voxels, now | 9.7 cm | 0.71, 5.9 % | 0.42, 1.49 m² |
  | 2 cm voxels, mildest | 7.6 cm | 0.60, 6.2 % | 0.62, 1.84 m² |
  | 4 cm voxels, now | 14.0 cm | 0.63, 8.1 % | 0.56, 0.46 m² |
  | 4 cm voxels, mildest | 11.4 cm | 0.65, 8.7 % | 0.66, 0.44 m² |

  Stronger versions gave thinner boards and worse scans. A narrower rule, only for voxels already seen as
  empty, cost about as much. So the behaviour was kept.
- Smoother reading of the depth image between pixels: no better.
- Trusting far depth less: hardly any difference on its own. It is used now, together with the second pass.
- Cutting away the ragged rim of the surface: loses real surface.
- Weight caps from 10 to 100: equally accurate, so the lowest-risk 20 was kept; moved things clear sooner.
