# Fetches the candidate engines' sources and the vcpkg ports tree into deps/ (git-ignored), at the
# commits the comparison in docs/ENGINE_COMPARISON.md used. Source only: nothing is executed here.
$ErrorActionPreference = 'Stop'
$deps = Join-Path $PSScriptRoot 'deps'
New-Item -ItemType Directory -Force $deps | Out-Null

function Get-Repo($url, $dir, $commit) {
    $path = Join-Path $deps $dir
    if (-not (Test-Path $path)) {
        git clone --quiet --filter=blob:none $url $path
    }
    git -C $path fetch --quiet origin $commit
    git -C $path -c advice.detachedHead=false checkout --quiet $commit
    Write-Host "$dir at $(git -C $path rev-parse HEAD)"
}

# supereight2 v0.30.0 (BSD-3-Clause), ETH Zurich MRL / Imperial SRL / TUM
Get-Repo 'https://github.com/ethz-mrl/supereight2.git' 'supereight2' 'eb9260f43e4ff6baa64485f0ed8af3473730e491'
# its srl_projection submodule (BSD-3-Clause, ETH ASL / Leutenegger), 386027a; googletest not needed
git -C (Join-Path $deps 'supereight2') submodule update --init third_party/srl_projection
# CalculatedCausality/3DLiveScanner (Apache-2.0): reconstruction/ is the open Tango3DR-API core
Get-Repo 'https://github.com/CalculatedCausality/3DLiveScanner.git' 'cc_fork' '196d44ffe553a8599ecdb2ebf866aadc7d4c5332'
# vcpkg ports tree = vcpkg.json's builtin-baseline (the tool itself is the one bundled with Visual Studio)
Get-Repo 'https://github.com/microsoft/vcpkg.git' 'vcpkg' 'a06f181f28277b10436c3d239af078d6d0c1bc32'

# Harness patches, applied once: re-running this script on a patched tree leaves it as it is.
# Native git output goes through cmd so PowerShell 5.1 does not turn stderr into a terminating error.
function Install-Patch($repo, $name) {
    $patch = Join-Path $PSScriptRoot "patches\$name"
    cmd /c "git -C `"$repo`" apply --reverse --check `"$patch`" >nul 2>nul"
    if ($LASTEXITCODE -eq 0) { Write-Host "$name already applied"; return }
    cmd /c "git -C `"$repo`" apply --check `"$patch`" >nul 2>nul"
    if ($LASTEXITCODE -ne 0) { throw "$name does not apply to $repo (local changes?)" }
    cmd /c "git -C `"$repo`" apply `"$patch`""
    if ($LASTEXITCODE -ne 0) { throw "$name failed" }
    Write-Host "$name applied"
}
$se2 = Join-Path $deps 'supereight2'
# portability: MSVC (2), BoundedVector reserve and the libc++ <algorithm> include (also needed on Android)
Install-Patch $se2 'supereight2-portability.patch'
# experiment: per-pixel depth weight (ARCore confidence) for the single-resolution TSDF update
Install-Patch $se2 'supereight2-weights.patch'
# experiment: the fork's truncation band in voxels as a variable (fixed at 3 upstream)
Install-Patch (Join-Path $deps 'cc_fork') 'cc_fork-band.patch'
