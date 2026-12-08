#!/usr/bin/env python3
"""Live-path timing: per-frame integration + incremental mesh extraction (what the preview needs).
PC, single thread for both engines (the fork is serial; supereight2 is built without OpenMP on MSVC).

  python tools/engine_eval/run_live.py     # out/live/<dataset>_<config>.{json,csv}, prints a table

Live conditions:
  fork  --incremental 1: every segment updateFromPointCloud reports is re-extracted after each
        frame with extractMeshSegment (the Tango3DR struct: welded vertices, normals, colours).
  se2   --incremental 1: the blocks integrateDepth reports plus their negative-side neighbours are
        meshed with marching_cube_kernel and converted to the same kind of indexed mesh (welding,
        vertex normals, colours), inside the timed extraction; --map-dim 64: a fixed 64 m map
        centred on the first camera (a live adapter cannot know the scene's extent);
        --weighted 1 --max-weight 255: as the quality runs.
Datasets: desk (67 frames), wall (135), room (281, captured 2026-12-08). "x2" replays the room twice
in the same place (revisit: every frustum then holds the whole map). "far4" caps depth and the
frustum fetch at 4 m instead of 7 m. "band" re-meshes only the blocks the truncation band of the
frame's points passes through (plus seam neighbours), instead of every block in the frustum.
"""
import csv, json, os, subprocess, sys

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
BIN = os.path.join(REPO, "build", "engine_eval", "cmake")
DLLS = os.path.join(REPO, "build", "engine_eval", "vcpkg_installed", "x64-windows", "bin")
SE2 = ["--trunc", "3", "--weighted", "1", "--max-weight", "255", "--map-dim", "64", "--csv", "1"]
CONFIGS = {
    "fork_4cm": ("eval_fork", ["--res", "0.04", "--min-voxel-weight", "0.25"]),
    "fork_2cm": ("eval_fork", ["--res", "0.02", "--min-voxel-weight", "0.25"]),
    "fork_2cm_noclear": ("eval_fork", ["--res", "0.02", "--min-voxel-weight", "0.25", "--clearing", "0"]),
    "se2_4cm": ("eval_se2", ["--res", "0.04"] + SE2),
    "se2_3cm": ("eval_se2", ["--res", "0.03"] + SE2),
    "se2_2cm": ("eval_se2", ["--res", "0.02"] + SE2),
    "se2_4cm_band": ("eval_se2", ["--res", "0.04", "--mesh-band-only", "1"] + SE2),
    "se2_3cm_band": ("eval_se2", ["--res", "0.03", "--mesh-band-only", "1"] + SE2),
    "se2_2cm_band": ("eval_se2", ["--res", "0.02", "--mesh-band-only", "1"] + SE2),
    "se2_4cm_far4": ("eval_se2", ["--res", "0.04", "--far", "4"] + SE2),
    "se2_3cm_far4": ("eval_se2", ["--res", "0.03", "--far", "4"] + SE2),
}
RUNS = [(ds, c) for ds in ("desk", "wall", "room") for c in CONFIGS] + \
       [("room", "se2_4cm_x2"), ("room", "se2_3cm_x2")]
EXTRA = {"se2_4cm_x2": ("eval_se2", ["--res", "0.04", "--repeat", "2"] + SE2),
         "se2_3cm_x2": ("eval_se2", ["--res", "0.03", "--repeat", "2"] + SE2)}


def quarters(path):
    """p90 live ms in the first and last quarter of the frames, and map blocks at the end."""
    rows = list(csv.DictReader(open(path)))
    live = [float(r["integrate_ms"]) + float(r["extract_ms"]) for r in rows]
    q = max(1, len(live) // 4)
    p90 = lambda v: sorted(v)[min(len(v) - 1, int(0.9 * len(v)))]
    return p90(live[:q]), p90(live[-q:]), int(rows[-1]["map_blocks"]), max(int(r["reported_blocks"]) for r in rows)


def main():
    os.chdir(REPO)
    env = dict(os.environ, PATH=DLLS + os.pathsep + os.environ.get("PATH", ""))
    out = os.path.join("tools", "engine_eval", "out", "live")
    os.makedirs(out, exist_ok=True)
    only = sys.argv[1:]
    print("| dataset | config | frames | triangles | integrate p50 / p90 | extract p50 / p90 | live p50 / p90 / max | live p90 first / last quarter | map blocks | max blocks/frame |")
    print("|---|---|---:|---:|---:|---:|---:|---:|---:|---:|")
    for ds, c in RUNS:
        if only and c not in only:
            continue
        exe, args = CONFIGS.get(c) or EXTRA[c]
        data = os.path.join("tools", "engine_eval", "testdata", ds + ".dataset")
        prefix = os.path.join(out, f"{ds}_{c}")
        cmd = [os.path.join(BIN, exe + ".exe"), "--dataset", data, "--out", prefix, "--incremental", "1"] + args
        subprocess.run(cmd, env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=True)
        r = json.load(open(prefix + ".json"))
        extra = "- | - | -"
        if os.path.exists(prefix + ".csv") and exe == "eval_se2":
            a, b, blocks, mx = quarters(prefix + ".csv")
            extra = f"{a:.1f} / {b:.1f} | {blocks} | {mx}"
        print(f"| {ds} | {c} | {r['fused']} | {r['triangles']} | {r['fuse_ms_p50']:.1f} / {r['fuse_ms_p90']:.1f} | "
              f"{r['extract_ms_p50']:.1f} / {r['extract_ms_p90']:.1f} | "
              f"{r['live_ms_p50']:.1f} / {r['live_ms_p90']:.1f} / {r['live_ms_max']:.1f} | {extra} |", flush=True)


if __name__ == "__main__":
    sys.exit(main())
