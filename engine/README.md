# Parallax engine

Parallax's own 3D reconstruction engine: depth and colour frames in, a coloured triangle mesh out.
It is one small C++17 library for both uses, the live preview (4 cm voxels) and the finer rebuild after
the scan (2 cm). It replaces Google's closed Tango3DR library.

**Status:** it does the live scan and makes the final model after it. Only the textures still use Tango3DR.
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
4. Leave out loose pieces under 0.02 m2, then Tango3DR puts the textures on.

`Settings::sure_depth = 1` makes depth beyond 1 m count less, the further the less. If the rebuild fails, the
model of the live scan is used, so a scan is never lost.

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
| `depth_points.cc` | points of a depth image back into that image |
| `block.h` | storage of one block (internal) |
| `tests/engine_test.cc` | tests on synthetic scenes |

The only dependency is GLM, already in `third_party/`. No Eigen, OpenCV, TBB or OpenMP.

## Build and test

```powershell
powershell -ExecutionPolicy Bypass -File engine\build.ps1
```

This builds with Visual Studio's tools into `build\engine` and runs the tests. If the packages of
[tools/engine_eval](../tools/engine_eval/README.md) are installed, it also builds the dataset replay.
GitHub runs the same tests on Linux (`.github/workflows/engine.yml`).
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
2. **Done: the live scan**, see above. Still to do on a phone: measure the frame rate, then decide between 4, 3 and 2 cm.
3. **Texturing.** Tango3DR still makes the textures. Write our own, starting from the Apache-2.0 texturer
   of the CalculatedCausality fork, which works on any mesh plus the dataset's pictures.
4. **Remove Tango3DR** once nothing calls it.
