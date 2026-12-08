# Builds the harness (Release, x64, MSVC + Ninja from Visual Studio) into <repo>/build/engine_eval/cmake.
# Prerequisites: fetch_deps.ps1, then the vcpkg install from README.md (<repo>/build/engine_eval/vcpkg_installed).
param([string]$VsRoot = 'C:\Program Files\Microsoft Visual Studio\18\Community')
$ErrorActionPreference = 'Stop'
$here = $PSScriptRoot
$vcvars = Join-Path $VsRoot 'VC\Auxiliary\Build\vcvars64.bat'
$cmake = Join-Path $VsRoot 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
$ninja = Join-Path $VsRoot 'Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe'
$toolchain = Join-Path $here 'deps\vcpkg\scripts\buildsystems\vcpkg.cmake'
# outside this CMake source dir: supereight2's install(EXPORT) rejects include paths inside it
$out = [IO.Path]::GetFullPath((Join-Path $here '..\..\build\engine_eval'))
$build = Join-Path $out 'cmake'
$configure = "`"$cmake`" -S `"$here`" -B `"$build`" -G Ninja -DCMAKE_MAKE_PROGRAM=`"$ninja`" " +
             "-DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE=`"$toolchain`" " +
             "-DVCPKG_MANIFEST_INSTALL=OFF -DVCPKG_INSTALLED_DIR=`"$out\vcpkg_installed`" -DVCPKG_TARGET_TRIPLET=x64-windows -DVCPKG_APPLOCAL_DEPS=OFF"
$compile = "`"$cmake`" --build `"$build`" --target eval_fork eval_se2"
# cmd's quote handling: run through a temporary batch file
$bat = Join-Path $env:TEMP 'engine_eval_build.bat'
Set-Content -Encoding ascii $bat "@call `"$vcvars`" >nul`r`n$configure || exit /b 1`r`n$compile || exit /b 1`r`n"
cmd /c $bat
if ($LASTEXITCODE -ne 0) { throw "build failed ($LASTEXITCODE)" }
