# Android arm64-v8a compile check of both cores with NDK r28c (28.2.13676358): see CMakeLists.txt.
# Output: <repo>/build/engine_eval/android/{libfork_core_android.so, libse2_probe.so}
param([string]$VsRoot = 'C:\Program Files\Microsoft Visual Studio\18\Community',
      [string]$Ndk = (Join-Path $env:LOCALAPPDATA 'Android\Sdk\ndk\28.2.13676358'))
$ErrorActionPreference = 'Stop'
$here = $PSScriptRoot
$cmake = Join-Path $VsRoot 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
$ninja = Join-Path $VsRoot 'Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe'
$out = [IO.Path]::GetFullPath((Join-Path $here '..\..\..\build\engine_eval'))
$build = Join-Path $out 'android'
# Eigen 3.4.1 and Boost.Pool are header-only: the vcpkg copies from the desktop build are used
$inc = Join-Path $out 'vcpkg_installed\x64-windows'
& $cmake -S $here -B $build -G Ninja "-DCMAKE_MAKE_PROGRAM=$ninja" -DCMAKE_BUILD_TYPE=Release `
    "-DCMAKE_TOOLCHAIN_FILE=$Ndk\build\cmake\android.toolchain.cmake" -DANDROID_ABI=arm64-v8a `
    -DANDROID_PLATFORM=android-26 -DANDROID_STL=c++_shared `
    "-DEigen3_DIR=$inc\share\eigen3" "-DBoost_DIR=$inc\share\boost" "-DCMAKE_PREFIX_PATH=$inc" `
    -DCMAKE_FIND_ROOT_PATH_MODE_PACKAGE=BOTH -DCMAKE_FIND_ROOT_PATH_MODE_INCLUDE=BOTH
if ($LASTEXITCODE -ne 0) { throw "configure failed" }
& $cmake --build $build --target fork_core_android se2_probe -- -k 0
if ($LASTEXITCODE -ne 0) { throw "build failed" }
