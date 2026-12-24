# Parallax engine

Parallax's own 3D reconstruction engine: depth and colour frames in, a coloured triangle mesh out.
It is one small C++17 library for both uses, the live preview (4 cm voxels) and the finer rebuild after
the scan (2 cm). It replaces Google's closed Tango3DR library.

**Status:** it does the live scan, makes the final model after it and puts the photos on it. The app no longer includes Tango3DR.
Measured results: [docs/engine_own/RESULTS.md](../docs/engine_own/RESULTS.md).

## Use

```cpp
#include "engine.h"

parallax::Settings settings;
settings.voxel = 0.04f;
parallax::Engine engine(settings);

// every frame (fusing thread)
parallax::DepthMap depth = parallax::DepthFromPoints(points, count, camera);  // ARCore points, w = confidence
engine.Integrate(depth, colour, camera_to_world);

// preview (may be another thread)
for (const parallax::BlockMesh& changed : engine.MeshChangedBlocks())
    show(changed.block, changed.mesh);  // replaces the block's old mesh; may be empty

// after the scan
parallax::Mesh model = engine.FullMesh();  // small floating pieces left out
```

AI depth: integrate it as a second frame with the same pose and lower weights.

## In the app: the live scan

`common/thread/reconstr.cc` gives every frame to `LiveScan` (`live.h`) on its worker thread; the drawing thread only waits
while finished meshes are swapped in.

- Resolution, range, space clearing and noise filter are the settings `voxel`, `far_depth`, `clear_space` and
  `min_piece_vertices`.
- The blocks are drawn in groups of 2x2x2.
- **Looking back** (the preview of Undo): `<n>.bin` in the dataset holds the meshes that frame `n` changed. Going back
  reads the newest file of each block, so it needs no fusion.
- **Undo** removes the later frames from the dataset and fuses the kept ones again. The shape is then exactly that of a scan
  without the later frames.
- **Memory**: at most 40,000 blocks (about 256 MB). Beyond that the blocks farthest from the camera, and out of its view,
  wait in a temporary file and come back when they are needed. The result is the same as without a limit. If the file
  can't be written, everything stays in memory.
- A resolution of 1 cm is used only after the scan; the live scan then has 2 cm.

## In the app: the model after a scan

`common/postproc/rebuild.cc` replays the saved dataset, right after a scan and for "Export as 3D model":

1. Fuse every frame at 2 cm (finer if the user chose a finer scan resolution).
2. Align every frame's depth to that model (`AlignToModel`) and fuse again. ARCore's depth is often a few
   centimetres off from one frame to the next, as a whole; this takes most of that out.
3. With AI depth on, its points go into the same second pass with less weight.
4. Leave out loose pieces under 0.02 m2, then put the photos on (next section).

`Settings::sure_depth = 1` makes depth beyond 1 m count less, the further the less. If the rebuild fails, the
model of the live scan is used, so a scan is never lost.

## In the app: the photos on the model

`common/postproc/texturize.cc` reads the model, the poses and the photos, calls `MakeTextures` (`texture.h`) and writes
the OBJ, its MTL and its PNG pages. Photos are read one at a time; only small brightness pictures of all of them are kept,
and only during step 1.

1. **Move the photos into place** (`photo_align.cc`). ARCore's poses are often a few pixels off. Each photo is moved, turned
   and slightly bent until it agrees with the others on the model. One that moved more than 5 cm goes back: it found a wrong place, e.g. on a regular pattern.
2. **Look.** For every triangle, find the photos that really see it (nothing of the model in front), and rate them: near,
   straight on, sharp, away from edges of things in front, and showing the same colour as most others.
   How sharp a photo is, all photos of the same places tell: about 20,000 triangles spread over the model compare the detail (slopes of the
   brightness, in both directions, per metre of surface) of every photo there with the second best one, and the usual ratio is the photo's
   sharpness. Comparing it only with the photos just before and after it failed when the phone turned fast: all of them were blurred alike.
   One number per photo, not per place: on plain surfaces noise would win. A photo with too few such places (nothing to see on them, or
   no other photo) is rated by how fast the phone turned and moved.
   Grain is no detail: places with less to see than a limit don't count, and the limit grows with the grain measured in the photo.
   Where the mesh ends in front of a triangle, a missing part of it may cover the triangle in the photo without anybody knowing. Such a photo
   has less say in what the usual colour is.
3. **Even out the brightness** of the photos: one factor per photo and colour (`View::gain` can give a known one).
4. **Choose** one photo per triangle, so that good photos win and seams stay short.
5. **Hide the seams**: small colour corrections that fade out over each piece, and a short blend between both photos.
6. **Pack** the pieces onto the pages (`atlas.cc`), with the finest pixels that fit (0.5 mm at best), and paint them from the
   full photos, one photo at a time. Tiny pieces, often tens of thousands, share cells of one colour (a coarser one if even those take too much room). If the pixels still get over
   5 mm because of the many pieces, the mesh is simplified and everything after step 1 is done again.
7. Triangles that no photo sees get the colours around them, or become transparent after "Poisson", which invents surface to close holes.

`Simplify` (`simplify.cc`) removes triangles where the surface is flattest (quadric error). Edges stay under 20 cm: often no photo shows all of a
larger triangle, and it would stay without one. Small loose pieces shrink to 4 vertices but never vanish, and don't use up the share of the rest.

If no photo gets onto the model, or its texture pixels are over 1 cm, the app keeps the scan as a dataset too.

## How it works

- **Map**: a hash table of 8x8x8 voxel blocks, created where depth is seen, so the scan can grow in any
  direction. This replaces supereight2's octree, whose size has to be fixed at the start.
- **Fusing**: each voxel in view is projected into the depth image and averages in its distance to the
  measured surface, weighted by the depth's confidence. Voxels the camera sees through move back to
  "empty", so things that moved disappear. Depth beyond 7 m makes no surface but does clear space.
- **Mesh**: marching cubes, one block at a time. For the preview, only blocks whose surface changed are
  meshed again. They are all copied at the same moment and share identical border vertices, so there are no cracks.
- **Threads**: every method can be called from any thread. Meshing holds the lock only while it copies voxels.

**Known limit:** thin things scanned from both sides come out too thick. A 5 cm board becomes 7 to 10 cm thick
at 2 cm voxels and 9 to 14 cm at 4 cm. The fixes tried cost detail everywhere else, see the results.

| file | what |
|---|---|
| `engine.h` | the whole API |
| `engine.cc` | fusing |
| `mesh.cc`, `mc_table.h` | meshing |
| `align.cc` | drawing the model's depth, and aligning a frame's depth to it |
| `live.h`, `live.cc` | the live scan: drawing pieces, looking back, Undo, Clear |
| `position.h/.cc` | is the camera where it says it is? For going on with a scan after lost tracking |
| `texture.h`, `texture.cc` | the photos on a finished mesh |
| `photo_align.cc` | moving the photos into place |
| `atlas.cc` | packing pieces onto pages |
| `simplify.cc` | fewer triangles, joining equal corners, normals |
| `texture_file.cc` | writing OBJ and MTL |
| `depth_points.cc` | points of a depth image back into that image |
| `block.h` | storage of one block (internal) |
| `tests/engine_test.cc`, `tests/texture_test.cc` | tests on synthetic scenes |
| `tests/scan_rules_test.cc` | tests of what the live scan decides by itself (messages; record, wait or pause; going on after lost tracking), also on stored scans |

The only dependency is GLM, already in `third_party/`. No Eigen, OpenCV, TBB or OpenMP.

## Build and test

```powershell
powershell -ExecutionPolicy Bypass -File engine\build.ps1
```

This builds with Visual Studio's tools into `build\engine` and runs the tests. If the packages of
[tools/engine_eval](../tools/engine_eval/README.md) are installed, it also builds the dataset replay.
GitHub runs the same tests on Linux (`.github/workflows/engine.yml`).

On a phone or emulator, for example for the test with a full storage, which Windows can't run: build `tests/engine_test.cc` or
`tests/texture_test.cc` with all `engine/*.cc` and the NDK's `clang++ -O2 -std=c++17 -static-libstdc++ -Iengine -Ithird_party/glm`,
push it to `/data/local/tmp` and start it there with `TMPDIR=/data/local/tmp`.

Phone timing: `tools\engine_eval\android\run_parallax.ps1`.

## Origin and licence

Based on [supereight2](https://github.com/ethz-mrl/supereight2) `eb9260f` (BSD-3-Clause, Smart Robotics
Lab and contributors): the block allocation, the voxel update and marching cubes are adapted from it.
Its copyright lines stay in the files, its licence text is in [NOTICE.txt](../NOTICE.txt), and `engine/`
is under the same licence.

Changed on purpose:

- hash table instead of octree
- depth weights
- a cap of 20 on a voxel's weight, so moved things clear sooner
- a band of at least 8 cm around the surface, because of ARCore's noise
- corners hidden behind a surface no longer cut holes into it
- changed-block tracking, shared vertices and normals
- colour: a mean that follows new light, and no voxel at the surface without one

## Next parts

1. **Done: the model after the scan**, see above.
2. **Done: the live scan**, see above. 29 fps in the app on the phone at 4 cm. Still open: 3 and 2 cm in the app.
3. **Done: the textures**, see above. Time and memory on the phone: [results](../docs/engine_own/RESULTS.md). Still to do: a whole scan in the app with them.
4. **Done: Tango3DR removed**, the library and its build entries.
