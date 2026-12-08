#!/usr/bin/env python3
"""Runs every engine x setting on every dataset, then the metrics.

  python tools/engine_eval/run_all.py [--only desk] [--skip-runs] [--skip-metrics]

Inputs (git-ignored): testdata/<name>.dataset (copies of scans/.../*.dataset: jpg, mat, pcl, tms,
state.txt, rotation.txt) and testdata/ref/<name>_tango.obj (the app's Tango3DR model of the same
dataset). Outputs: out/<name>_<config>.{ply,obj,json,log}, out/<name>_metrics.json.
"""
import argparse, os, subprocess, sys

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
BIN = os.path.join(REPO, "build", "engine_eval", "cmake")
DLLS = os.path.join(REPO, "build", "engine_eval", "vcpkg_installed", "x64-windows", "bin")

DATASETS = {"desk": {"edge": True}, "wall": {"edge": False}}
# name -> (executable, arguments)
CONFIGS = {
    "fork_2cm": ("eval_fork", ["--res", "0.02"]),
    "fork_1cm": ("eval_fork", ["--res", "0.01"]),
    "se2s_2cm": ("eval_se2", ["--res", "0.02", "--trunc", "3"]),
    "se2s_1cm": ("eval_se2", ["--res", "0.01", "--trunc", "3"]),
    "se2s_1cm_t6": ("eval_se2", ["--res", "0.01", "--trunc", "6"]),
    "se2m_1cm": ("eval_se2", ["--res", "0.01", "--trunc", "3", "--multi", "1"]),
    "se2m_2cm": ("eval_se2", ["--res", "0.02", "--trunc", "3", "--multi", "1"]),
}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--only", default="")
    ap.add_argument("--configs", default="", help="comma-separated subset of " + ",".join(CONFIGS))
    ap.add_argument("--skip-runs", action="store_true")
    ap.add_argument("--skip-metrics", action="store_true")
    a = ap.parse_args()
    env = dict(os.environ, PATH=DLLS + os.pathsep + os.environ.get("PATH", ""))
    out = os.path.join(HERE, "out")
    os.makedirs(out, exist_ok=True)
    configs = [c for c in CONFIGS if not a.configs or c in a.configs.split(",")]
    for ds, opt in DATASETS.items():
        if a.only and ds != a.only:
            continue
        data = os.path.join(HERE, "testdata", ds + ".dataset")
        if not a.skip_runs:
            for c in configs:
                exe, args = CONFIGS[c]
                prefix = os.path.join(out, f"{ds}_{c}")
                cmd = [os.path.join(BIN, exe + ".exe"), "--dataset", data, "--out", prefix] + args
                with open(prefix + ".log", "w") as log:
                    r = subprocess.run(cmd, env=env, stdout=log, stderr=subprocess.STDOUT)
                print(ds, c, "exit", r.returncode, open(prefix + ".log").read().strip().splitlines()[-1:], flush=True)
        if not a.skip_metrics:
            meshes = [os.path.join(out, f"{ds}_{c}.obj") for c in CONFIGS if os.path.exists(os.path.join(out, f"{ds}_{c}.obj"))]
            names = [os.path.basename(m)[len(ds) + 1:-4] for m in meshes]
            ref = os.path.join(HERE, "testdata", "ref", ds + "_tango.obj")
            ai = os.path.join(HERE, "testdata", "ref", ds + "_tango_ai.obj")
            if os.path.exists(ai):
                meshes.append(ai); names.append("tango3dr_ai")
            cmd = [sys.executable, os.path.join(HERE, "metrics.py"), "--ref", ref,
                   "--json", os.path.join(out, ds + "_metrics.json"), "--names", ",".join(names)] + \
                  (["--edge"] if opt["edge"] else []) + meshes
            subprocess.run(cmd, check=True)


if __name__ == "__main__":
    sys.exit(main())
