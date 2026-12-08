# Engine comparison harness (desktop, Windows)

Replays Parallax scan datasets frame by frame into candidate open reconstruction engines and
measures the meshes against the app's Tango3DR model of the same datasets. Independent of the
Android app: nothing in `scanner/` or `common/` is built or changed. Results and the decision:
[docs/ENGINE_COMPARISON.md](../../docs/ENGINE_COMPARISON.md).

| file | what |
|---|---|
| `src/dataset.h` | read-only dataset reader, mirrors `common/data/dataset.cc` (state, .tms, .mat, .pcl, rotation.txt) |
| `src/eval_fork.cc` | CalculatedCausality fork's open core (`reconstruction/core.cc`, Tango3DR C API), replayed as `Reconstruction::Undo` does |
| `src/eval_se2.cc` | supereight2 colour TSDF, single or multi-res; the `.pcl` points rebuilt into ARCore's depth image |
| `src/common.h` | welded mesh, PLY + OBJ (vertex colour) writers in the app's export frame, memory, timing |
| `src/compat/unistd.h` | Windows stand-in for the fork's POSIX paging calls (Windows build only) |
| `metrics.py` | mesh_stats + compare_meshes numbers, plane noise, flat-surface holes, desk-edge bevel |
| `render.py` | offscreen side-by-side renders (shaded geometry + colour) from a dataset camera pose |
| `run_all.py` | the run matrix (engines x voxel sizes x datasets) and the metrics |
| `run_live.py` | live-path timing: per-frame integration + incremental extraction, both engines at 4/3/2 cm |
| `report.py` | the markdown tables of docs/ENGINE_COMPARISON.md from the result JSON |
| `android/` | NDK r28c arm64 compile check of both cores (`build_android.ps1`) |
| `patches/supereight2-portability.patch` | four supereight2 fixes: two for MSVC only (`map_impl.hpp` return types, `str_utils.cpp` path conversion), and two that Android needs too (`BoundedVector` reserves its 8 slots; `image.hpp` includes `<algorithm>` for libc++) |

## Setup (Windows 11, Visual Studio 2026 Community 18 with C++ workload)

```powershell
powershell -ExecutionPolicy Bypass -File tools\engine_eval\fetch_deps.ps1
```
Clones (source only, pinned commits) into `tools/engine_eval/deps/` (git-ignored):
supereight2 `eb9260f` (v0.30.0) + its `srl_projection` submodule, CalculatedCausality/3DLiveScanner
`196d44f`, and the vcpkg ports tree `a06f181`, then applies the supereight2 portability patch.

Dependencies with the vcpkg that ships with Visual Studio (its own `bootstrap-vcpkg` is not used),
into `<repo>/build/engine_eval/vcpkg_installed` (outside the CMake source dir: supereight2's
install(EXPORT) rejects include paths inside it):
```powershell
cd tools\engine_eval
$env:VCPKG_ROOT = "$PWD\deps\vcpkg"
& "C:\Program Files\Microsoft Visual Studio\18\Community\VC\vcpkg\vcpkg.exe" install --vcpkg-root=$env:VCPKG_ROOT --triplet=x64-windows --x-install-root=..\..\build\engine_eval\vcpkg_installed --x-buildtrees-root=C:\vcpkg-bt --clean-after-build
```
`vcpkg.json`: eigen3 3.4.1 (pinned: supereight2 asks for Eigen 3), boost-pool (headers),
opencv4 4.14.0 with only core/imgproc/imgcodecs + jpeg/png. Build trees must be on a path without
spaces. vcpkg downloads its own helper tools (CMake, 7-Zip, PowerShell) from their official
GitHub releases on first use. About 7 minutes; 286 MB installed.

Build (Release, MSVC 14.51 + Ninja from Visual Studio, into `<repo>/build/engine_eval/cmake`):
```powershell
powershell -ExecutionPolicy Bypass -File tools\engine_eval\build.ps1
```
supereight2 is built without OpenMP here (MSVC's OpenMP 2.0 rejects its `declare reduction`);
times are for information only.

## Run

Copy each dataset (its `.jpg .mat .pcl .tms state.txt rotation.txt distortion.txt`) to
`tools/engine_eval/testdata/<name>.dataset` and the app's Tango3DR model (OBJ, plus its MTL/PNGs for
renders) to `testdata/ref/<name>_tango.obj` (`<name>_tango_ai.obj` for the AI-depth model), then
```powershell
python tools\engine_eval\run_all.py             # all engines/settings, then metrics
python tools\engine_eval\run_all.py --skip-runs # metrics only
```
Single runs (vcpkg's `bin` folder must be on `PATH` for the OpenCV DLLs):
```
eval_fork --dataset DIR --out PREFIX --res 0.01 [--clearing 1] [--min-vertices 9] [--incremental 1] [--paging DIR --resident-mb 64]
eval_se2  --dataset DIR --out PREFIX --res 0.01 [--multi 1] [--trunc 3] [--max-weight 100] [--min-conf 0.6]
```
Each writes `PREFIX.ply` (binary, vertex colours), `PREFIX.obj` (same mesh, for the Python tools)
and `PREFIX.json` (frames fused, triangles, times, engine and process peak memory). Meshes are in
the frame of the app's OBJ export (world rotated by `-yaw` about y, `rotation.txt`), so they line up
with the app's models of the same dataset.

Renders: see `render.py --help`; `docs/engine_comparison/*.png` were made with the commands listed
in docs/ENGINE_COMPARISON.md.
