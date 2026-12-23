#!/usr/bin/env python3
"""Runs every engine x setting on every dataset, then the metrics.

  python tools/engine_eval/run_all.py [--set main|sweep|own] [--only desk] [--skip-runs] [--skip-metrics]

Inputs (git-ignored): testdata/<name>.dataset (copies of scans/.../*.dataset: jpg, mat, pcl, tms,
state.txt, rotation.txt) and testdata/ref/<name>_tango.obj (the app's Tango3DR model of the same
dataset). Outputs: out/<set>/<name>_<config>.{ply,obj,json,log}, out/<set>/<name>_metrics.json.
"""
import argparse, os, subprocess, sys

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
BIN = os.environ.get("ENGINE_EVAL_BIN") or os.path.join(REPO, "build", "engine_eval", "cmake")
BIN_OWN = os.path.join(REPO, "build", "engine")  # engine/build.ps1
DLLS = os.path.join(REPO, "build", "engine_eval", "vcpkg_installed", "x64-windows", "bin")

DATASETS = {"desk": {"edge": "-0.10,0.05"}, "wall": {"edge": ""}}  # desk: chest top at y ~ -0.02
# Fork weight threshold (min_voxel_weight) chosen by the "sweep" set: see docs/ENGINE_COMPARISON.md
FORK_MVW = "0.25"
SE2 = ["--weighted", "1", "--max-weight", "255"]  # confidence-weighted; 255 = the 8-bit colour cap

OWN = ["--max-weight", "255", "--min-piece-area", "0"]  # as SE2: no own piece filter

# set -> name -> (executable, arguments). Bands are given in voxels ("b3" = 3 voxels).
SETS = {
    # Parallax's own engine (engine/) against stock supereight2: equal settings, then its defaults
    "own": {
        "se2_4cm_b3": ("eval_se2", ["--res", "0.04", "--trunc", "3"] + SE2),
        "own_4cm_b3": ("eval_parallax", ["--res", "0.04", "--trunc-m", "0.12"] + OWN),
        "se2_2cm_b3": ("eval_se2", ["--res", "0.02", "--trunc", "3"] + SE2),
        "own_2cm_b3": ("eval_parallax", ["--res", "0.02", "--trunc-m", "0.06"] + OWN),
        "se2_15mm_b4": ("eval_se2", ["--res", "0.015", "--trunc", "4"] + SE2),
        "own_15mm_b4": ("eval_parallax", ["--res", "0.015", "--trunc-m", "0.06"] + OWN),
        "own_4cm": ("eval_parallax", ["--res", "0.04", "--min-piece-area", "0"]),  # as the preview: all pieces
        "own_2cm": ("eval_parallax", ["--res", "0.02"]),
        "own_15mm": ("eval_parallax", ["--res", "0.015"]),
    },
    "sweep": {f"fork_{r}_b3_w{w}": ("eval_fork", ["--res", res, "--band", "3", "--min-voxel-weight", w])
              for r, res in (("15mm", "0.015"), ("1cm", "0.01")) for w in ("1", "0.5", "0.25", "0.1")},
    "main": {
        # equal 3-voxel band
        "fork_2cm_b3": ("eval_fork", ["--res", "0.02", "--band", "3", "--min-voxel-weight", FORK_MVW]),
        "fork_15mm_b3": ("eval_fork", ["--res", "0.015", "--band", "3", "--min-voxel-weight", FORK_MVW]),
        "fork_1cm_b3": ("eval_fork", ["--res", "0.01", "--band", "3", "--min-voxel-weight", FORK_MVW]),
        "se2_2cm_b3": ("eval_se2", ["--res", "0.02", "--trunc", "3"] + SE2),
        "se2_15mm_b3": ("eval_se2", ["--res", "0.015", "--trunc", "3"] + SE2),
        "se2_1cm_b3": ("eval_se2", ["--res", "0.01", "--trunc", "3"] + SE2),
        # equal 6 cm band
        "fork_15mm_b4": ("eval_fork", ["--res", "0.015", "--band", "4", "--min-voxel-weight", FORK_MVW]),
        "fork_1cm_b6": ("eval_fork", ["--res", "0.01", "--band", "6", "--min-voxel-weight", FORK_MVW]),
        "se2_15mm_b4": ("eval_se2", ["--res", "0.015", "--trunc", "4"] + SE2),
        "se2_1cm_b6": ("eval_se2", ["--res", "0.01", "--trunc", "6"] + SE2),
        # what the defaults/stock settings change
        "fork_1cm_b3_w1": ("eval_fork", ["--res", "0.01", "--band", "3", "--min-voxel-weight", "1"]),
        "se2_15mm_b4_unweighted": ("eval_se2", ["--res", "0.015", "--trunc", "4", "--max-weight", "255"]),
    },
}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--only", default="")
    ap.add_argument("--set", default="main", choices=sorted(SETS))
    ap.add_argument("--configs", default="", help="comma-separated subset of the set's configs")
    ap.add_argument("--skip-runs", action="store_true")
    ap.add_argument("--skip-metrics", action="store_true")
    a = ap.parse_args()
    os.chdir(REPO)  # repo-relative paths only: they end up in the result files
    env = dict(os.environ, PATH=DLLS + os.pathsep + os.environ.get("PATH", ""))
    here = os.path.relpath(HERE, REPO)
    CONFIGS = SETS[a.set]
    out = os.path.join(here, "out", a.set)
    os.makedirs(out, exist_ok=True)
    configs = [c for c in CONFIGS if not a.configs or c in a.configs.split(",")]
    for ds, opt in DATASETS.items():
        if a.only and ds != a.only:
            continue
        data = os.path.join(here, "testdata", ds + ".dataset")
        if not a.skip_runs:
            for c in configs:
                exe, args = CONFIGS[c]
                prefix = os.path.join(out, f"{ds}_{c}")
                cmd = [os.path.join(BIN_OWN if exe == "eval_parallax" else BIN, exe + ".exe"), "--dataset", data, "--out", prefix] + args
                with open(prefix + ".log", "w") as log:
                    r = subprocess.run(cmd, env=env, stdout=log, stderr=subprocess.STDOUT)
                print(ds, c, "exit", r.returncode, open(prefix + ".log").read().strip().splitlines()[-1:], flush=True)
        if not a.skip_metrics:
            meshes = [os.path.join(out, f"{ds}_{c}.obj") for c in CONFIGS if os.path.exists(os.path.join(out, f"{ds}_{c}.obj"))]
            names = [os.path.basename(m)[len(ds) + 1:-4] for m in meshes]
            ref = os.path.join(here, "testdata", "ref", ds + "_tango.obj")
            ai = os.path.join(here, "testdata", "ref", ds + "_tango_ai.obj")
            if os.path.exists(ai):
                meshes.append(ai); names.append("tango3dr_ai")
            cmd = [sys.executable, os.path.join(here, "metrics.py"), "--ref", ref,
                   "--json", os.path.join(out, ds + "_metrics.json"), "--names", ",".join(names)] + \
                  (["--edge", "--edge-top=" + opt["edge"]] if opt["edge"] else []) + meshes
            subprocess.run(cmd, check=True)


if __name__ == "__main__":
    sys.exit(main())
