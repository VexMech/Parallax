# Builds the engine, its tests and the dataset replay on the PC (Release, x64, Visual Studio's tools)
# into <repo>\build\engine, then runs the tests.
param([string]$VsRoot = 'C:\Program Files\Microsoft Visual Studio\18\Community', [switch]$NoTest)
$ErrorActionPreference = 'Stop'
$repo = [IO.Path]::GetFullPath("$PSScriptRoot\..")
$cmakeDir = "$VsRoot\Common7\IDE\CommonExtensions\Microsoft\CMake"
$build = "$repo\build\engine"
# libjpeg for the replay tool, if tools/engine_eval's vcpkg packages are installed (its README)
$packages = "$repo\build\engine_eval\vcpkg_installed\x64-windows"
$bat = Join-Path $env:TEMP "parallax_engine_build_$PID.bat"
$test = if ($NoTest) { '' } else { "`"$build\engine_test.exe`" || exit /b 1`r`n`"$build\texture_test.exe`" || exit /b 1" }
Set-Content -Encoding ascii $bat @"
@call "$VsRoot\VC\Auxiliary\Build\vcvars64.bat" >nul
"$cmakeDir\CMake\bin\cmake.exe" -S "$repo\engine" -B "$build" -G Ninja "-DCMAKE_MAKE_PROGRAM=$cmakeDir\Ninja\ninja.exe" -DCMAKE_BUILD_TYPE=Release "-DCMAKE_PREFIX_PATH=$packages" >nul || exit /b 1
"$cmakeDir\CMake\bin\cmake.exe" --build "$build" || exit /b 1
$test
"@
cmd /c "`"$bat`""
$code = $LASTEXITCODE
Remove-Item $bat
if ($code -ne 0) { throw "build or tests failed ($code)" }
