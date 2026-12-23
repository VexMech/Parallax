<#
.SYNOPSIS
  Times Parallax's own engine on a phone: builds eval_parallax for arm64 with the NDK, replays scan
  datasets in /data/local/tmp/parallax_engine and pulls the timings back. Touches no app; the folder
  on the phone is removed afterwards. Stops if the app runs on the phone, as both would slow each other,
  and before each timing waits until the phone is cool.

.EXAMPLE
  powershell -ExecutionPolicy Bypass -File tools\engine_eval\android\run_parallax.ps1 -BuildOnly
  powershell -ExecutionPolicy Bypass -File tools\engine_eval\android\run_parallax.ps1 -Serial RFCR80613VR
#>
param(
  [string]$Serial,
  [string[]]$Datasets = @('desk', 'wall', 'room'),
  [string]$Out = "$PSScriptRoot\..\out\phone",
  [string]$Ndk = "$env:LOCALAPPDATA\Android\Sdk\ndk\28.2.13676358",
  [string[]]$Only,      # only these runs, e.g. 4cm,3cm_busy
  [switch]$BuildOnly
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path "$PSScriptRoot\..\..\..").Path
$adb = "$env:LOCALAPPDATA\Android\Sdk\platform-tools\adb.exe"
$bin = "$Ndk\toolchains\llvm\prebuilt\windows-x86_64\bin"
$build = "$root\build\engine_android"
New-Item -ItemType Directory -Force $build, $Out | Out-Null

function Invoke-Tool($exe, [string[]]$arguments) {
  & $exe @arguments
  if ($LASTEXITCODE -ne 0) { throw "$(Split-Path $exe -Leaf) failed ($LASTEXITCODE)" }
}

# libjpeg only reads the datasets' pictures, outside the timed part: the app's sources, without SIMD
$jpeg = "$root\third_party\libjpeg-turbo"
$jpegLib = "$build\libjpeg.a"
if (-not (Test-Path $jpegLib)) {
  $sources = Get-Content "$jpeg\Android.mk" | Select-String 'src/j\w+\.c' -AllMatches |
             ForEach-Object { $_.Matches.Value } | Sort-Object -Unique
  # the makefile's -DNAME=value flags, as a header
  $defines = Get-Content "$jpeg\Android.mk" | Select-String '^\s-D(\w+)=(.+) \\$' | Where-Object { $_.Line -notmatch 'SIZE_T=4' } |
             ForEach-Object { "#define $($_.Matches[0].Groups[1]) $($_.Matches[0].Groups[2].Value.Trim('"'))" }
  Set-Content -Encoding ascii "$build\jpeg_flags.h" (($defines -replace '(BUILD|TURBO_VERSION) (\d+[\d.]*)$', '$1 "$2"'))
  Push-Location $build
  try {
    Invoke-Tool "$bin\aarch64-linux-android26-clang.cmd" (@('-c', '-O2', '-w', '-include', 'jpeg_flags.h',
      "-I$jpeg\include", "-I$jpeg\src") + ($sources | ForEach-Object { "$jpeg\$_" }))
    Invoke-Tool "$bin\llvm-ar.exe" (@('rcs', $jpegLib) + (Get-ChildItem *.o).Name)
    Remove-Item *.o
  } finally { Pop-Location }
}

# the engine as the app would build it; -O2 is the NDK's release default
$compiler = "$bin\aarch64-linux-android26-clang++.cmd"
$flags = @('-O2', '-std=c++17', '-Wall', '-Wextra', '-fPIE', '-pie', '-static-libstdc++', '-Wl,-z,max-page-size=16384',
           "-I$root\engine", "-I$root\third_party\glm")
$engine = 'engine.cc', 'mesh.cc', 'align.cc', 'depth_points.cc', 'live.cc' | ForEach-Object { "$root\engine\$_" }
Invoke-Tool $compiler ($flags + $engine + "$root\engine\tests\engine_test.cc" + @('-o', "$build\engine_test"))
Invoke-Tool $compiler ($flags + @('-include', "$build\jpeg_flags.h", "-I$jpeg\include", "-I$jpeg\src") + $engine +
  "$root\tools\engine_eval\src\eval_parallax.cc" + $jpegLib + @('-o', "$build\eval_parallax"))
Get-ChildItem $build -File | Select-Object Name, Length | Out-Host
if ($BuildOnly) { return }
if (-not $Serial) { throw 'give -Serial (adb devices)' }

$phone = '/data/local/tmp/parallax_engine'
# x3 = the same scan three times in a row (a long scan). busy = 8 more threads load all cores, worse than
# ARCore and the display would. small = only the phone's four small cores.
$runs = @(@('4cm', '', '--res 0.04'), @('3cm', '', '--res 0.03'), @('2cm', '', '--res 0.02'),
          @('4cm_x3', '', '--res 0.04 --repeat 3'), @('4cm_busy', '', '--res 0.04 --load 8'),
          @('3cm_busy', '', '--res 0.03 --load 8'), @('4cm_small', 'taskset 0f', '--res 0.04'))
$Only = @($Only -split ',' | Where-Object { $_ })  # -File hands over a list as one text
$Datasets = @($Datasets -split ',')
if ($Only) { $runs = @($runs | Where-Object { $_[0] -in $Only }) }
function Assert-Alone {
  $app = & $adb -s $Serial shell "ps -A -o NAME | grep parallax"
  if ($app) { throw "$app runs on the phone: try again later" }
}
function Wait-Cool {  # no throttling and a battery below 32 degrees; up to 10 minutes
  foreach ($try in 1..40) {
    Assert-Alone
    $state = (& $adb -s $Serial shell "dumpsys thermalservice | grep -m1 'Thermal Status'; dumpsys battery | grep temperature") -join ' '
    if ($state -match 'Status: 0.*temperature: (\d+)' -and [int]$Matches[1] -lt 320) { Write-Host "  $($state.Trim())"; return }
    Start-Sleep 15
  }
  throw "the phone stays warm: $state"
}
Assert-Alone
Invoke-Tool $adb @('-s', $Serial, 'shell', "mkdir -p $phone")
try {
  foreach ($file in 'engine_test', 'eval_parallax') { Invoke-Tool $adb @('-s', $Serial, 'push', "$build\$file", "$phone/$file") }
  Invoke-Tool $adb @('-s', $Serial, 'shell', "cd $phone && chmod 755 engine_test eval_parallax && ./engine_test")
  foreach ($name in $Datasets) {
    Invoke-Tool $adb @('-s', $Serial, 'push', "$root\tools\engine_eval\testdata\$name.dataset", "$phone/$name.dataset")
    foreach ($run in $runs) {
      $id = "${name}_$($run[0])"
      Wait-Cool
      Invoke-Tool $adb @('-s', $Serial, 'shell', "cd $phone && $($run[1]) ./eval_parallax --dataset $name.dataset --out $id $($run[2]) --live 1 --colour-scale 3 --no-mesh-files 1")
      foreach ($type in 'json', 'csv') { Invoke-Tool $adb @('-s', $Serial, 'pull', "$phone/$id.$type", "$Out\$id.$type") }
    }
    # after the scan: finer, full pictures
    Wait-Cool
    Invoke-Tool $adb @('-s', $Serial, 'shell', "cd $phone && ./eval_parallax --dataset $name.dataset --out ${name}_rebuild --res 0.015 --no-mesh-files 1")
    Invoke-Tool $adb @('-s', $Serial, 'pull', "$phone/${name}_rebuild.json", "$Out\${name}_rebuild.json")
  }
  Wait-Cool  # also: the app was not started meanwhile
} finally {
  & $adb -s $Serial shell "rm -rf $phone"
}
