# Builds the engine, its tests and the dataset replay on the PC (Release, x64, Visual Studio's tools)
# into <repo>\build\engine, then runs the tests, all at the same time.
param([string]$VsRoot = 'C:\Program Files\Microsoft Visual Studio\18\Community', [switch]$NoTest)
$ErrorActionPreference = 'Stop'
$repo = [IO.Path]::GetFullPath("$PSScriptRoot\..")
$cmakeDir = "$VsRoot\Common7\IDE\CommonExtensions\Microsoft\CMake"
$build = "$repo\build\engine"
# libjpeg for the replay tool, if tools/engine_eval's vcpkg packages are installed (its README)
$packages = "$repo\build\engine_eval\vcpkg_installed\x64-windows"
$bat = Join-Path $env:TEMP "parallax_engine_build_$PID.bat"
Set-Content -Encoding ascii $bat @"
@call "$VsRoot\VC\Auxiliary\Build\vcvars64.bat" >nul
"$cmakeDir\CMake\bin\cmake.exe" -S "$repo\engine" -B "$build" -G Ninja "-DCMAKE_MAKE_PROGRAM=$cmakeDir\Ninja\ninja.exe" -DCMAKE_BUILD_TYPE=Release "-DCMAKE_PREFIX_PATH=$packages" >nul || exit /b 1
"$cmakeDir\CMake\bin\cmake.exe" --build "$build" || exit /b 1
"@
cmd /c "`"$bat`""
$code = $LASTEXITCODE
Remove-Item $bat
if ($code -ne 0) { throw "build failed ($code)" }
if ($NoTest) { return }
# scans by hand of the maintainer's home, in the main checkout but not in git; without them their tests are skipped
$scans = Join-Path (Split-Path (git -C $repo rev-parse --path-format=absolute --git-common-dir)) 'scans\20261224_hand'
$tests = foreach ($name in 'engine_test', 'texture_test', 'scan_rules_test') {
    $scan = @{}
    if ($name -eq 'scan_rules_test') { $scan.ArgumentList = "`"$scans`"" }
    $run = Start-Process "$build\$name.exe" @scan -NoNewWindow -PassThru -RedirectStandardOutput "$build\$name.txt"
    $null = $run.Handle   # or its exit code is lost
    @{ name = $name; run = $run }
}
$failed = foreach ($t in $tests) {
    $t.run.WaitForExit()
    "== $($t.name)" | Out-Host
    Get-Content "$build\$($t.name).txt" | Out-Host
    if ($t.run.ExitCode -ne 0) { $t.name }
}
if ($failed) { throw "tests failed: $failed" }
