#!/usr/bin/env python3
"""Markdown tables for docs/ENGINE_COMPARISON.md from out/<dataset>_<config>.json and
out/<dataset>_metrics.json (written by run_all.py). Prints to stdout.

  python tools/engine_eval/report.py [results dir, default tools/engine_eval/out]
"""
import json, os, sys

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = sys.argv[1] if len(sys.argv) > 1 else os.path.join(HERE, "out")  # or docs/engine_comparison/results
ORDER = ["tango3dr", "tango3dr_ai", "fork_2cm", "fork_15mm", "fork_1cm", "se2s_2cm", "se2s_15mm",
         "se2s_15mm_t4", "se2s_1cm", "se2s_1cm_t6",
         "se2m_2cm", "se2m_1cm"]
LABEL = {"tango3dr": "Tango3DR (app, AI off)", "tango3dr_ai": "Tango3DR (app, AI on)",
         "fork_2cm": "fork 2 cm", "fork_15mm": "fork 1.5 cm", "fork_1cm": "fork 1 cm",
         "se2s_15mm": "se2 single 1.5 cm", "se2s_15mm_t4": "se2 single 1.5 cm, trunc 4", "se2s_2cm": "se2 single 2 cm",
         "se2s_1cm": "se2 single 1 cm", "se2s_1cm_t6": "se2 single 1 cm, trunc 6",
         "se2m_2cm": "se2 multi 2 cm", "se2m_1cm": "se2 multi 1 cm"}


def f(x, nd=1):
    return "-" if x is None else (f"{x:.{nd}f}" if isinstance(x, float) else str(x))


def tables(ds):
    m = json.load(open(os.path.join(OUT, ds + "_metrics.json")))
    rows = [k for k in ORDER if k in m["meshes"]]
    print(f"\n#### {ds}: geometry and agreement with Tango3DR\n")
    print("| mesh | triangles | pieces | largest piece | open edges | area m² | shared <1 cm m² | 1-5 cm m² | new >5 cm m² | Tango missing >5 cm m² | d50 mm | d90 mm |")
    print("|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|")
    for k in rows:
        r = m["meshes"][k]
        print(f"| {LABEL[k]} | {r['triangles']} | {r['components']} | {100*r['largest_comp']:.1f} % | "
              f"{100*r['open_edge_share']:.1f} % | {r['area_m2']:.2f} | {f(r.get('shared_m2'),2)} | "
              f"{f(r.get('near_1_5cm_m2'),2)} | {f(r.get('new_m2'),2)} | {f(r.get('missing_m2'),2)} | "
              f"{f(r.get('d50_mm'))} | {f(r.get('d90_mm'))} |")
    planes = m["planes"]
    print(f"\n#### {ds}: flat regions (found on the Tango3DR model): noise and holes\n")
    hdr = " | ".join(f"P{i+1} {p['kind'][:4]} {p['ref_area_m2']:.2f} m²" for i, p in enumerate(planes))
    print(f"| mesh | {hdr} |")
    print("|---|" + "---:|" * len(planes))
    for k in rows:
        cells = []
        for p in m["meshes"][k]["planes"]:
            cells.append("-" if not p or "robust_mm" not in p else
                         f"{p['robust_mm']:.1f} / {p['rms_mm']:.1f} mm, {p['holes_pct']:.1f} %")
        print(f"| {LABEL[k]} | " + " | ".join(cells) + " |")
    if m.get("edge"):
        e = m["edge"]
        print(f"\n#### {ds}: chest-top front edge ({e['len_m']:.2f} m at y = {e['top_height']:.3f} m)\n")
        print("| mesh | bevel width mm | corner distance mm |")
        print("|---|---:|---:|")
        for k in rows:
            r = m["meshes"][k].get("edge") or {}
            print(f"| {LABEL[k]} | {f(r.get('bevel_mm'))} | {f(r.get('corner_mm'))} |")


def runs():
    print("\n#### runs (PC, Release, single thread for both; information only)\n")
    print("| dataset | config | frames fused | triangles | fuse s | mesh s | engine MB | process peak MB |")
    print("|---|---|---:|---:|---:|---:|---:|---:|")
    for ds in ("desk", "wall"):
        for k in ORDER:
            p = os.path.join(OUT, f"{ds}_{k}.json")
            if not os.path.exists(p):
                continue
            r = json.load(open(p))
            eng = r.get("engine_peak_mb", r.get("engine_mb"))
            print(f"| {ds} | {LABEL[k]} | {r['fused']}/{r['frames']} | {r['triangles']} | "
                  f"{r['ms_fuse']/1000:.1f} | {r['ms_mesh']/1000:.2f} | {eng:.0f} | {r['peak_private_mb']:.0f} |")


if __name__ == "__main__":
    sys.stdout.reconfigure(encoding="utf-8")
    for ds in ("desk", "wall"):
        if os.path.exists(os.path.join(OUT, ds + "_metrics.json")):
            tables(ds)
    runs()
