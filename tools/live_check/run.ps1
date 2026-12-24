<#
.SYNOPSIS
  Tests the app's live scan code (fusion, mesh, look back, Undo, Clear) and the textured model after it on a phone or emulator without ARCore:
  live_check.cc scans a stored dataset again, with the lib3dscanner.so of a build. Works in /data/local/tmp and
  removes its folder there; touches no app. Build the app first (tools\build.ps1).

.EXAMPLE
  powershell -ExecutionPolicy Bypass -File tools\live_check\run.ps1 -Serial emulator-5580 -Dataset scans\desk.dataset
#>
param(
  [Parameter(Mandatory)][string]$Serial,
  [Parameter(Mandatory)][string]$Dataset,
  [ValidateSet('debug', 'release')][string]$Variant = 'debug',
  [string]$Voxel = '0.04',
  [int]$Frames = 0,     # only the first ones; 0 = all
  [string]$Results = '',   # a folder for the textured models
  [string]$Ndk = "$env:LOCALAPPDATA\Android\Sdk\ndk\28.2.13676358"
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path "$PSScriptRoot\..\..").Path
$adb = "$env:LOCALAPPDATA\Android\Sdk\platform-tools\adb.exe"
$bin = "$Ndk\toolchains\llvm\prebuilt\windows-x86_64\bin"
$libs = "$root\scanner\app\build\intermediates\merged_native_libs\$Variant\merge$($Variant)NativeLibs\out\lib\arm64-v8a"
$build = "$root\build\live_check"
New-Item -ItemType Directory -Force $build | Out-Null

function Invoke-Tool($exe, [string[]]$arguments) {
  & $exe @arguments
  if ($LASTEXITCODE -ne 0) { throw "$(Split-Path $exe -Leaf) failed ($LASTEXITCODE)" }
}

$include = 'common', 'engine', 'third_party\glm', 'third_party\opencv\include', 'third_party\libpng',
           'third_party\libjpeg-turbo\include', 'third_party\delaunay' |
           ForEach-Object { "-I$root\$_" }
Invoke-Tool "$bin\aarch64-linux-android26-clang++.cmd" (@('-O2', '-std=c++17', '-fPIE', '-pie', '-w', '-DANDROID', '-Wl,--allow-shlib-undefined') + $include +
  @("$PSScriptRoot\live_check.cc", '-Wl,--no-as-needed', '-Wl,-rpath,$ORIGIN/lib') + (Get-ChildItem $libs -Filter *.so).FullName +
  @('-llog', '-o', "$build\live_check"))   # all named here, as the emulator's translator ignores LD_LIBRARY_PATH

$on = '/data/local/tmp/parallax_live_check'
Invoke-Tool $adb @('-s', $Serial, 'shell', "rm -rf $on; mkdir -p $on/in $on/out $on/lib")
try {
  Get-ChildItem $libs -Filter *.so | ForEach-Object { Invoke-Tool $adb @('-s', $Serial, 'push', '-q', $_.FullName, "$on/lib/") | Out-Null }
  Invoke-Tool $adb @('-s', $Serial, 'push', '-q', "$build\live_check", "$on/") | Out-Null
  $files = Get-ChildItem $Dataset -File | Where-Object { $_.Extension -in '.jpg', '.mat', '.tms', '.pcl', '.txt' }
  if ($Frames) { $files = $files | Where-Object { ($_.BaseName -notmatch '^\d{8}$') -or ([int]$_.BaseName -lt $Frames) } }
  [IO.File]::WriteAllLines("$build\in.txt", [string[]]$files.Name)   # a long scan has too many files for a command line
  Invoke-Tool "$env:SystemRoot\System32\tar.exe" @('-cf', "$build\in.tar", '-C', $Dataset, '-T', "$build\in.txt")
  Invoke-Tool $adb @('-s', $Serial, 'push', '-q', "$build\in.tar", "$on/in.tar") | Out-Null
  $limit = if ($Frames) { "sed -i 's/^[0-9]*/$Frames/' $on/in/state.txt;" } else { '' }
  & $adb -s $Serial shell "cd $on && tar -xf in.tar -C in && rm in.tar && $limit chmod 755 live_check && ./live_check in out $Voxel"
  $code = $LASTEXITCODE
  if ($Results) { Invoke-Tool $adb @('-s', $Serial, 'pull', "$on/out/model", $Results) | Out-Null }
} finally {
  & $adb -s $Serial shell "rm -rf $on"
  Remove-Item "$build\in.tar", "$build\in.txt" -ErrorAction SilentlyContinue
}
exit $code
