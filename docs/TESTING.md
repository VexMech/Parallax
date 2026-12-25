# Building and testing Parallax (Windows)

> **Since the rename to Parallax** the app ID is `io.github.zoryc.parallax` and new scans go to
> `Documents/Parallax`. The results recorded below for steps 1-5 were taken before the rename, with
> `com.lvonasek.arcore3dscanner` and `Documents/3D Live Scanner`; the commands use the new ID.

Toolchain (since the step 1 "foundation" work): AGP 9.5.3, Gradle 9.9.3 (wrapper, checksum-pinned),
JDK 17, NDK r28c `28.2.13676358` (pinned), compileSdk/targetSdk 35, minSdk 26, ARCore SDK 1.57.0.
Every native library in the APK is 16 KB page-size compatible (`tools/check_16kb.py`).

## Building APKs

```powershell
powershell -ExecutionPolicy Bypass -File tools\build.ps1                                   # assembleDebug
powershell -ExecutionPolicy Bypass -File tools\build.ps1 -Tasks "assembleDebug assembleRelease"
powershell -ExecutionPolicy Bypass -File tools\build.ps1 -Tasks "lintDebug" -SkipCheck
```

`tools\build.ps1` uses JDK 17 from `%LOCALAPPDATA%\Android\jdk`, maps the repo to a free drive
letter with `subst` when its path has a space (ndk-build cannot handle `...\3d scanner\...`), runs
the Gradle tasks, removes the drive again, and then runs the 16 KB check on every APK it finds.
The Gradle log goes to `%TEMP%\3dscanner-build-<timestamp>.txt` (or `-Log <file>`).

Outputs (`arm64-v8a` only):

| APK | Signed with | Size |
|---|---|---|
| `scanner\app\build\outputs\apk\debug\app-debug.apk` | local debug key | about 30 MB |
| `scanner\app\build\outputs\apk\release\app-release.apk` | release key if configured, otherwise the local debug key | about 24 MB (R8 + resource shrinking) |

Build details worth knowing:

- Several worktrees (one per session) are built through the same `subst` drive letter and the same
  Gradle daemon. The daemon's file-system snapshot of `P:\` can then belong to another worktree, and
  incremental Java compilation fails with "cannot find symbol" for code that exists. Fix:
  `tools\build.ps1 -Tasks "clean assembleDebug" -GradleArgs "--no-watch-fs"`. The script may also not
  return after "BUILD SUCCESSFUL" (the daemon holds the output pipe); the log file is complete.

- `extractNativeLibraries` copies `libarcore_sdk_c.so` / `libarcore_sdk_jni.so` from the ARCore AAR
  into `arcore/jni/` before ndk-build. The committed copies are identical (ARCore 1.57.0), so a build
  leaves the tree clean.

### 16 KB page-size check

```powershell
python tools\check_16kb.py scanner\app\build\outputs\apk\debug\app-debug.apk
& "$env:LOCALAPPDATA\Android\Sdk\build-tools\35.0.0\zipalign.exe" -c -P 16 -v 4 scanner\app\build\outputs\apk\debug\app-debug.apk
```

`check_16kb.py` takes APKs, AARs, `.so` files or directories. For each 64-bit `.so` it requires every
`PT_LOAD` `p_align` to be a multiple of 16384 and `p_offset == p_vaddr (mod 16384)`; for an APK it also
requires each stored `.so` to start at a 16 KB zip offset. When it finds an NDK (via `ANDROID_HOME`) it
cross-checks the alignments with `llvm-readelf -lW`. Exit code 1 on any failure. Current result,
debug and release: 10/10 pass (our libs, LiteRT, `libc++_shared.so` and ARCore 1.57 at 0x4000;
AR Engine and GVR at 0x10000).

### Release build and signing

`assembleRelease` works since the move to AGP 9.5.3. The old failure (`NoSuchFileException
merged_java_res/release/base.jar` in `minifyReleaseWithR8`) came from AGP 8.1.1, which declared that jar
as both an input and an output of the R8 task, so it was removed before R8 read it. It had nothing to do
with the path or `subst`.

The release signing config reads (environment variable / Gradle property):

| Environment | Gradle property | Meaning |
|---|---|---|
| `SCANNER_KEYSTORE_FILE` | `scanner.keystore.file` | path to the keystore |
| `SCANNER_KEYSTORE_PASSWORD` | `scanner.keystore.password` | keystore password |
| `SCANNER_KEY_ALIAS` | `scanner.key.alias` | key alias |
| `SCANNER_KEY_PASSWORD` | `scanner.key.password` | key password |

Put the properties in `%USERPROFILE%\.gradle\gradle.properties`, never in the repo. Without them the
release APK is signed with the local debug key (Gradle prints a warning): fine for testing, not for
publishing. `-PrequireReleaseKey=true` makes a missing key an error (the CI release job uses it).
`-PversionCode=<int> -PversionName=<text>` override the version (default 220022 / `2022-build_0022`).

Keep the release key forever and back it up offline: sideloaded users can only update when the
signature matches. No key exists in this repo.

### CI (`.github/workflows/build.yml`)

- **build** (push, PR): `assembleDebug lintDebug`, `check_16kb.py`, `zipalign -c -P 16`; uploads the
  debug APK and the lint report as artifacts. No secrets.
- **release** (tag `vX.Y.Z`): versionName `X.Y.Z`, versionCode `X*1000000 + Y*1000 + Z`; decodes the
  keystore from secret `SCANNER_KEYSTORE_BASE64` and passes `SCANNER_KEYSTORE_PASSWORD`,
  `SCANNER_KEY_ALIAS`, `SCANNER_KEY_PASSWORD`; `assembleRelease -PrequireReleaseKey=true`; checks 16 KB,
  zipalign and `apksigner verify` (fails if debug-signed); `gh release create` with
  `Parallax-vX.Y.Z.apk` and `SHA256SUMS`, and the signing-certificate SHA-256 in the notes.

Step-by-step instructions: [RELEASING.md](RELEASING.md). In short: create the four repository secrets above (base64 of the keystore:
`[Convert]::ToBase64String([IO.File]::ReadAllBytes('release.jks'))`), push, then push a tag `v1.0.0`.

## Testing on a real phone

The emulator cannot test scanning (see below), so a real ARM phone is the test device.

```powershell
$adb = "$env:LOCALAPPDATA\Android\Sdk\platform-tools\adb.exe"
& $adb -s <serial> install -r scanner\app\build\outputs\apk\debug\app-debug.apk
& $adb -s <serial> shell am start -n io.github.zoryc.parallax/com.lvonasek.arcore3dscanner.ui.Initializator
```

The activity needs its full class name: the app ID changed, the Java package did not, so the
`/.ui.Initializator` shorthand points to a class that does not exist.

An APK signed with a different key (for example the original GitHub release, or one built on another
PC) cannot be updated in place: `INSTALL_FAILED_UPDATE_INCOMPATIBLE`. Uninstalling resets the app's
settings; scans in `/sdcard/Documents/Parallax/` stay. Parallax installs next to 3D Live Scanner
(`com.lvonasek.arcore3dscanner`), never over it; it cannot read `Documents/3D Live Scanner/`, whose
scans can be copied in with Settings → Import scans from another folder.

After a scan, collect the log without clearing the shared log buffer, and compare the mesh with a
baseline:

```powershell
& $adb -s <serial> logcat -d -v threadtime -T "<MM-DD HH:MM:SS.000 at launch>" > logcat_full.txt
Select-String -Path logcat_full.txt -Pattern "spherical_rectifier" | Measure-Object   # ARCore depth RET_CHECK errors
python tools\mesh_stats.py <baseline>.obj <new>.obj
```

Stability checks (step 3): sample the app's thread count and memory while it runs. The script only
reads `/proc` and `dumpsys`; it never touches the app.

```powershell
powershell -ExecutionPolicy Bypass -File tools\phone_stats.ps1 -Serial <serial> -Count 60 -Interval 5 -Out scans\<timestamp>\stats.csv
```

Columns: PID, threads (`/proc/<pid>/task`), threads named `3dr-worker` (the reconstruction
worker; before 2026-12-23 also 7 threads of Tango3DR, so 8 while scanning), `service-*` threads, TOTAL PSS
in kB. A healthy scan has a flat thread count; a leak shows as a count that grows with every frame.
Crash/ANR check on the log: `Select-String -Path logcat_full.txt -Pattern "FATAL EXCEPTION|Fatal signal|ANR in io.github.zoryc.parallax"`.

`tools/mesh_stats.py` reports triangles, connected components after welding vertices (0.5 mm),
the share of open (boundary) edges, non-manifold edges, area, and a texture-sharpness measure
(variance of the Laplacian over used texels) per texture. Scans go to `scans/<timestamp>/`, which is
not committed.

### Fusion rate, storage and export tools (step 4)

Where files are: the **live dataset** (per-frame `.jpg/.mat/.tms/.pcl/.bin`, `state.txt`, the model
written at save) is in app-specific storage, `/sdcard/Android/data/io.github.zoryc.parallax/files/dataset`
(readable with `adb pull`, deleted on uninstall). Finished models still go to
`/sdcard/Documents/Parallax/<name>.obj/` (see "Saving a scan" below), and "post-process later" datasets to `Documents/Parallax/<name>.dataset/` (before the rename: `Documents/3D Live Scanner`). The old
`Documents/<folder>/dataset` is hidden in the list and deleted when the next scan starts (if this
install can delete it; one created by another install cannot be, and stays hidden).

Forced failures for recovery tests (**debug builds only**, read once per process):

```powershell
& $adb -s <serial> shell setprop debug.scanner.fail rebuild     # the rebuild fails -> model of the live scan + .dataset
& $adb -s <serial> shell setprop debug.scanner.fail texturize   # texturing fails -> untextured model + .dataset
& $adb -s <serial> shell setprop debug.scanner.fail documents   # Documents "not writable" -> storage dialog before a scan
& $adb -s <serial> shell setprop debug.scanner.fail kill12      # the app kills itself before the 12th change of a file while saving
& $adb -s <serial> shell setprop debug.scanner.fail full12      # "storage full" from the 12th change on
& $adb -s <serial> shell setprop debug.scanner.fail "''"        # off
```

Debug properties, read when the app process starts (any build):

```powershell
& $adb -s <serial> shell setprop debug.scanner.dataset documents   # or files; '' = external (default)
& $adb -s <serial> shell setprop debug.scanner.dataset_sync 1      # dataset writes on the frame worker; '' = writer thread
```

Logcat tags: `3DScanJob` (one line per fused frame: stage times; `writer queue` = jobs waiting on the
`3dr-writer` thread), `3DScanDraw` (once per second: fps, CPU time of `OnDrawFrame`, block draws per
frame, blocks in GPU buffers and uploads, pending frames taken/fused/replaced), `3DScanDepth` (step 2).
`3DScanDepth`'s "fused" counts depth frames turned into points on the GL thread, including pending
frames that a newer one replaced; the number of `3DScanJob` lines is the number actually fused.

```powershell
python tools\scan_log_stats.py scans\<t>\logcat.txt        # fusion rate while moving, stage medians, fps
python tools\check_export.py model.glb model.ply --obj model.obj
powershell -ExecutionPolicy Bypass -File tools\export_check\run.ps1 -Serial <serial> -Model <dir>\<name>.obj -Out <dir>\export
```

`scan_log_stats.py` reports, per app process that scanned: seconds with depth motion (at least 1 new
raw depth frame/s at >= 20 fps), the median new and fused frames/s over them, the share of new depth
frames fused, the number of fused frames, the median of each `3DScanJob` stage, the writer queue, JPEG
time and the draw rate. `export_check/run.ps1` compiles the exporter as a command-line tool with the NDK
(after an app build, for the libpng/libjpeg-turbo `.a` files), runs it on the phone in
`/data/local/tmp/export_check` (removed afterwards) and pulls the `.glb`/`.ply`. `check_export.py` checks
their structure (see its docstring); it is not the Khronos glTF validator. To run that one:
`npm install gltf-validator` in a scratch folder, then `validator.validateBytes(new
Uint8Array(fs.readFileSync(file)))` from Node and print `issues.numErrors` / `numWarnings`.

### Depth and camera diagnostics (step 2)

The ARCore back end logs under two tags:

```powershell
& $adb -s <serial> logcat -v time -s 3DScanConfig 3DScanDepth
```

- `3DScanConfig` (once per session): every back-camera config ARCore offers (CPU image size, GPU
  texture size, fps range, camera id), the config in use, depth-mode support, the session config
  (depth mode, focus, plane finding), and for the first colour frame the CPU image size, its
  intrinsics, and an "intrinsics check" line. That line compares where ARCore maps the CPU image's
  principal point and focal length in display NDC with the display projection matrix that
  `Reconstruction::GetCamera` uses. Both must agree for the texture frames to line up.
- `3DScanDepth` (once per second of camera time): frame rate; tracking state and failure reason;
  new raw depth frames per second ("new") and those fused ("fused"); reprojected ("repeat") and
  unavailable frames; smoothed-depth acquisitions; for the last fused frame: depth size, pixels with
  depth ("valid"), pixels at confidence >= 128 ("conf"), fused points ("pts"), hole-filled, outlier
  and range rejects; the smoothed confident-pixel share ("coverage") and new-depth rate ("rate"); camera
  angular and linear speed; the hint shown; colour frames per second taken from the CPU image and
  the time to convert one; the current texture intrinsics (to see how far autofocus moves them).

To try other ARCore configurations without rebuilding (read when a session starts; debuggable or not):

```powershell
& $adb -s <serial> shell setprop debug.scanner.arcfg "depth=raw,focus=fixed,plane=on,cam=-1,cpuimage=0"
& $adb -s <serial> shell setprop debug.scanner.arcfg "''"     # back to the app defaults
```

`depth=off|auto|raw`, `focus=fixed|auto|default`, `plane=on|off`, `cam=<index from the
3DScanConfig list>` or `cam=-1` (ARCore's default config), `cpuimage=0|1` (texture frames from the
GPU readback or the CPU image). App defaults: AUTOMATIC depth (raw depth and confidence are fused),
autofocus, no plane finding, the camera config with the largest CPU image up to 1920 px on the long
side, CPU-image texture frames of 1080 x 1920 (the old "fullHD" size: reconstr.cc and app.cc
expect multiples of 360 x 640).

Each texture frame's `<n>.tms` now holds `timestamp sharpness cx cy fx fy` (older datasets: only
the timestamp). Texturing prefers sharp photos and uses each frame's own intrinsics, because autofocus
moves them (up to 0.45 % between sessions on the S20 FE).

## Emulator

Two scripts in `tools/emulator/` set up the SDK and an ARCore emulator, build the app, and run it.

```powershell
# once: SDK packages, JDK 17, ARCore emulator APK, AVD, scanner/local.properties
powershell -ExecutionPolicy Bypass -File tools\emulator\setup.ps1

# every test run: build, boot the AVD, install ARCore + app, launch, collect evidence
powershell -ExecutionPolicy Bypass -File tools\emulator\run.ps1
```

`run.ps1` options: `-SkipBuild` (reuse the last APK), `-NoWindow` (headless emulator),
`-ColdBoot` (ignore the quick-boot snapshot), `-WaitSeconds 60` (wait longer after launch before
the screenshot), and `-AvdName` / `-SdkRoot` / `-JdkRoot` (override the defaults).

Each run writes these files to `docs/emulator/run-<timestamp>/`:

| File | Content |
|---|---|
| `gradle-build.txt` | full Gradle output |
| `screenshot.png` | `adb exec-out screencap -p` after launch |
| `logcat.txt` | full `adb logcat -d -v threadtime` from the launch onwards |
| `crash-summary.txt` | app PID, resumed activity, crash lines, ARCore-related log lines |

The exit code is 0 when the app process is alive and logcat shows no crash.

## What gets installed

| Item | Version | Where |
|---|---|---|
| JDK | Temurin 17 | `%LOCALAPPDATA%\Android\jdk\jdk-17*` |
| SDK platform | `platforms;android-35` | `%LOCALAPPDATA%\Android\Sdk` |
| Build tools | `build-tools;35.0.0` | 〃 |
| NDK | `ndk;28.2.13676358` (r28c, pinned in `scanner/app/build.gradle`; the app uses ndk-build, so no CMake) | 〃 |
| System image | `system-images;android-33;google_apis_playstore;x86_64` | 〃 |
| ARCore | `Google_Play_Services_for_AR_1.57.0_x86_for_emulator.apk` from the official [arcore-android-sdk releases](https://github.com/google-ar/arcore-android-sdk/releases) | `%LOCALAPPDATA%\Android\3dscanner-cache` |

AVD `arcore_pixel6_api33`: Pixel 6, Android 13 Google Play x86_64, back camera `virtualscene`,
host GPU, 4 GB RAM, 8 GB data partition. This follows
<https://developers.google.com/ar/develop/java/emulator>.

Hardware acceleration: the emulator needs WHPX (Windows Hypervisor Platform) or AEHD.
`emulator -accel-check` must report `usable`. `setup.ps1` prints the result.

### Distribution: GitHub APKs only (no Play Store)

The app is shipped as an APK on GitHub releases, and users sideload it. Test it the same way:
`run.ps1` installs with `adb install -r -g <apk>`, which is the same path a user's
"install unknown app" takes, minus the confirmation dialog.

Because there is no Play Store listing, nothing installs **Google Play Services for AR** for the user automatically.
The app declares `com.google.ar.core` as `optional`. It picks the AR back end with
`ArCoreApk.checkAvailability` (`Compatibility.shouldUseHuawei`): ARCore on every phone ARCore supports,
whether or not the Play Store is installed; Huawei AR Engine only on phones without ARCore support that
are Huawei/Honor or have the AR Engine service. On start (and when a scan is started) it calls
`ArCoreApk.requestInstall()`. If ARCore cannot be installed or updated that way (no Play Store, or the
user declined), a dialog says whether ARCore is missing or too old and links to Google's ARCore APK on
GitHub and to the supported-devices list. Cases to test on the emulator:

| Case | How to set it up | Expected |
|---|---|---|
| ARCore present | default `run.ps1` (installs the 1.57.0 emulator APK) | camera feed + scanning UI |
| ARCore missing | `adb -s <emulator> uninstall com.google.ar.core`, then `run.ps1 -SkipBuild` | install prompt; if that fails, the "ARCore missing" dialog; no crash |
| ARCore too old | install an older `Google_Play_Services_for_AR_*_x86_for_emulator.apk` with `adb install -r -d` | update prompt; if that fails, the "too old" dialog; no crash |

`run.ps1` reinstalls ARCore when it is missing, so for the "missing" case uninstall it *after*
`run.ps1` has installed the app, then relaunch with
`adb -s <emulator> shell am start -n io.github.zoryc.parallax/com.lvonasek.arcore3dscanner.ui.Initializator`.

## Using the virtual scene

In the emulator window, hold **Alt** (or **Option**) and use **W A S D Q E** plus the mouse to move the
virtual camera through the scene. Extended controls (`...`) → *Camera* lets you swap the
wall/table images.

## Limits of emulator testing

- **No real depth.** The VirtualScene camera renders a synthetic room. ARCore's depth-from-motion
  runs on those rendered frames, so its quality says little about a real phone camera.
  The target phones have no LiDAR/ToF, so depth-from-motion (`AR_DEPTH_MODE_AUTOMATIC`) is
  the path that matters. The emulator can only show that the code path runs, not how well it reconstructs.
- **Performance is not representative.** The emulator is x86_64 on a desktop CPU/GPU.
  See the ABI note below. Frame rate, thermal throttling and memory pressure all differ from a phone.
- **ARM-only native code.** See "Results / known issues" below.
- Motion sensors are simulated, and the IMU noise and camera rolling shutter of real phones are absent.

## Results / known issues

Status on 2026-12-04 (Windows 11, i5-11400F):

- **Build:** debug and release APKs build with `tools\build.ps1`; 16 KB check 9/9 on both;
  `lintDebug` 0 errors.
- **Emulator smoke test: not run.** The user paused it.
- **ARM-only native code:** the prebuilt OpenCV `.a`
  files and Huawei AR Engine exist only for `arm64-v8a`/`armeabi-v7a`, and the ARCore emulator APK ships
  only `x86`/`x86_64` `libarcore_c.so`. Expect ARCore session creation to fail in the x86_64 emulator
  even if the app launches; use the emulator for UI, file and sideload flows, and a real phone for
  scanning. `arcore.cc` now logs a failed `ArSession_create`, but the native code still does not stop
  when it fails.

### Phone test, 2026-12-06 (Samsung S20 FE SM-G781W, Android 13, no ToF, ARCore APK 1.57)

Debug build of the step 1 branch, one camera-only scan, compared with the scan made on 2026-12-04 with
the original 2022 GitHub release (ARCore SDK 1.31, private depth mode 4):

| | 2026-12-04 (old) | 2026-12-06 (step 1) |
|---|---|---|
| triangles | 25,553 | 65,190 |
| components after 0.5 mm weld (largest share) | 3 (98.9 %) | 4 (98.1 %) |
| open-edge share | 6.39 % | 4.51 % |
| area / bbox (m) | 14.3 m² / 2.6 × 2.5 × 3.4 | 36.9 m² / 4.0 × 2.9 × 6.0 |
| texture lap_var mean (sharpness) | 525 | 677 |
| `spherical_rectifier.cc:161` RET_CHECK | 217 in 25 s (8.6/s) | 458 in 69 s (6.7/s) |

- App starts, `ArCoreApk` reports `SUPPORTED_INSTALLED`, the ARCore path is used, the scan saves. The
  process restarts between screens are the app's own `System.exit(0)` calls (same pattern as the old
  release).
- **The RET_CHECK errors are not fixed.** They come at about the same rate per second with
  `AR_DEPTH_MODE_AUTOMATIC` as with the old private mode 4, so the private mode was not their cause.
  The message is `options_.unrectified_camera_model_type == Spherical` inside ARCore's motion-stereo
  depth; it belongs to the depth pipeline (step 2).
- The second scan covers a 2.6× larger area, so the geometry and texture numbers are not a like-for-like
  comparison; they show no regression, not an improvement.
- A 363-byte `null.png` appeared in `Documents/3D Live Scanner/` after the scan (not seen with the old
  release). Cause found in step 3 (see below): opening a model folder from an earlier install.
- USB to this phone drops often (Windows loses the device); `adb pull` may need retries.

### Phone test, 2026-12-06: step 2 (camera-only depth and texture), S20 FE

Measured with 6fe398c, whose texture frames were 1008 × 2154; since the review fixes they are
1080 × 1920 (same CPU image, x upsampled 1.2× instead of 1.12×, y 1:1). Same phone, debug builds, one fixed scene (a desk corner), scanned about a minute each, slowly, in
the same light, saved with the default settings ("realtime", 2 cm). Scans and logcats are in
`scans/<timestamp>/` (not committed).

| | baseline: step 1 build 31472e1 | step 2 build 6fe398c |
|---|---|---|
| scan | `20261206_050115_baseline` | `20261206_054941_step2` |
| scan length (first to last depth error) | 61 s | 73 s |
| triangles | 23,636 | 39,246 |
| components after 0.5 mm weld (largest share) | 3 (84.4 %) | 6 (88.4 %) |
| open-edge share | 7.91 % | 7.89 % |
| area / bbox (m) | 13.2 m² / 2.85 × 2.20 × 3.53 | 21.5 m² / 3.67 × 2.80 × 3.64 |
| texture `lap_var` mean (sharpness) | 360 | 471 (+31 %) |
| texture `grad_mean` | 2.34 | 2.89 (+24 %) |
| texture frames | 360 × 640 GPU readback, JPEG 85 | 1008 × 2154 from the 1920 × 1080 CPU image, JPEG 95 |
| frames used for texturing | all | 69 of 77 (8 blurred frames left out) |
| `spherical_rectifier.cc:161` RET_CHECK | 312 (5.1/s) | 404 (5.5/s) |
| new raw depth frames / fused frames | not logged | 5.8/s / 1.0/s (median) |
| raw depth per fused frame (160 × 90) | not logged | 13,986 with depth, 6,988 at confidence ≥ 128, 12,166 points fused (3,505 hole-filled from smoothed depth, 136 outliers removed) |
| frame rate | not logged | 26 fps median (colour conversion 47 ms per fused frame, -O0 debug) |

Caveats: the step 2 scan covered 1.6× the area, so the same four 2048 px texture atlases hold
fewer texels per m² (this works against the step 2 sharpness numbers). Timings are from debug
(-O0) builds and depend on the phone's temperature: in a scan at thermal status 1 the same code
took 3–4× longer (colour 160 ms, JPEG 570 ms per frame). Release-build timings were not measured.
Side-by-side atlases: `scans/texture_compare_baseline_vs_step2.png`.

**ARCore depth errors (`spherical_rectifier.cc:161 ... Only kUnrectifiedOriginal is supported for
ComputeDisparity`).** Six 35-second sessions on the same desk with `debug.scanner.arcfg`
(logs in `scans/20261206_arcfg/`):

| config | RET_CHECK/s | new raw depth/s | confident pixels (median) |
|---|---|---|---|
| app defaults (AUTOMATIC, autofocus, no planes, 1920 × 1080 CPU image) | 8.0 | 8.7 | 8,204 |
| minimal: AUTOMATIC, ARCore's default camera config (640 × 480 CPU), default focus, planes on, GPU texture frames | 7.8 | 8.7 | 7,635 |
| RAW_DEPTH_ONLY | 5.5 | 5.3 | 4,516 |
| depth off | 0 | 0 | 0 |
| 640 × 480 CPU image | 5.6 | 5.0 | 6,825 |
| fixed focus | 4.1 | 3.9 | 7,078 |

The error appears once per new depth-from-motion frame in every depth mode, camera config, focus
mode and plane setting, and never with depth off. It comes from ARCore's motion-stereo code on
this phone (an unrectified pinhole camera model where ComputeDisparity expects the original
model), not from anything the app configures. Depth still arrives: about 93 % of the 160 × 90
raw pixels have depth and about half reach confidence 128. The log line can be ignored; its rate
is a free counter of ARCore's depth updates. The private depth mode 4, the SDK version (step 1),
the CPU image size, autofocus and plane finding are all ruled out.

Other measurements:
- The raw-depth timestamp changes only with motion: with the phone moving, 4–9 new depth frames
  per second (ARCore documents about 10); held still, the same timestamp repeats. In one session
  before tracking had settled it changed on every frame (30/s), so fusion is also capped at one
  frame per 100 ms.
- Intrinsics check (first colour frame): the CPU image's principal point maps to NDC
  (0.0190, -0.0121), the same as the projection matrix, and one focal length to 1.5171 / 3.2459
  NDC vs P11 1.5171 / P00 3.2478, so the display projection describes the CPU-image texture
  frames. With autofocus fx moved between 1456 and 1460 px across sessions; the projection is
  read every frame.
- The back-projection with texture intrinsics and the physical camera pose lands 5–11 mm from the
  old display-projection method at 1 m (the old method measured along the ray from the near plane).
- Fixed focus produced fewer new depth frames than autofocus in these short runs (3.9 vs 8.7/s),
  but motion was not controlled between runs, so this is not conclusive.
- The scanning hint was shown for 12 of 73 s in the step 2 scan ("little depth" 10 s, "too fast" 2 s).

### Step 3 "stability" (branch `claude/step3-stability-bcf86c`)

What changed (details in the commit messages):

- **Threading.** One persistent reconstruction thread `3dr-worker` (`common/thread/worker.h`) instead
  of a new pthread per frame; the frame lock `Reconstruction::binder_` is an `oc::FrameToken` (binary
  semaphore) that the GL thread takes and the worker gives back, instead of a `std::mutex` unlocked on
  another thread (undefined behaviour). Pose correction no longer leaks a thread per frame. When the
  worker is busy the GL thread still skips the frame without waiting.
- **Errors.** `exit(EXIT_SUCCESS)` in `common/tango/scan.cc` and `common/thread/reconstr.cc` became
  `oc::Errors::Report` (`common/thread/errors.h`): logged with tag `arcore_app`, shown in the status
  line for 10 s as `ERROR <call> (<code>)`, readable once from Java with `JNI.takeError()`. After
  save/post-processing, `Service` stores it and FileManager shows it as a toast. Still exiting:
  `common/tango/texturize.cc` and `common/gl/renderer.cc:90` (step 2's files).
- **Deliberate process restarts.** `System.exit(0)` between screens is kept: all native state lives in
  `static oc::App app` (app.cc), so every job and every closed viewer ends the process. What is left to do is
  not in the preferences any more (since 2026-12-23): each unfinished scan has its own folder with a marker
  file (`ScanStore`, see "Saving a scan"), and `FileManager.proceed` goes on with it. Sites: `Service.restart`
  (end of a job, Cancel), `Main` (Back, and pause in viewer mode; not while a model is being made or saved),
  `Initializator`, `AbstractActivity.getPath` (after migration). Removing them needs a native `App::Reset()` first.
- **libpng 1.6.59** (was 1.6.15, CVE-2015-8126). Check: `Select-String third_party\libpng\png.h -Pattern
  'PNG_LIBPNG_VER_STRING "'` gives `1.6.59`; `lib3dscanner.so` contains `libpng version 1.6.59` and
  `png_init_filter_functions_neon`. Built from source with the NEON code on arm64. libjpeg-turbo now
  uses its arm64 NEON code (`JSIMD_FORCENONE=1` turns it off).
- **Image I/O** (`common/data/image.cc`): correct extension check (any case), PNG through libpng's
  simplified API (all colour types, no overflow), every file/codec call checked, unreadable images
  become a 1x1 magenta placeholder, no shared globals.
- **Delaunay:** the bundled copy is the 2018/2019 MIT code (see `third_party/delaunay/README.md`).
- **Post-processing service:** foreground service of type `dataSync` with a notification;
  `START_NOT_STICKY`.
- **Storage (minimum for targetSdk 35):** READ/WRITE_EXTERNAL_STORAGE limited to API <= 29, and
  WRITE requested at run time on Android 8-10 (was never requested). Not done: moving `dataset/` to
  app-specific storage and exporting models through MediaStore/SAF (see below).
- `Compatibility.getArCoreAvailability` never sleeps on the UI thread (`checkArCoreAvailabilityAsync`).
- `null.png`: opening a model folder written by an earlier install (unreadable under scoped storage,
  EACCES) made the thumbnail code write a blank `null.png`; it now skips the thumbnail.

Phone test, 2026-12-06 05:11-05:20 (S20 FE, debug build at a819f18; evidence in
`scans/20261206_0511-step3/`, see its RESULTS.md):

| | Result |
|---|---|
| crashes / ANRs | none (0 `FATAL EXCEPTION`, `Fatal signal`, `ANR in`) |
| scan -> save -> post-process -> open | OK; post-processing 13 s in the foreground service (notification posted/removed); 101,130-vertex model opens with correct textures |
| threads while scanning (2 min, 6 pause/record toggles, Home) | 88-93, flat |
| threads over 3 clear + rescan cycles in one process | 87-90 |
| `3dr-worker` threads | 8 (1 worker + Tango3DR's pool of 7), constant |
| PSS while scanning | 365-447 MB; 391-412 MB over the rescan cycles (no growth) |
| null.png repro | fixed (log "No thumbnail ... no readable mtllib", file untouched) |

Known issues left:

- `libEGL: call to OpenGL ES API with no current context` comes from ARCore (`ArSession_pause` on the
  UI thread in `Main.onPause`) and from Tango3DR texturing in the post-processing thread (inside
  `TangoTexturize::Process`). Both are harmless; the first goes away if Main pauses AR on the GL thread.
- Models written by another install (another signature, or the old release) cannot be read on
  Android 11+ (EACCES): the app shows its "Android bug" dialog. Reading them needs the Storage Access
  Framework (the user picks the folder once).
- Not tested on the phone: backgrounding *during* post-processing (the service is in the foreground
  state, so it should survive), a native Tango3DR error, the release APK.
- PNG texture loading in the debug build: about 0.55 s per 2048x2048 texture (old reader about 0.28 s);
  not measured in a release build.

### Phone test, 2026-12-06: step 2 + step 3 merged, S20 FE

Merge `b00ff06` plus `8a8aac3` (app.cc: CPU colour only for fused frames, no 10 s frame drop,
ArFrame timestamps), `38b05cb` (frame-job timing) and `9c8d0c3` (fewer dataset files per frame).
Evidence in `scans/20261206_merged/` and `scans/20261206_merged_rate/`.

**Fused-frame rate.** Each fused frame is one job on the `3dr-worker` thread; the GL thread only
offers a new frame when the worker is free (FrameToken). Per-stage times (`3DScanJob`), release build:

| | 38b05cb | 9c8d0c3 |
|---|---|---|
| job total (median) | 330 ms | 306 ms |
| texture frame (JPEG 1080 × 1920 q95 + pose/state/timestamp files) | 192 ms (JPEG 72) | 131 ms |
| preview + merge / point-cloud file / Retango / Tango3DR | 58 / 31 / 28 / 24 ms | 58 / 29 / 44 / 40 ms |
| new raw depth frames/s while moving (median) | 7.7 | 7.7 |
| fused frames/s while moving (median) | 1.9 | 2.9 |

The limit is the worker, and most of its time is file I/O: about 25 ms per file created in the dataset
on shared storage (`/sdcard/Documents/3D Live Scanner/dataset`), 7 files per frame after `9c8d0c3`
(was 10). Not the pose-difference check, not the 100 ms throttle (at most 10/s), not the GL thread
(30 fps, colour conversion 17–29 ms in release). In the -O0 debug build the job takes ~500 ms and
about 1.9 frames/s are fused (step 2 alone: 1.0/s). The next step would be the live dataset in
app-private storage (`getFilesDir()`), or writing the texture frames on a second thread.

**Desk-corner scan (debug 9c8d0c3), compared with the earlier ones:**

| | baseline 050115 | step 2 054941 | merged 062511 |
|---|---|---|---|
| triangles | 23,636 | 39,246 | 28,625 |
| components (largest share) | 3 (84.4 %) | 6 (88.4 %) | 6 (92.0 %) |
| open-edge share | 7.91 % | 7.89 % | 7.32 % |
| area | 13.2 m² | 21.5 m² | 16.3 m² |
| texture `lap_var` / `grad_mean` | 360 / 2.34 | 471 / 2.89 | 395 / 2.68 |
| texture frames | 360 × 640 | 1008 × 2154 | 1080 × 1920 (66 of 69 used) |
| fused frames/s while moving | not logged | 1.0 | 1.9 |
| RET_CHECK/s | 5.1 | 5.5 | 8.0 |

The merged scan is the second attempt in that session (the first was ended with Back after 30 s, the
app's normal System.exit); it ran 49 s. No hint was shown. The texture intrinsics did not change
during the scan (fx 1459.4, fy 1450.6, cx 971.3, cy 533.0 every second).

**Step 3 behaviours on the merged build:**
- No crash in four app processes (scan, viewer, post-processing, file manager).
- Threads during a 95 s scan (`tools\phone_stats.ps1`, `stats_scan2.csv`): 89–91, flat; memory
  380–485 MB PSS. 8 threads are named `3dr-worker`: Tango3DR's parallel-integration threads are
  started from the worker thread and inherit its name (Linux copies the creator's thread name); the
  count stays at 8.
- Cold start with the camera permission revoked (`pm revoke ... CAMERA`): the system permission
  dialog appears over the file manager; after "allow" the model list loads. No crash.


### Step 4 "speed, storage, exits, export" (branch `claude/step4-speed-911dab`)

What changed (details in the commit messages):

- **Live dataset in app-specific storage** (`8ce4641`): `getExternalFilesDir(null)/dataset` instead of
  `Documents/3D Live Scanner/dataset`; finished models are moved to Documents with `IO.move` (copy +
  delete across mounts). See "Fusion rate, storage and export tools" above.
- **Asynchronous dataset writes** (`9d42194`, review P3): one `3dr-writer` thread writes the per-frame
  files (JPEG encode included) from copies; readers flush first. Also: Undo fuses every frame with its own
  `.tms` intrinsics (scaled to the 1/3 image); `ARCoreService::kMaxPoseDiff` is the one pose-difference
  threshold; the last native `exit()` calls (`tango/texturize.cc`, `gl/renderer.cc`) report through
  `oc::Errors` and return false (`grep -rn "exit(" common scanner/app/src/main/jni` finds none).
- **VBOs per grid block** (`f64cf58`, P1); the P2 `const&` accessors came in step 3.
- **Depth that arrives while the worker is busy is kept** (`a1eb0ae`): one pending frame on the GL
  thread; `ArSession_update` outside `render_mutex_` (new `ar_mutex_`); Retango without `render_mutex_`.
- **Export** (`21b5436`, R15): model Share menu > "glTF binary (.glb)" / "PLY binary (.ply)", written
  into the model's folder in Documents. Mesh decimation (meshoptimizer) is not done (deferred; it would
  be vendored under `third_party/` with its MIT licence and built from source with the 16 KB flags).
- **Review fixes** (`cb895bc`): a failed texturing saves the untextured model plus the scan as a
  `.dataset`; moves into Documents are all-or-nothing, and a scan that cannot be saved is kept in app
  storage (`unsaved_<time>/` with a `.unsaved` marker) and saved again when the file list opens; Documents
  write access is checked before a scan; pose correction turns itself off without an FBO; dataset write
  errors are reported; Undo/texturing skip frames without a pose; PLY colours of JPEG textures; exports
  left out of share zips; `BlockBuffers::Reset` on a new EGL context.

Build: debug and release, 16 KB check 18/18, `lintDebug` 0 errors / 219 warnings (as before).

#### Phone test, 2026-12-06 16:18-17:20 (S20 FE, release builds; evidence in `scans/20261206_step4/`)

Fusion rate, release builds, desk corner scanned the same way (`tools/scan_log_stats.py`, seconds with
depth motion; "share" = fused / new raw depth frames over those seconds):

| run | build / setting | new depth/s | fused/s | share | job median | texture-frame stage | JPEG |
|---|---|---|---|---|---|---|---|
| baseline desk scan | 0f87e3b (step 2+3 merged) | 8.0 | 2.9 | 32 % | 306 ms | 151 ms | 78 ms |
| rate run | f64cf58, `dataset=documents`, `dataset_sync=1` | 5.8 | 2.0 | 30 % | 264 ms | 132 ms | 68 ms |
| rate run | f64cf58, external storage, sync writes | 7.7 | 4.8 | 56 % | 104 ms | 43 ms | 37 ms |
| rate run | f64cf58, internal `filesDir`, sync writes | 8.3 | 3.9 | 42 % | 159 ms | 42 ms | 36 ms |
| desk scan | f64cf58 (external, async writes) | 7.6 | 4.8 | 63 % | 95 ms | 5 ms | 50 ms (writer) |
| rate run | a1eb0ae (+ pending frame, shorter locks) | 7.9 | 6.8 | 81 % | 30 ms | 2 ms | 38 ms (writer) |
| **desk scan** | **21b5436 (final)** | **7.7** | **6.8** | **84 %** | **39 ms** | 3 ms | 38 ms (writer) |
| long scan, 2 min | 21b5436 | 7.5 | 6.8 | 85 % | 48 ms | 2 ms | 39 ms (writer) |

- Storage: a dataset file costs about 25 ms in Documents and under 1 ms in either app-specific
  location (point-cloud stage 30-36 ms -> 1 ms; texture-frame stage minus JPEG 64-73 ms -> 6 ms).
  External and internal app storage cost the same; the difference in their job totals is in the
  Tango3DR and merge stages (scene size and lock waits, not I/O). External storage is the default
  because `adb pull` can read it.
- The remaining job is almost only `Tango3DR_update` (33-41 ms median). The other 15 % of new depth
  frames are mostly ones that ARCore reports less than 100 ms after the last fused one (the
  `kMinFusedIntervalNs` throttle). 3DScanJob lines per scan: 184 (baseline, 73 s) -> 287 (final, 46 s).
- Writer queue: median 5 jobs (one frame), at most 10 of 16; the frame worker never waited for it long
  (texture-frame stage 2-5 ms).

Desk corner models (`tools/mesh_stats.py`, `mesh_stats.txt`; the merged scan is the debug build
from "step 2 + step 3 merged"):

| | merged 062511 (debug) | baseline 162110 | f64cf58 162432 | final 170946 | long 171954 |
|---|---|---|---|---|---|
| triangles | 28,625 | 32,365 | 30,325 | 37,601 | 109,396 |
| components (largest share) | 6 (92.0 %) | 1 (100 %) | 3 (97.2 %) | 4 (97.0 %) | 8 (96.0 %) |
| open-edge share | 7.32 % | 4.86 % | 4.98 % | 5.69 % | 3.60 % |
| area | 16.3 m² | 18.6 m² | 16.9 m² | 20.8 m² | 62.7 m² |
| texture `lap_var` / `grad_mean` | 395 / 2.68 | 347 / 2.62 | 381 / 2.46 | 351 / 2.24 | 475 / 3.11 |
| texture frames used | 66 of 69 | 167 of 184 | 227 of 251 | 274 of 287 | 634 of 680 |
| post-processing (texturing) | | 40 s | 61 s | 47 s | 141 s |

The final scan covered 12 % more area than the baseline; geometry and texture sharpness are in the
same range (no regression, no clear gain: more frames per area do not sharpen the four 2048 px atlases
on their own). Texturing time grows with the number of frames.

Rendering (`3DScanDraw` / `3DScanDepth` fps, scanning seconds):

| | median fps | 10th percentile | seconds >= 27 fps |
|---|---|---|---|
| baseline desk scan | 29.0 | 27.1 | 92 % |
| final desk scan | 29.2 | 27.1 | 91 % |
| long scan (206 blocks, 109k triangles) | 29.0 | 25.2 | 83 % |

The scan is drawn from GPU buffers (uploads only for changed blocks, e.g. 3 MB/s while blocks change,
0 otherwise). The dips in the long scan (12 seconds below 25 fps, each with one frame of 120-660 ms) come with the
higher fusion rate: each fused frame converts the CPU camera image on the GL thread (about 20 ms), now
6.8 times per second instead of 2.9. Moving that conversion off the GL thread is the next step for a
steady 30 fps.

Other checks:
- No crash, ANR or native error in any run.
- Threads while scanning: 90-91 (baseline) and 86-92 (step 4) flat, including a 2-minute scan; one more
  thread (`3dr-writer`); `3dr-worker` 8 as before. PSS 331-434 MB while scanning.
- Storage: the new scans appear in `Documents/3D Live Scanner/<name>.obj/`; the baseline model saved
  with the old build appears in the list of the new build; an older model (062511, 85,875 vertices)
  opens with its textures.
- Export through the UI: `20261206_170946.glb` (10.6 MB, 4 primitives, 37,601 triangles, 4 PNG
  textures) and `.ply` (1.0 MB, 20,288 vertices) in the model folder; `tools/check_export.py`: all
  checks pass, triangle count and bounding box equal to the OBJ. Khronos glTF validator
  (npm `gltf-validator` 2.0.0-dev.3.10, `validateBytes`) on this file and on the baseline model's
  `.glb`: 0 errors, 0 warnings, 0 infos, 0 hints (`export_ui/gltf_validator.json`,
  `export_check/gltf_validator.json`). Not opened in Blender here.
- A legacy `Documents/3D Live Scanner/dataset` created by another install cannot be deleted by this
  one (only its own files are visible to it); it stays hidden in the list.

#### Retest of the review fixes, 2026-12-06 17:56-18:09 (S20 FE, debug build cb895bc)

Evidence in `scans/20261206_step4_fixes/` (logcats per check; props cleared afterwards).

| check | forced with | result |
|---|---|---|
| texturing fails | `debug.scanner.fail texturize`, 20 s scan, Save | `ERROR debug.scanner.fail texturize`; untextured `20261206_175835.obj` saved and opened (32,568 vertices); scan kept as `20261206_175835.dataset` (274 files, 7 s to copy); "Texturing failed" + native error toasts |
| move into Documents fails | `debug.scanner.fail move`, two scans saved | nothing written to Documents (files moved so far moved back); both kept as `files/unsaved_20261206_180211` / `_180513`; "could not be saved" toast; retries while the failure was on failed and kept them |
| ... then the failure is off | prop cleared, app restarted | both saved on the first list refresh as `20261206_180211.obj` / `20261206_180513.obj` (textures included), the kept copies deleted |
| Documents not writable | `debug.scanner.fail documents`, + > scan | storage dialog instead of the camera; no dataset created |

No crash or ANR in any of them. Desktop check of an exported `.glb` (`20261206_170946.glb`): three.js r160
`GLTFLoader` in a browser loads it (4 meshes, 37,601 triangles, 4 textured `MeshBasicMaterial`s, i.e.
`KHR_materials_unlit` honoured, 3.94 x 2.54 x 3.98 m) and shows the textured desk corner
(`glb_threejs_view.jpg`, viewer page `glb_threejs_viewer.html`). Blender is not installed here.

### Step 5: optional AI depth after the scan (branch `claude/step5-ai-depth-c38317`)

"Enhance with AI depth" (Settings → Indoor/outdoor scanning → Scanning postprocess → AI depth, **off
by default**) rebuilds a saved scan from its dataset with Depth Anything V2 Small filling the gaps of
ARCore's depth, then textures it as usual. Live scanning is unchanged; with the switch off nothing of
it runs (no ML library is loaded). Models, conversion, benchmarks and licences: `tools/ml/README.md`.

How it works now (`common/postproc/rebuild.cc`, called through `ml/AiDepth.rebuild`): the model after a scan is always made by
our own engine in two passes. The first pass fuses ARCore's depth only. With AI depth on, the second pass adds the AI's points
(`common/ml/ai_points.cc`) to every frame:

- The model runs on `<n>.jpg` (518 × 294, LiteRT GPU, FP16). It gives relative depth, which is fitted to the frame's confident
  ARCore points (`<n>.pcl`) and those of 2 frames on each side.
- A poor fit (under 300 samples, under 50 % within 5 %, or a median error over 6 %) gives the frame no AI depth.
- A local correction follows (median ARCore/AI ratio per 135 px cell).
- AI points are used only where ARCore has no confident depth (with one cell of margin), within 20 cells of ARCore depth, 0.3 to
  4 m away, inside the fitted depth range and not at depth edges. They count 0.3 (ARCore 0.5 to 1).

If the AI fails, or Back or Cancel is pressed during it, the model is made without it. After the AI part, Back does not skip anything
any more and "AI depth" disappears from the screen. Logcat: `adb logcat -s 3DScanAI` (per frame: inference ms, fit, samples, error,
AI points and why cells were left out); totals: `Rebuild: AI depth ...`.

**The tests in this section were made on 2026-12-06 with the first version**, which fused the AI's points with Tango3DR. Speed, model file and
download are still the same; shapes and times now: "Our own engine makes the model after a scan" below.

Model file: downloaded from the GitHub release (`ModelInfo.RELEASE_URL`,
`https://github.com/Zoryc/Parallax/releases/download/models-v1/`; SHA-256 checked) into `getFilesDir()/ml/`, or placed by hand:

```powershell
& $adb -s <serial> push da2s_518x294_fp32.tflite /sdcard/Android/data/io.github.zoryc.parallax/files/ml/
```

To compare AI off and on, process the same dataset twice: start a scan with "Capture a dataset", then
tap the `.dataset` in the file list → "Export as 3D model", once with the switch off and once on.
`tools/ml/compare_meshes.py off.obj on.obj --png out.png` shows where the models differ.

**Phone test, 2026-12-06, S20 FE, release builds** (`318078d` for the exports and the scan, `d4f7e99`
= `318078d` + the network-permission fix for the download UI; evidence in `scans/20261206_step5/`):

| | desk off | desk on | wall/thin off | wall/thin on |
|---|---|---|---|---|
| dataset | `20261206_175835` (67 frames) | same | `20261206_184630` (135 frames) | same |
| triangles | 10,644 | 12,642 (+19 %) | 35,783 | 41,419 (+16 %) |
| components (largest share) | 1 (100 %) | 4 (93.2 %) | 3 (94.4 %) | 3 (90.7 %) |
| open-edge share | 5.13 % | 6.61 % | 4.96 % | 5.37 % |
| non-manifold edges | 0 | 3 | 0 | 1 |
| area | 6.08 m² | 7.16 m² | 20.91 m² | 24.10 m² |
| area of "on" > 5 cm from "off" (new) / 1–5 cm / < 1 cm | | 1.21 / 1.09 / 4.86 m² | | 3.36 / 5.02 / 15.72 m² |
| area of "off" missing in "on" (> 5 cm) | | 0.27 m² | | 0.73 m² |
| texture `lap_var` / `grad_mean` | 270 / 2.25 | 222 / 1.79 (4th atlas nearly empty: 17); first three 290 / 2.29 | 459 / 2.89 | 486 / 2.92 |
| AI frames fitted / rejected | | 56 / 11 | | 124 / 11 |
| AI points / ARCore points | | 153,014 / 866,981 (18 %) | | 455,995 / 1,560,528 (29 %) |
| inference per frame (in the app) | | 250 ms mean (223–328) | | 242 ms mean |
| processing (AR session start → texturing done) | 25.4 s | 44.7 s (AI 24.5 s, texture 16.2 s) | 44.9 s | 79.9 s (AI 44.4 s, texture 28.2 s) |
| PSS during the AI step / texturing peak | | 371–386 MB / 1,037 MB | | 359–364 MB / 1,096 MB (off: 1,121 MB) |
| AP temperature during the AI step | | 36.1 → 39.7 °C | | 36.4 → 40.8 °C |

- The AI-on models cover more: holes in the wall/desk surfaces and their borders are filled
  (`compare_desk.png`, `compare_wall.png`), with a few more small pieces and slightly more open edges.
  The 1–5 cm band is probably the re-fused surface moving within one 2 cm voxel where AI points
  border ARCore points (not verified); whether any of it is a second, offset layer needs a look at the models
  (`desk_off/`, `desk_on/`, `wall_off/`, `wall_on/`).
- Texture sharpness is unchanged (same frames; the extra desk atlas holds the new geometry).
- Inference took about 240 ms per frame in these runs against 100 ms in the stand-alone benchmark.
  Cause (found in review, fixed in `d452a3e`): LiteRT used its OpenGL backend (`LITERT_OPENGL` in the
  tflite log) because apps targeting Android 12+ may load the vendor `libOpenCL.so` only when the
  manifest declares `<uses-native-library android:name="libOpenCL.so" android:required="false"/>`.
  With it (release `b6ddbbc`, wall dataset again): `LITERT_CL`, **101–102 ms median per frame**
  (96–104), AI step **31.1 s** instead of 44.4 s, same result (124 fits, 455,990 AI points).
- **AI off costs nothing:** with the switch off, no `3DScanAI` line and no LiteRT load in the
  log for a live scan (`20261206_184409`, 160 fused frames in 60 s: 28.8 fps, 7.4 new depth frames/s,
  2.6 fused frames/s, frame job median 294 ms, PSS 390–420 MB, threads 81–93; step 2+3 merged build:
  2.9 fused/s, 306 ms) or for the AI-off exports. "Initialized TensorFlow Lite runtime" in the app
  process comes from ARCore's own session creation (`session_create_implementation_shared.cc`) and is
  in every log back to the original 2022 release.
- Download UI (model hidden): switching AI depth on offers the 98 MB download; with the placeholder
  URL it fails, shows how to install the model by hand and the switch stays off; "AI depth model"
  shows "Not downloaded".
- Skipping the AI step (review fix `d452a3e`): during post-processing the file list is on screen;
  its Back and Cancel now stop only the AI step. Phone test: Back at frame 10 of 135 → "AI depth
  skipped" toast, `3DScanAI: AI depth rebuild: cancelled at frame 10`, then the ARCore-only model was
  textured and saved as usual (`logcat_back_skip.txt`).
- No crash or ANR in any of these runs.

Found while testing (storage, step 4's area): `Documents/3D Live Scanner/dataset/` contained
`upload.scan.zip` from the original install (2026-12-04). Under scoped storage the app cannot rename
or delete a folder holding another install's file (MediaProvider: "Calling package doesn't have
write permission to rename one or more files"), so "Capture a dataset" did not save the `.dataset`
and the working folder was never cleared; it worked after the zip was moved out
(`Documents/3D Live Scanner/upload_20261204.scan.zip`). Step 4's move of the dataset to
app-specific storage avoids it.

### Steps 4 + 5 merged (branch `claude/merge-4-5-2a6021`)

Merge `7efd26b` (resolutions in its message), then `ac306ed` (the AI rebuild reads the dataset like
step 4's Undo: `ReadFrameInfo`, per-frame calibration, frames without pose skipped), `4d31920` (a frame
without `.pcl` gives an empty cloud, reported, left out of Undo and the AI rebuild), `c4b97b1` (the
progress event under a lock), `0474eae` + `714fe78` (Exporter: an overwritten model is set aside and
restored if the save fails). Build: debug and release, 16 KB check 11/11 per APK, `lintDebug` 0 errors /
221 warnings. The Exporter overwrite paths were checked on the JVM with stubs (failing and succeeding
overwrite of an `.obj` with textures, a `.ply`, an untextured model with the same `model.mtl`, and an
old model folder).

#### Phone test, 2026-12-06 20:11 - 2026-12-07 21:14 (S20 FE, evidence in `scans/20261206_merged45/`)

Release `0474eae` for check 1, release `714fe78` for checks 2, 3, 5, 6, 7, debug `714fe78` for
check 4 (the two builds differ only in `Exporter.java`). The AI model was put at the download location
`getFilesDir()/ml/` (SHA-256 `63fcd214...`), as the app's data had been cleared at 20:01 (see check 6).

| check | result |
|---|---|
| 1. live desk scan, AI depth off (`logcat_check1_ai_off.txt`) | 48 s moving: new depth 5.7/s, fused 4.3/s, **share 82 %** (step 4: 84 %), job median 46 ms; fps median 29.7, p10 27.3, 91 % of seconds >= 27 (step 4: 29.2 / 27.1 / 91 %); threads 89-92 flat (8 `3dr-worker`); no `3DScanAI` or LiteRT line. ARCore delivered fewer new depth frames in this run (5.7/s over the moving seconds; 7.7/s in step 4's run and in check 2 of this build), so fused/s is lower; the share of new frames fused is the pipeline's own measure |
| 2. desk scan saved with AI depth on (`logcat_check2_ai_on.txt`) | live: new 7.7/s, fused 6.8/s, share 80 %, 29.2 fps; AI step: `LITERT_CL` (709/709 nodes), model from `files/ml/`, 146 frames, 105 fitted, **103 ms median inference** (101-142), 28.6 s; texturing 30 s, OK; live dataset empty afterwards (no `model_ai.*`) |
| 3. Back during the AI step (`logcat_check3_back.txt`) | "AI depth skipped" toast, "cancelled at frame 11", the ARCore-only `model.obj` textured (140 of 145 frames) and saved: 30,365 triangles, 1 component |
| 4. debug, `debug.scanner.fail texturize`, AI on (`logcat_check4_texturize_fail.txt`) | AI step ran (84 frames, 125 ms/frame), then `ERROR debug.scanner.fail texturize`: untextured ARCore-only model `20261207_211209.obj` saved and opened (88,440 vertices), scan kept as `20261207_211209.dataset` (no `model_ai.*` in it), failure toasts; property cleared afterwards |
| 5. "Export as 3D model" on a new `.dataset` (`logcat_check5_dataset.txt`) | AI on: 193 frames, 154 fitted, 109 ms/frame, `LITERT_CL`, 50.3 s, textured; then AI off on the same dataset, textured; no `model_ai.*` left in the dataset folder |
| 6. old models | models saved after 20:01 open (`20261206_201518`, 90,765 vertices); models from before 20:01 (`170946`, `185213`, `20261204_011117`) load 0 vertices and show the "Android bug" dialog. Cause: the app's data was cleared in Settings → App info at 20:01:28 (`ActivityManager: ... clearApplicationUserData`, before this test touched the phone); afterwards scoped storage no longer lists the app's older `.obj`/`.mtl` files to it (the "other install" limit listed under step 4). Not caused by the merge; not verifiable as asked on this phone |
| 7. Share → `.glb` / `.ply` (`check7_export/`) | `20261206_201518.glb` (30,255 triangles, 4 materials, 4 PNG 2048², 11.4 MB) and `.ply` (16,241 vertices) written next to the model; `tools/check_export.py`: all checks pass, counts and bbox equal to the OBJ |

AI off vs on on the same dataset (check 5, `mesh_stats_check5_off_on.txt`, `compare_check5_off_on.txt`):

| | AI off `203248` | AI on `203132` |
|---|---|---|
| triangles | 33,676 | 41,701 (+24 %) |
| area | 18.9 m² | 23.8 m² (+26 %) |
| components (largest share) | 3 (96.7 %) | 7 (86.3 %) |
| open-edge share | 4.3 % | 5.4 % |
| texture `lap_var` | 423 | 469 |

12.9 m² of the AI model lies within 1 cm of the AI-off model, 5.3 m² 1-5 cm from it (the offset band
noted in step 5), 5.5 m² is new. Checks 1 and 2 are separate scans with different ARCore origins, so
`compare_meshes.py` does not apply to them (`mesh_stats_check1_check2.txt` only).

No crash, ANR or app native error other than the forced one. At the end AI depth is switched off
(`pref_ai_depth=false`, read back with the debug build) and release `714fe78` is installed.

#### Review fixes 2: interrupted save, retest 2026-12-07 22:39-22:44 (S20 FE)

Commits `99f8ea8` (an interrupted save resumes: already-moved resources kept, the `.mtl` read from
Documents, the keep-dataset flag and the target name kept until `Service.reset`, Back ignored while
saving, `.replaced` leftovers recovered at list refresh), `0b1bda0` (late Back skips the AI model;
Poisson `.ply` leftovers deleted), `2ba663e` (`HasPointCloud` needs the 4-byte header), `c707c3b`
(`debug.scanner.fail killexport`). Build: debug + release, 16 KB 11/11 per APK, lint 0 errors / 221
warnings. JVM check of `Exporter.export` / `recoverBackups`: 8 cases pass (interrupted export with the
`.mtl` and one texture already moved; partial `.obj` of the same name; backup restore/remove).

Phone: the replay bench's debug build (branch `claude/replay-bench-25860a` at `699b609`, which contains
these commits) replayed `desk.mp4` unattended; the bench's run state was removed when the playback
ended, so the save went the normal way into Documents. Evidence in
`scans/20261206_merged45/retest_killexport/`.

| run | forced with | result |
|---|---|---|
| A | `killexport` | killed after `.mtl` + 2 textures; Android restarted the app, the prop still set: the resumed save kept those 3 ("already saved (interrupted export)"), moved the other 2 textures and the `.obj`, killed again; third start: "was saved before the app was stopped; finishing the rest". `20261207_224150.obj` + `.mtl` + `.mtl.png` + all 4 textures in Documents, opened (116,205 vertices; 38,735 triangles, 4 textures 2048² readable) |
| B | `texturize killexport` | texturing failed; killed after `model.mtl`, then after the `.obj`; third start finished the rest: untextured `20261207_224339.obj` opened (110,250 vertices) and the scan kept as `20261207_224339.dataset` (167 frames) - the keep-dataset flag and the name survived two kills |

Back during the move was not forced on the phone (the move takes under a second); `FileManager` shows
"Saving the model…" instead of exiting while `sSaving` is set. Afterwards: prop cleared, AI depth off,
no bench state left.

### Our own engine makes the model after a scan (branch `claude/engine-after-scan-8a4e8b`, 2026-12-22)

After a scan is saved, and for "Export as 3D model", `common/postproc/rebuild.cc` replays the dataset through
`engine/` at 2 cm and that model is textured. AI depth, still optional, is a second pass of the same rebuild (its own
Tango3DR fusion, `common/ml/ai_rebuild.cc`, is gone). Shape numbers: [engine_own/RESULTS.md](engine_own/RESULTS.md).
Logcat: `Rebuild: ... frames, ... triangles, ... s`.

**If something goes wrong** the scan is still saved, and nothing is made worse silently: when the model is not the best one, the scan is kept
as a dataset too and a line says so. Each try is counted before it starts (`ScanStore.startAttempt`):

| what happens | what is saved |
|---|---|
| the rebuild fails, or the app is killed once while rebuilding or texturing (out of memory) | the model of the live scan, textured, and the scan as a dataset |
| texturing fails, or killed a second time | the model without textures, and the dataset |
| killed a third time, or no model can be made | the dataset |
| Cancel | the dataset |

For "Export as 3D model" the dataset is in Documents already and stays there, whatever happens.

#### Saving a scan

There is one place that saves or deletes scans, [`main/ScanStore.java`](../scanner/app/src/main/java/com/lvonasek/arcore3dscanner/main/ScanStore.java),
and one rule: **a scan stays in app storage until its result is complete in Documents.**

- Every unfinished scan has its own folder `files/unsaved_<date>_<time>` with one small file `.unsaved`, which says what is left to do: make the
  model, save the model, or save the dataset. An exported dataset has such a folder too, only for the results.
- A result is copied into a hidden folder in Documents (`.<name>.saving`, which only `ScanStore` deletes), the names and sizes are compared,
  and only then it gets its real name. So what is in the list is complete.
- A model counts only when it has points, its `.mtl` and all its textures. If not, it is made again, and after three tries the dataset is saved.
- Only then is the scan deleted from app storage.
- When the app starts, it goes on with every unfinished scan. If one can't be saved (storage full), it asks for each one, with its date: try
  again, delete, or later.
- 2 MB are reserved when a scan starts, so it can be marked as "to be saved" even when it filled the storage. If even that fails, the scan stays
  open on the screen and a message says not to close the app. A face scan has no pictures to make it again from, so it stays open until the
  model itself is written. With no face in view nothing is saved, a message says so, and the face scan goes on.
- Only one job runs at a time; leaving the app and coming back shows the running one. No import starts during a job, and no job during an import.

**After an update from a version before 2026-12-23**, [`main/OldScans.java`](../scanner/app/src/main/java/com/lvonasek/arcore3dscanner/main/OldScans.java)
looks once for what that version left: a scan waiting in the live folder, scans and models that were moved to Documents file by file and only got
half-way, and `.replaced` files. It finishes the move or marks the scan, and `ScanStore` does the rest.

**Automatic test:** [`tools/save_check/SaveCheck.java`](../tools/save_check/SaveCheck.java) runs the real `ScanStore` and `IO` on the PC. It "kills" the app before
every single change of a file, starts it again and checks that the scan is in Documents, complete, exactly once, and that nothing is left
behind. 21 cases: model, simpler model, not processed, Cancel, face scan, export, export with a simpler model, a new scan while another one
waits, a texture that is missing or an empty model (at once, or damaged later), and nine kinds of leftovers of the old version. Each three
times: the app is killed (also up to 8 times in a row), the storage is full from that step on, or an import and a cleanup run at that moment. An
unreadable folder and a scan without its first picture are tested once. After a debug build:

```powershell
$jdk = "C:\Program Files\Android\Android Studio\jbr\bin"
$classes = "scanner\app\build\intermediates\javac\debug\compileDebugJavaWithJavac\classes"
& "$jdk\javac.exe" -d build\save_check -cp $classes tools\save_check\SaveCheck.java tools\save_check\android\util\Log.java
& "$jdk\java.exe" -cp "build\save_check;$classes;$env:LOCALAPPDATA\Android\Sdk\platforms\android-35\android.jar" SaveCheck
```

2026-12-23: 6464 runs, 0 failures (about 90 s, 48 at the same time). To see that it can fail, mistakes were put into a copy of `ScanStore` one at a
time: temporary folders that an import may delete, a model saved without checking it, a simpler model that can be saved twice, no reserved
space. Each one was found.

**The same in the app**, in an emulator (Android 12, no ARCore, so also the test that processing works without it; debug build with one addition: a graphics context for texturing, which the emulator needs and the phone does not), 2026-12-23. A "live scan"
is a copy of a scan put where a finished one is, with its marker. After every row the result was complete, there once, and nothing was left in the app:

| case | result |
|---|---|
| live scan; export; old dataset | textured model |
| rebuild fails | live scan: Tango3DR model and dataset |
| texturing fails | model without textures; live scan: and dataset |
| killed once, twice or three times while rebuilding or texturing | went on by itself, see the table above; an export killed three times gives no model, its dataset stays |
| killed 3 times before there is any model | dataset |
| Cancel | live scan: dataset; export: nothing new |
| killed at 13 different changes of a file while saving | went on by itself |
| export killed at change 1 to 3 (not started yet) / 4 to 9 | nothing new, nothing left / model |
| Home and back while working, and during the copy of a 271-file dataset | one job, one result, all files the same as the scan |
| last frame cut off | model from the other data |
| dataset of an interrupted export is gone | the list opens, nothing left |
| two scans can't be saved | one question each, with the date; the deleted one is gone, the other one is saved later |
| old version (68d9e16) with a waiting scan, then this version installed over it | textured model |
| old version closed while it works on a scan, then the update | textured model |
| old version closed half-way through moving a dataset, then the update | the dataset, all files the same as the scan |
| old version closed while moving a model, a file missing or unreadable, then the update | the model, made again |
| two-pass texturing of a dataset in Documents | textured model, no new files in the dataset |
| export as point cloud | point cloud, no new files in the dataset |
| edited model: empty name, "a/b" | "Invalid file name!", nothing saved |
| edited model: Home, or Back twice, right after OK | saved with its textures |
| import while a model is being made | "Something else is still running" |
| storage really full | the scan stays in the app and the app asks; "Later" opens the list, "Try again" with free space saved the model, "Delete the scan" asks once more |
| editor: select object, delete it, select three more times, save | each time only the part around the tap; saved with its textures |

"Killed" is `am force-stop` or the app stopping itself (`debug.scanner.fail kill<N>`), not a real lack of memory. An app killed *during* the live scan, before Save, still loses the scan, as before.

**The same on the phone** (S20 FE, Android 13, 2026-12-23, build e978aae installed over the version from 2026-12-22; settings and scans were still there). "Live scan"
as above, the desk with 67 frames, debug build:

| case | result |
|---|---|
| live scan | textured model, 50,343 triangles as on the PC, 24 s, 901 MB |
| export of a dataset | the same, the dataset unchanged |
| rebuild fails | model made the way the live scan does it, textured, and the dataset |
| texturing fails | model without textures, and the dataset |
| killed once while texturing | the same as "rebuild fails" |
| killed while the model was copied | hidden half copy; at the next start it was copied again, complete |
| killed 9 times in a row (Android opens the app again by itself) | the dataset, complete |
| Home and back while working | one job, one result |
| Cancel | the dataset |
| 684 frames, release build | 335,886 triangles (rebuild 12.8 s), textured, 124 s, 1225 MB, 32 °C |

**With the phone in the hand** (same day, release build, 4 cm, adb over Wi-Fi):

- Room, 50 s, 320 depth frames: 29.2 fps (median), 6.8 of 8.0 new depth frames per second fused, 16 / 26 / 74 ms per fused frame (median / 90 % / longest).
  Model ready 86 s after Save: 286,372 triangles, 39 m2, 4 textures.
- The picture stood still 8 times for 0.15 to 0.9 s. The 7 longest ended 50 to 95 ms after ARCore logged `MAP SOLVE` (it recalculates its map); while it does that,
  the drawing thread gets nothing from ARCore. Not new: the logs of 2026-12-06, with Tango3DR, have the same (up to 0.9 s).
- Face scan saved. A face scan with no face in view left nothing behind (whether the message was shown was not checked).
- Undo was not used in this scan, so it is only tested with recorded frames.

**Textures with 4 to 5 times more triangles.** Same texture settings, same Tango3DR texturing, both meshes made from the same frames:

| | triangles | texture detail kept | texel | peak memory | time |
|---|---:|---:|---:|---:|---:|
| desk, Tango3DR mesh | 10,644 | 0.68 | 1.00 mm | 830 MB | 69 s |
| desk, our mesh | 50,343 | 0.68 | 1.06 mm | 823 MB | 75 s |
| wall, Tango3DR mesh | 35,783 | 0.70 | 1.55 mm | 1149 MB | 101 s |
| wall, our mesh | 152,971 | 0.72 | 1.57 mm | 1309 MB | 107 s |
| room, our 4 cm mesh | 42,788 | 0.52 | 1.64 mm | 1128 MB | 189 s |
| room, our 2 cm mesh | 200,862 | 0.55 | 1.86 mm | 1139 MB | 202 s |

"Detail kept" compares the texture's fine contrast (over 3 mm) with the photo that sees the spot best; 1 would be all of it. It says
nothing about whether that contrast is in the right place, and the match with the photos did not improve ([raw numbers](engine_own/results/app_phone.txt), "corr"). So texture sharpness is **unchanged**. The mesh is not simplified. Texels are a little larger because our models cover more surface.
Times and memory are from an emulator that translates ARM code, so only the comparison counts, not the times themselves.

**On the phone** (Galaxy S20 FE, Android 13, release builds, 2026-12-22). The app from before (012eb63) and the new one, each with its
own application ID and folder, "Export as 3D model" on the same datasets. Time: until the model is saved. Memory: highest PSS.
Error: median distance to the measured depth of every 8th frame (all frames were used for the model). Detail: as above.

| | triangles | time | peak memory | error | texture detail | loose pieces | open edges, share | open edges, length |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| desk, before | 10,644 | 22 s | 910 MB | 12.7 mm | 0.68 | 1 | 5.1 % | 27 m |
| **desk, now** | 50,343 | 22 s | 900 MB | 10.8 mm | 0.69 | 5 | 5.4 % | 66 m |
| wall, before | 35,783 | 41 s | 1154 MB | 17.3 mm | 0.68 | 3 | 5.0 % | 88 m |
| **wall, now** | 152,966 | 42 s | 1303 MB | 15.9 mm | 0.72 | 12 | 4.3 % | 160 m |
| room, before | 43,765 | 80 s | 1100 MB | 19.5 mm | 0.52 | 4 | 4.9 % | 106 m |
| **room, now** | 200,862 | 85 s | 1200 MB | 18.1 mm | 0.53 | 12 | 4.6 % | 218 m |
| desk with AI depth, before | 12,531 | 43 s | 1047 MB | 12.8 mm | 0.68 | 4 | 6.7 % | 44 m |
| **desk with AI depth, now** | 66,556 | 36 s | 1102 MB | 10.8 mm | 0.70 | 12 | 6.3 % | 101 m |
| wall with AI depth, before | 41,269 | 79 s | 1134 MB | 17.4 mm | 0.68 | 3 | 5.3 % | 109 m |
| **wall with AI depth, now** | 206,102 | 68 s | 1296 MB | 16.1 mm | 0.71 | 23 | 4.8 % | 238 m |
| room with AI depth, before | 57,074 | 162 s | 1148 MB | 20.2 mm | 0.50 | 9 | 6.5 % | 185 m |
| **room with AI depth, now** | 322,644 | 136 s | 1280 MB | 18.1 mm | 0.54 | 43 | 5.3 % | 413 m |

Better: the error and the time with AI depth. Unchanged: texture sharpness. Worse: **the open edges are about twice as long** (their share only fell
because there are 4 to 5 times more triangles), there are more loose pieces, and many flat areas are a little rougher, more so with AI depth
([numbers](engine_own/RESULTS.md)).

The two tables below are from 2026-12-22, before saving was rewritten. What is different now: a live scan is kept as a dataset with *every* simpler model.

| case on the phone | result |
|---|---|
| Back during the AI depth | "AI depth skipped", model without AI depth, the same 152,966 triangles |
| old dataset, one frame | model saved, textured (21 s, 3 s) |
| 843 frames, the room three times side by side | 602,478 triangles, 231 s, 1306 MB, textured |
| rebuild fails (dataset) | Tango3DR model, textured |
| texturing fails, live scan and dataset | model without textures; live scan: dataset kept too |
| killed once while texturing, live scan and dataset | went on by itself: Tango3DR model, textured |
| killed while rebuilding (dataset) | the same |
| killed twice while texturing, live scan and dataset | model without textures; live scan: dataset kept too |

"Live scan": the app was put into the state right after a live scan was saved, with a copy of the desk. A scan with the phone in the hand,
from start to saved model, has not been done with this version yet. "Killed": `am force-stop`, not a real lack of memory.

**In an emulator** (a scratch copy without the camera session, because ARCore does not run there; everything after the scan is
the real code), 2026-12-22:

| case | result |
|---|---|
| desk / wall, "Export as 3D model" | 50,343 / 152,966 triangles, the same as the PC tool; textured, opened |
| old dataset (`.tms` with only the time, no `rotation.txt`) | same model as the desk |
| one frame | model saved |
| 843 frames, the room three times side by side | 602,478 triangles, engine 51 MB, app 235 MB while rebuilding and 1.2 GB while texturing; textured |
| rebuild fails, live scan and dataset | Tango3DR model, textured |
| texturing fails, live scan and dataset | model without textures; live scan: dataset kept too |
| killed once while texturing, live scan and dataset | went on by itself: Tango3DR model, textured |
| killed twice, live scan and dataset | model without textures; live scan: dataset kept too |
| AI library crashes (no GPU in the emulator) | went on by itself without AI, textured |

### Our own engine runs the live scan (branch `claude/agitated-hopper-2d20c3`, 2026-12-23)

Fusion, the mesh on the screen, Undo and Clear use `engine/live.h`. "Tango3DR model" in the results above is
now the model of the live scan by our engine. Numbers: [engine_own/RESULTS.md](engine_own/RESULTS.md).

**Without a phone in the hand:** [`tools/live_check`](../tools/live_check/run.ps1) scans a stored dataset again with the app's native library, in
`/data/local/tmp` of a phone or emulator (Android 12 or newer image that runs ARM programs). It touches no app. After a debug or release build:

```powershell
powershell -ExecutionPolicy Bypass -File tools\live_check\run.ps1 -Serial <serial> -Dataset <folder> -Frames 16
```

It checks every frame, the textured model (also with Poisson, with fewer triangles, and with a broken photo; `-Results <folder>` keeps it), looking back, a frame that comes meanwhile, Undo, scanning on, Clear, the point cloud export, the model when the rebuild failed, and damaged files.
2026-12-23, Android 12 emulator, debug (4 cm) and release (2 cm): all checks passed.

**Still to test on a phone:** frame rate while scanning at 8, 4 and 2 cm, the steps the app offers (1 cm scans at 2 cm) (`tools\scan_log_stats.py` on the logcat; `3DScanJob` lines now name the
stages `depth, fusion, texture frame, show`), time of Undo after a long scan, pause and resume, Undo with its preview and Clear by hand, face mode,
the live colours, and saving with a failed rebuild (`debug.scanner.fail rebuild`).

### Our own textures (branch `claude/angry-shamir-dd72b4`, 2026-12-23)

`common/postproc/texturize.cc` with `engine/texture.h` puts the photos on the model. Tango3DR is not called any more, and since 2026-12-24 it is not in the app either. The new code needs no graphics context, so it
also runs in the emulator. Numbers and pictures: [engine_own/RESULTS.md](engine_own/RESULTS.md).

- **PC:** `engine\build.ps1` runs `texture_test`: hidden, unseen and broken photos, different exposure, wrong places, pieces that must not overlap on
  a page, places on the pages, simplifying, seams, sharpness, large, thin and tiny triangles, a pattern that repeats, photos that
  fade into each other, something only one photo shows, tiny pieces that
  share a colour, many loose pieces, the files. Each of 19 faults planted in the code (e.g. no fading, sampling half a pixel beside) makes it fail. One test alone: `texture_test.exe pack`, names in the file's `main`.
- **The app's code without the app:** `tools\live_check\run.ps1 ... -Results <folder>`, see above.
- Log: `Texturize: <n> triangles, <n> of <n> photos, <n> pieces on <n> pages, <mm> per pixel, simplified <n>, <s>` (tag `arcore_app`).

**In an emulator** (Android 12, translated ARM code, so its times say nothing), 2026-12-23: a scan of 16 frames stored like an old version did
(`.tms` with only the time), left "not finished yet" in the app: the app made the model by itself, saved it and opened it, textured.
`live_check` with 12 frames: all checks passed, and the three models look right (normal, Poisson, old version with a broken photo and fewer triangles).

**On the phone** (Galaxy S20 FE, Android 13, release build), 2026-12-23. Times and memory: [engine_own/RESULTS.md](engine_own/RESULTS.md).

- The first version **crashed** with "Poisson" (wall, room) and with an old scan that was simplified: beside a triangle thin as a needle, a place in a photo was larger
  than an `int` can be. The PC survived that by luck. Fixed; the test `needles` crashes the old code on the phone.
- `texture_test` on the phone passes, also built with `-fsanitize=undefined,float-cast-overflow`. The same build reports the old code.
- `live_check` with desk, wall, room and a scan of 684 frames, each normal, with "Poisson", with 1 page, and as an old scan with a broken photo and
  "simplify": all checks passed. It prints the most memory of each step.
- The app: the setting "Photos analysis" is gone, an older model opens in the viewer and in the editor.

**Sharp photos win** (branch `claude/great-herschel-d4e2eb`, 2026-12-24, PC only). In a scan by hand six posters came out blurry although sharp photos of them
existed: sharpness was compared with the photos just before and after, and in a fast turn those are all blurred alike. Now about 20,000 places on the model compare all
photos that show them with the second best one there. If too few places have a pattern, the speed of the phone decides, never the old rule.
The test `fast` (a slow pass and a nearer, smeared one; with and without times, without a pattern, and with 30 smeared passes) fails with the old rule: 98 % smeared triangles, now 0 %.
The test `grain` (a small picture on a plain wall, brightness 25, 60 and 120, grain 1 to 3 in the photos at quarter size) fails with `kNoise = 0`: 100 % smeared.

Old -> new, app settings, 4 pages of 2048 pixels, two scans at a time:

| | room_012856 | lost_014139 | lost_014412 | desk | wall | room | long |
|---|---|---|---|---|---|---|---|
| detail (photos = 1) | 0.78 -> 0.90 | 0.91 -> 1.05 | 0.84 -> 1.21 | 1.00 -> 1.08 | 0.84 -> 0.93 | 0.92 -> 1.06 | 0.85 -> 0.95 |
| bad places, %, steady photos | 21.7 -> 18.7 | 5.7 -> 4.2 | 9.5 -> 10.6 | 10.3 -> 10.9 | 3.5 -> 2.9 | 15.8 -> 15.0 | 8.5 -> 8.9 |
| bad places, %, evenly spaced photos | 20.6 -> 19.3 | 6.5 -> 7.5 | 7.2 -> 7.6 | 9.1 -> 9.7 | 4.8 -> 6.2 | 15.2 -> 16.0 | 6.3 -> 6.8 |
| seams, m per m² | 8.7 -> 5.8 | 8.3 -> 6.3 | 7.9 -> 5.8 | 8.4 -> 6.3 | 5.9 -> 5.1 | 8.5 -> 7.4 | 9.7 -> 7.2 |
| average pixel, mm | 2.30 -> 2.25 | 1.72 -> 1.70 | 2.11 -> 2.07 | 0.98 -> 0.99 | 1.39 -> 1.38 | 1.61 -> 1.59 | 2.22 -> 2.16 |
| time, s | 74 -> 88 | 45 -> 51 | 45 -> 51 | 10 -> 11 | 20 -> 22 | 40 -> 46 | 84 -> 100 |
| most memory, MB | 257 -> 257 | 183 -> 187 | 229 -> 230 | 78 -> 79 | 143 -> 143 | 164 -> 168 | 235 -> 244 |

- Blur of the ten posters in room_012856, on top of the best photo: 2.08 -> 1.37 mm (worst tenth 3.5 -> 1.9).
- **The measure of "bad places" changed.** `texture_match.py` compared with ten evenly spaced photos, also blurred ones. A sharp texture matches a blurred photo worse than
  a blurred texture does, and the old texture often was that very photo. `--steady` takes the steadiest photo of each tenth of the scan instead. This choice favours
  the new rule, so both rows are here: with the evenly spaced photos only room_012856 gets better. In the wall most of the rise came from one photo (98), smeared itself, where the
  new texture is crisper. [engine_own/RESULTS.md](engine_own/RESULTS.md) has the evenly spaced numbers; don't compare them with the steady ones.
- In lost_014412 the new bad places (steady) are reflections in a mirror and places where that photo is blurred itself. Desk and long were not looked at place by place.
- The steps in colour at a seam are a little larger (room_012856 6.1 -> 6.4), as in sharper pictures everywhere, but there are fewer seams.
- The book shelf (photo 468) agrees less with that photo, 0.46 -> 0.38: it was filmed only once, in a fast turn, so every photo of it is blurred, and the old texture was
  partly that very photo. What really spoils it is the evened-out brightness, which turns bright books white. That was so before too.
- **Holes in the mesh:** in wall_20261206_1846 a part of the front wall right of the white door is missing in the mesh, and its bright blue was painted on the grey wall behind
  (photo 110, the sharpest, sees it through the hole). Photos in which the mesh ends in front of a place, up to 150 pixels beside it, now have less say in its usual colour.
  The patch is gone, everything else is as before; test `hole`. **Known limit:** in a wider hole, or where hardly any other photo shows the place behind, it can still happen.
- **Known limit, very dark rooms:** the limit below which grain is no detail grows with the grain of the photo, and the made-up photos of the test pass down to brightness 25 with grain 3
  (a fixed limit failed at 60 with grain 3). If grain hides everything, the speed of the phone decides. No scan of a really dark room was tried.

**Up to 8 pages instead of 4** (same branch, own commit, PC only). `pref_textures` is now "Do not limit": one page per 512 MB of memory, 8 at most; the old default 4 is
switched once. Blur of the posters 1.37 -> 1.12 mm, average pixel of the bedroom 2.25 -> 1.51 mm, bad places the same, memory 251 -> 312 MB, time 87 -> 93 s, PNG files 18 -> 35 MB.
Viewer, editor, export and thumbnail have no limit of 4 in the code. **Not tested: loading 8 pages on the phone** (about 300 MB instead of 150 in the viewer, worked out, not measured).

**Still to test on a phone:** a scan from start to saved model and "Export as 3D model" in the app itself, with the whole app's memory; one of our own textures in the
viewer and the editor (the app can't read models that adb copied there); `.glb` export; time and memory of the new choice of photos.

### Freezes of the live scan (branch `claude/gallant-blackburn-97eca9`, 2026-12-23)

The picture stood still for 0.15 to 0.9 s every 5 to 10 seconds. Cause: `ArTrackable_acquireNewAnchor`. It waits while ARCore optimizes its
map (`MAP SOLVE` in the log), and the scan made new anchors with every fused depth frame. A timer around every ARCore call of the drawing
thread, in 8 playbacks: `ArTrackable_acquireNewAnchor` took up to 3.1 s, `ArSession_update` never more than 72 ms, hit tests, poses and
images never more than 45 ms. ARCore's documentation says nothing about this wait; it recommends few anchors.

Fix (`ARCore::UpdateAnchor`): no new anchors while 4 or more are tracked. The scan needs only the first one (it moves the scan with ARCore's
corrections) and one that is tracked. Update mode, threads and the order of the calls did not change, so pose and depth are still read from the
same ARCore frame.

S20 FE, ARCore 1.58, 4 recorded sessions played back twice with each version, 4 cm (a freeze = a second whose slowest `OnDrawFrame` took more than 140 ms):

| | freezes per minute | longest | frames per second | fused depth frames per second |
|---|---|---|---|---|
| desk, before | 7.5 / 8.4 | 0.91 s | 27.9 / 27.6 | 6.2 / 6.1 |
| desk, after | 0 / 0 | 0.11 s | 29.2 / 29.1 | 6.9 / 7.3 |
| thin objects, before | 8.3 / 7.3 | 3.13 s | 26.8 / 27.0 | 6.5 / 6.5 |
| thin objects, after | 0 / 0 | 0.12 s | 28.6 / 28.6 | 7.4 / 7.3 |
| walk, before | 13.5 / 11.1 | 1.00 s | 27.0 / 27.2 | 7.2 / 7.2 |
| walk, after | 0 / 0 | 0.14 s | 29.3 / 28.6 | 7.9 / 7.8 |
| wall, before | 7.6 / 7.6 | 1.06 s | 27.7 / 27.6 | 6.4 / 6.0 |
| wall, after | 0 / 0.6 | 0.16 s | 29.2 / 28.8 | 6.7 / 6.7 |

The scan by hand of the same day, before: 9.1 per minute, longest 0.88 s. The one second above the limit after the fix (156 ms) was not an ARCore wait.

**Models** (each version twice): about the same. Area +4 % desk, +15 % thin objects, +2 % walk, -1 % wall; doubled surfaces 0.9-4.5 % before,
1.3-4.5 % after; roughness of the same walls 13-20 mm before, 14-21 mm after; texture sharpness within the usual spread. Only the wall has more
loose pieces (20 and 21, before 13 and 13), its main piece is 95-96 % of the surface (before 96-97 %). The models of the two versions differ from each other a little more
than two playbacks of one version do; most of it is a shift of the whole model by 1 to 7 cm. ARCore optimizes its map less often with few anchors
(6-9 times instead of 9-14). There is no true model of these rooms to say which one is closer.

**Buttons, during playback:** pause, going on, Undo with its preview, leaving with Home and returning, and Clear work; scanning goes on after each. A
single short wait (0.25 s) is possible right after Clear, when the new scan makes its first anchors. "Show anchors during scanning" now shows only
these few anchors.

If no anchor is tracked any more, the scan waits as it did before the fix (`UpdateAnchor` returns false and makes no new anchors) until one is
tracked again or Clear is tapped; the scan by hand with lost tracking should look at this case.

**Still to do by hand:** one normal scan with the camera, a scan where tracking is lost and found again, and a face scan (it does not use the changed code).

Logs, numbers and scripts: `scans/20261223_freezes/` (not in git).

### "Move sideways", and going on after lost tracking (branch `claude/scan-hints-resume-f30947`, 2026-12-24)

**Message "Move sideways"** (`common/arcore/guidance.h`): no new raw depth image for 0.6 s, and the camera turned by 5° since the last one. ARCore
needs sideways motion for depth; turning on the spot gives none. Held still: no message. Every message stays for at least 1.5 s.

- Scan 1 by hand (84 s), replayed from its log: shown 3 times, 5.5 s in total; at the ceiling 1.5 s before the depth came back by itself.
- The wait at the end of scan 2 (31 s): only during the one real turn (65 to 75°/s), nothing while the phone was held still.
- Held still after such a turn: the message goes away after about 3 seconds.
- Limit: a turn slower than 5°/s counts as holding still.

**Going on by itself** (`engine/position.h`: is the position right? `common/thread/recording.h`: record, wait or pause?): if the scan was recording
when the tracking was lost, the position jumped or the app went to the background, it stops and waits. It records again once the tracking is steady
and the last 8 depth images together fit to the scan:

- at least 30 % of their points lie where the scan already has something, and 75 % of those lie on its surfaces (within 9 cm; 6 cm with 2 cm voxels);
- the best of 32 positions around (20 cm away, or turned by 10°) reaches at most 82 % of that. So a bare wall or floor alone never counts;
- the points lie clearly closer to the surfaces (at most 86 % of the distance) than from 16 near positions: 10 cm up, down or to 8 level sides, or
  turned by 6° around the middle of what the camera sees;
- after the first 40 images of a wait (about 5 s while the phone moves) this must hold twice in a row, for 8 images each that the two do not share. Every image
  is another chance for a wrong position, so without this a long wait is riskier than a short one. Losing the tracking again does not start the count again.

What the user sees:

- Not sure after 3 seconds: "Point at something already scanned and move sideways, or press record to continue." Nothing is fused while it waits.
  Before anything is scanned (Home before the first frame) this message does not come: the first depth image ends the wait.
- The record button works all the time. A tap within 0.4 s after the icon changed by itself does what the icon before stood for.
- Pausing by hand, Undo, Save, Clear, Back and photo mode end the wait.
- Lost while paused by hand or in photo mode: "Check that the scan is still in its place, then press record or capture." It goes away once the
  position is proven, but the scan never starts by itself then.
- Without ARCore's Depth API (also Huawei AR Engine) nothing can be checked: only a jump stops the scan, with the same message, as before.
- Face scans are not changed.

On the stored scans (`scan_rules_test`, private, not in git): 20 places in the three scans by hand of 2026-12-24 and in the two of 2026-12-08 (A and B). All
of them show the same home, so other rooms are still untested. `engine/build.ps1` tries half of the wrong positions, in about a minute; the numbers here are from
`build/engine/scan_rules_test.exe <scans folder> all` (2 minutes). A scan that is not there is skipped. Wrong positions had 40 depth images to be accepted, the
right one 80:

| wrong by | accepted, 2 cm voxels | 4 cm |
|---|---|---|
| 5 cm (level, 12 directions, like the next ones) | 6 of 240 | 5 of 240 |
| 8 cm | 2 of 240 | 1 of 240 |
| 10 cm | 1 of 240 | 1 of 240 |
| 12 cm | 1 of 240 | 0 of 240 |
| 15, 20, 30 cm | 0 of 720 | 0 of 720 |
| 20, 25, 30 cm along z | 0 of 60 | 0 of 60 |
| 10, 20 cm up or down | 0 of 80 | 0 of 80 |
| 3° around the camera; around the middle of the view | 5 of 120; 14 of 120 | 1 of 120; 7 of 120 |
| 5° around the camera; around the middle of the view | 0 of 120; 2 of 120 | 0 of 120; 1 of 120 |
| 8° around either | 0 of 240 | 0 of 240 |
| 8 cm + 4°, 15 cm + 4°, 30 cm + 8° (middle of the view) | 0 of 720 | 0 of 720 |

| right position found | 2 cm voxels | 4 cm |
|---|---|---|
| all 20 places | 13 | 12 |
| 3 real breaks of the scans by hand | 1 (15 images) | 1 (16 images) |

With 8 cm voxels nothing wrong was accepted, and none of the 3 breaks was found.

Long waits of about 200 images, 3 places, 2 and 4 cm voxels: 0 of 360 wrong by 8 cm or 5° and more accepted, 7 of 72 at 5 cm; the right position found at all 3.

The rule for long waits was chosen with more places (every 40 images of all five scans for the wrong positions, every 20 for the right one; 2 and 4 cm voxels
together). Accepted within 40 images / within 200:

| | before (12 near positions, once is enough) | 16 near positions, once | **now**: twice after 40 images | twice from the start |
|---|---|---|---|---|
| 5 cm, of 1008 | 51 / 140 | 39 / 111 | 39 / 55 | 6 / 27 |
| 8 cm, also with 4°, of 2016 | 6 / 16 | 4 / 11 | 4 / 4 | 0 / 0 |
| 10 cm, of 1008 | 2 / 3 | 1 / 2 | 1 / 1 | 0 / 0 |
| 15 cm, also with 4°, of 2016 | 1 / 2 | 0 / 0 | 0 / 0 | 0 / 0 |
| 5° around the middle of the view, of 504 | 9 / 18 | 9 / 17 | 9 / 9 | 0 / 2 |
| 8° around the middle of the view, of 504 | 5 / 7 | 5 / 7 | 5 / 5 | 0 / 1 |
| right position, of 170 | 94 / 134 | 93 / 133 | 93 / 119 | 38 / 81 |

So the long wait now adds nearly nothing from 8 cm on, for 14 of 133 right positions. Twice from the start would lose more than half of them in the first 40
images, and the one real break that is found. At 5 cm a long wait still adds a little. Four of the five accepted at 8° are at one place, early in scan A.

The check takes 2 to 6 ms for one depth image on the PC. It runs on the worker instead of the fusing, not on the drawing thread. 8 images are about
1 second while the phone moves.

Limits:

- It rather asks than being wrong: at about 4 of 10 places the right position is not proven within 10 s, and the user has to press record.
- An error of 5 cm or 3° can pass, and now and then one of 8 to 12 cm or 5° to 8° (tables above).
- At the breaks not found, ARCore itself came back about 3 to 8 cm beside the scan (measured by aligning the images to the map). Pressing record there adds the walls with that shift: poses are
  not corrected.
- Plain views, little overlap and 8 cm voxels: mostly not sure.
- A phone held still gets almost no depth images, so it has to move.
- Rooms that look the same (two equal corners) can't be told apart.
- Even a very short loss of tracking costs about a second of recording.

**Still to do on the phone** (nothing of this ran on a phone yet; log tag of the check: `3DScanPosition`):

1. Record, then turn on the spot at the ceiling: "Move sideways" comes. Move sideways: it goes away. Turn again and hold still: it goes away after
   about 3 seconds.
2. Record a corner with furniture from several sides, cover the camera for 3 s, uncover it, point at the same corner and move sideways. Either the
   button changes to recording by itself, or the message comes. If it records by itself, no wall may be doubled.
3. The same with Home and back. Also Home before the first frame: no message about something already scanned, and it records after coming back.
4. After covering the camera, point at something not scanned yet: the message comes after about 3 s, nothing is added. Press record: it records.
5. Pause by hand, then cover the camera, or Home and back: it stays paused, and asks to check the place of the scan.
6. Undo back to before the first frame, cover the camera for 3 s while its preview stands, uncover it, cancel: it asks to check the place of the scan.
7. While it waits: Undo (and cancel), Save (and cancel), Clear (and cancel): it stays paused. Then press record.
8. Photo mode: take a photo, cover the camera while walking 1 m, uncover it: the message comes. Capture takes the next photo.
9. Watch the frame rate while it waits: as smooth as while recording.

#### Phone test, 2026-12-25 (S20 FE, release build with the message, the sharper textures and without Tango3DR)

- Room, 615 frames in 95 s: 29.3 fps, longest frame 144 ms; rebuild 11 s, textures 139 s (425k triangles, 7 pages, 1.47 mm per pixel).
  Lost position, 115 frames in 30 s: 29.3 fps, longest frame 94 ms; rebuild 1.4 s, textures 31 s. App memory at most 470 MB. No crash.
- Camera covered for 3 s: the scan waited, 36 checks said "not sure" (mostly `beside` 0.96 to 1.17), and recording went on by the button. Surfaces seen before
  and after the break were about 1.5 cm apart in the photos (1.0 cm between photos before it), so the position was good and the check too strict.
- About 10 frames of the covered camera (nearly black photos) were still fused before the tracking was lost. Most of their points lie on surfaces that were there
  already, and the finished model shows no trace of the hand.
- Paused by hand, then covered: it stayed paused. "Move sideways" also comes while paused, where it makes no sense.
- Still too bright in the textures: the desk, the ceiling beside the lamp and small paper notes.

### Parallax: Settings → Import scans from another folder (review fixes, 2026-12-08)

What is imported is decided in `ui/ScanImport.java` (no Android code), the copy runs in the foreground
service `ui/ImportService.java` (dataSync, progress and Cancel in the notification), and
`ui/ScanImporter.java` does the folder picker, the persisted read permission, the "one import at a time"
guard and refuses Parallax's own folder. Models are copied into `.import-N.importing` at the top of
`Documents/Parallax` and renamed into place when complete; FileAdapter/FolderAdapter hide dot-names,
and FileManager removes `.*.importing` leftovers at list refresh while no import runs.

JVM check of `ScanImport` (`tools/import_check/ScanImportCheck.java`, java.io folders standing in for
SAF, shuffled listing order), against the classes of a debug build:

```powershell
$jdk = (Get-ChildItem "$env:LOCALAPPDATA\Android\jdk" -Directory | Select-Object -First 1).FullName + "\bin"
$classes = "scanner\app\build\intermediates\javac\debug\compileDebugJavaWithJavac\classes"
& "$jdk\javac.exe" -d build\import_check -cp $classes tools\import_check\ScanImportCheck.java
& "$jdk\java.exe" -cp "build\import_check;$classes;$env:LOCALAPPDATA\Android\Sdk\platforms\android-35\android.jar" ScanImportCheck
```

2026-12-08: 17/17 pass. Folder models and datasets copied whole; a loose `.obj` goes into `name.obj/`
with its `.mtl`, `.mtl.png` and textures (read from the `.obj`/`.mtl`); a loose `.ply` into
`name.ply/`; models in user folders (`Rooms/r.obj`, `Rooms/Nested/deep.ply`) keep the structure,
folders without models are not created; orphan `.mtl`/textures, `.glb`, `.txt`, `position.txt` and
hidden entries are not imported; an existing model is skipped and not changed; a second run skips
all 8; a forced read failure of one texture fails only that model and leaves no temporary folder;
Cancel during the 3rd model stops with 2 imported and no temporary folder; `sweep` removes old
leftovers. Not yet tested on the phone (folder picker, permission after leaving Settings, the
notification and Cancel, the list refresh).
