#!/usr/bin/env python3
"""Live-path timing: per-frame integration + incremental mesh extraction (what the preview needs),
both engines at the voxel sizes a live scan could use. PC, single thread for both engines.

  python tools/engine_eval/run_live.py        # writes out/live/<dataset>_<config>.json, prints a table

fork:  --incremental 1 re-extracts every segment updateFromPointCloud reports, after each frame.
se2:   --incremental 1 meshes the blocks integrateDepth reports plus their negative-side
       neighbours (seams) with se::algorithms::marching_cube_kernel, after each frame.
"""
import json, os, subprocess, sys

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
BIN = os.path.join(REPO, "build", "engine_eval", "cmake")
DLLS = os.path.join(REPO, "build", "engine_eval", "vcpkg_installed", "x64-windows", "bin")
CONFIGS = {
    "fork_4cm": ("eval_fork", ["--res", "0.04"]),
    "fork_3cm": ("eval_fork", ["--res", "0.03"]),
    "fork_2cm": ("eval_fork", ["--res", "0.02"]),
    "fork_2cm_noclear": ("eval_fork", ["--res", "0.02", "--clearing", "0"]),
    "se2s_4cm": ("eval_se2", ["--res", "0.04", "--trunc", "3"]),
    "se2s_3cm": ("eval_se2", ["--res", "0.03", "--trunc", "3"]),
    "se2s_2cm": ("eval_se2", ["--res", "0.02", "--trunc", "3"]),
}


def main():
    os.chdir(REPO)
    env = dict(os.environ, PATH=DLLS + os.pathsep + os.environ.get("PATH", ""))
    out = os.path.join("tools", "engine_eval", "out", "live")
    os.makedirs(out, exist_ok=True)
    print("| dataset | config | triangles | integrate ms p50 / p90 | extract ms p50 / p90 | live ms p50 / p90 / max |")
    print("|---|---|---:|---:|---:|---:|")
    for ds in ("desk", "wall"):
        data = os.path.join("tools", "engine_eval", "testdata", ds + ".dataset")
        for c, (exe, args) in CONFIGS.items():
            prefix = os.path.join(out, f"{ds}_{c}")
            cmd = [os.path.join(BIN, exe + ".exe"), "--dataset", data, "--out", prefix, "--incremental", "1"] + args
            subprocess.run(cmd, env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=True)
            r = json.load(open(prefix + ".json"))
            print(f"| {ds} | {c} | {r['triangles']} | {r['fuse_ms_p50']:.1f} / {r['fuse_ms_p90']:.1f} | "
                  f"{r['extract_ms_p50']:.1f} / {r['extract_ms_p90']:.1f} | "
                  f"{r['live_ms_p50']:.1f} / {r['live_ms_p90']:.1f} / {r['live_ms_max']:.1f} |", flush=True)


if __name__ == "__main__":
    sys.exit(main())
