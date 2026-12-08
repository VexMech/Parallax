#!/usr/bin/env python3
"""Quality metrics for engine meshes of one dataset, against the Tango3DR model of the same frames.

  python tools/engine_eval/metrics.py --ref tango.obj --json out.json [--edge] a.obj b.obj ...

All meshes must be in the same frame (the app's OBJ export frame; the harness writes that).
Per mesh:
  filter        first, every mesh (the reference too) loses its connected pieces with fewer than
                --min-vertices (default 9) welded vertices: the fork and Tango3DR drop such pieces
                themselves (min_num_vertices 9), supereight2 does not. raw_triangles and
                raw_components are the counts before; everything else is measured after.
  geometry      tools/mesh_stats.py geometry_stats (0.5 mm weld): triangles, components,
                largest_comp, open_edge_share, area_m2
  vs reference  tools/ml/compare_meshes.py method (surface samples 40000/m2, face-centroid to
                nearest sample of the other model): area shared (< 1 cm), 1-5 cm, new (> 5 cm),
                reference area missing (> 5 cm), area-weighted distance percentiles
  planes        large flat regions found ONCE on the reference (normal-guided RANSAC, 2 cm inliers,
                largest 4 cm-connected piece, convex hull shrunk by 5 cm); then for every mesh:
                  rms_mm      RMS distance of its surface (samples within +-5 cm of the plane, inside
                              the region) from a plane re-fitted to them
                  robust_mm   1.4826 * median absolute distance (clutter-insensitive noise)
                  holes_pct   share of the region's 1 cm cells with no surface within +-5 cm
  edge (--edge) the edge where the highest horizontal plane (chest top) meets a vertical plane
                touching it (chest front): over its common extent,
                  bevel_mm    area of surface whose normal is 30-60 deg from both planes, within
                              8 cm of the edge line, per metre of edge (0 = perfectly sharp)
                  corner_mm   median distance from the ideal corner line to the surface
"""
import argparse, importlib.util, json, os, sys

import numpy as np
from scipy.sparse import coo_matrix
from scipy.sparse.csgraph import connected_components
from scipy.spatial import ConvexHull, cKDTree

HERE = os.path.dirname(os.path.abspath(__file__))
TOOLS = os.path.dirname(HERE)


def _module(path, name):
    spec = importlib.util.spec_from_file_location(name, path)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


mesh_stats = _module(os.path.join(TOOLS, "mesh_stats.py"), "mesh_stats")
compare = _module(os.path.join(TOOLS, "ml", "compare_meshes.py"), "compare_meshes")


def load(path):
    v, f = [], []
    with open(path, encoding="utf-8", errors="replace") as fh:
        for line in fh:
            if line.startswith("v "):
                v.append(line.split()[1:4])
            elif line.startswith("f "):
                p = [int(t.split("/")[0]) - 1 for t in line.split()[1:]]
                for k in range(1, len(p) - 1):  # fan, as mesh_stats.py
                    f.append((p[0], p[k], p[k + 1]))
    return np.array(v, np.float64), np.array(f, np.int64).reshape(-1, 3)


def drop_small_pieces(v, f, min_vertices, weld=0.0005):
    """Faces of connected pieces (vertices welded at `weld`, as mesh_stats) with at least
    `min_vertices` distinct vertices; also returns the number of pieces before."""
    if len(f) == 0:
        return f, 0
    _, wid = np.unique(np.round(v / weld).astype(np.int64), axis=0, return_inverse=True)
    wid = wid.reshape(-1)
    g = wid[f]
    n = int(wid.max()) + 1
    a = np.r_[g[:, 0], g[:, 1]]; b = np.r_[g[:, 1], g[:, 2]]
    ncomp, label = connected_components(coo_matrix((np.ones(len(a)), (a, b)), shape=(n, n)), directed=False)
    used = np.unique(g)
    size = np.bincount(label[used], minlength=ncomp)
    pieces = int((size > 0).sum())
    return f[size[label[g[:, 0]]] >= min_vertices], pieces


def surface(v, f, per_m2, seed=0):
    """Area-uniform surface samples with the normal of their face."""
    a, b, c = v[f[:, 0]], v[f[:, 1]], v[f[:, 2]]
    cr = np.cross(b - a, c - a)
    area = 0.5 * np.linalg.norm(cr, axis=1)
    keep = area > 0
    n = np.zeros_like(cr)
    n[keep] = cr[keep] / (2 * area[keep, None])
    cnt = np.random.default_rng(seed).poisson(area * per_m2)
    idx = np.repeat(np.arange(len(f)), cnt)
    r1, r2 = np.random.default_rng(seed + 1).random((2, len(idx)))
    s = np.sqrt(r1)
    pts = (1 - s)[:, None] * a[idx] + (s * (1 - r2))[:, None] * b[idx] + (s * r2)[:, None] * c[idx]
    return pts, n[idx], area


def wpercentile(x, w, qs):
    o = np.argsort(x)
    cw = np.cumsum(w[o])
    if len(cw) == 0 or cw[-1] <= 0:
        return [float("nan")] * len(qs)
    return [float(x[o][min(np.searchsorted(cw, q / 100 * cw[-1]), len(x) - 1)]) for q in qs]


def vs_reference(vr, fr, vm, fm):
    pr, area_r, cr = compare.samples(vr, fr)
    pm, area_m, cm = compare.samples(vm, fm)
    d_m = cKDTree(pr).query(cm)[0]   # candidate faces vs reference surface
    d_r = cKDTree(pm).query(cr)[0]   # reference faces vs candidate surface
    sh = lambda d, ar, lo, hi: float(ar[(d >= lo) & (d < hi)].sum())
    p = wpercentile(d_m, area_m, [50, 75, 90, 95])
    return {
        "shared_m2": sh(d_m, area_m, 0, 0.01), "near_1_5cm_m2": sh(d_m, area_m, 0.01, 0.05),
        "new_m2": sh(d_m, area_m, 0.05, 1e9), "missing_m2": sh(d_r, area_r, 0.05, 1e9),
        "d50_mm": 1000 * p[0], "d75_mm": 1000 * p[1], "d90_mm": 1000 * p[2], "d95_mm": 1000 * p[3],
        "d50_within5cm_mm": 1000 * wpercentile(d_m[d_m < 0.05], area_m[d_m < 0.05], [50])[0],
    }


def basis(n):
    a = np.array([1.0, 0, 0]) if abs(n[0]) < 0.9 else np.array([0, 1.0, 0])
    u = np.cross(n, a); u /= np.linalg.norm(u)
    return u, np.cross(n, u)


def largest_piece(q, cell=0.04):
    """Largest 4-connected group of occupied 2D cells; returns a mask over q."""
    key = np.floor(q / cell).astype(np.int64)
    cells, inv = np.unique(key, axis=0, return_inverse=True)
    inv = inv.reshape(-1)
    lookup = {tuple(c): i for i, c in enumerate(cells)}
    label = -np.ones(len(cells), np.int64)
    best, best_size = -1, 0
    for s in range(len(cells)):
        if label[s] >= 0:
            continue
        stack, label[s], size = [s], s, 0
        while stack:
            i = stack.pop(); size += 1
            x, y = cells[i]
            for dx, dy in ((1, 0), (-1, 0), (0, 1), (0, -1), (1, 1), (-1, -1), (1, -1), (-1, 1)):
                j = lookup.get((x + dx, y + dy))
                if j is not None and label[j] < 0:
                    label[j] = s; stack.append(j)
        if size > best_size:
            best, best_size = s, size
    return label[inv] == best


def find_planes(v, f, max_planes=6, min_area=0.25, seed=7, ywin=None, horizontal_only=False):
    pts, nrm, _ = surface(v, f, 10000, seed)
    if ywin is not None:
        keep = (pts[:, 1] >= ywin[0]) & (pts[:, 1] <= ywin[1])
        if horizontal_only:
            keep &= np.abs(nrm[:, 1]) > 0.9
        pts, nrm = pts[keep], nrm[keep]
    rng = np.random.default_rng(seed)
    alive = np.ones(len(pts), bool)
    planes = []
    for _ in range(max_planes * 2):
        ids = np.flatnonzero(alive)
        if len(ids) < 1000:
            break
        best = None
        for s in rng.choice(ids, size=min(400, len(ids)), replace=False):
            n = nrm[s]
            if not np.isfinite(n).all() or np.linalg.norm(n) < 0.5:
                continue
            d = (pts[ids] - pts[s]) @ n
            inl = (np.abs(d) < 0.02) & (np.abs(nrm[ids] @ n) > 0.9)
            if best is None or inl.sum() > best[0]:
                best = (inl.sum(), n, pts[s])
        if best is None:
            break
        _, n, p0 = best
        inl = ids[(np.abs((pts[ids] - p0) @ n) < 0.02) & (np.abs(nrm[ids] @ n) > 0.9)]
        c = pts[inl].mean(0)
        n = np.linalg.svd(pts[inl] - c, full_matrices=False)[2][2]
        if horizontal_only:  # a level top: normal along gravity (y), height = median of inliers
            n = np.array([0.0, 1.0, 0.0])
            c = c.copy(); c[1] = np.median(pts[inl, 1])
        inl = ids[(np.abs((pts[ids] - c) @ n) < 0.02) & (np.abs(nrm[ids] @ n) > 0.9)]
        u, w = basis(n)
        q = np.c_[(pts[inl] - c) @ u, (pts[inl] - c) @ w]
        piece = largest_piece(q)
        alive[inl[piece]] = False
        area = piece.sum() / 10000
        if area < min_area:
            continue
        q = q[piece]
        hull = ConvexHull(q)
        if n[1] < 0:  # orient: up for horizontal, any consistent sign otherwise
            n = -n
        kind = "horizontal" if abs(n[1]) > 0.9 else ("vertical" if abs(n[1]) < 0.3 else "slanted")
        planes.append({"n": n, "c": c, "u": u, "w": w, "eq": hull.equations, "kind": kind,
                       "height": float(c[1]), "ref_area_m2": float(area),
                       "hull_area_m2": float(hull.volume)})
        if len(planes) >= max_planes:
            break
    return planes


def inside(pl, q, shrink=0.05):
    return np.all(q @ pl["eq"][:, :2].T + pl["eq"][:, 2] <= -shrink, axis=1)


def plane_metrics(pl, pts, nrm, cell=0.01):
    d = (pts - pl["c"]) @ pl["n"]
    q = np.c_[(pts - pl["c"]) @ pl["u"], (pts - pl["c"]) @ pl["w"]]
    sel = (np.abs(d) < 0.05) & inside(pl, q)
    # region cells: 1 cm grid over the shrunk hull
    lo, hi = q[sel].min(0) if sel.any() else (0, 0), q[sel].max(0) if sel.any() else (0, 0)
    hull_pts = pl["eq"]
    # grid from the hull's own extent (independent of the mesh)
    verts = []
    eq = pl["eq"]
    # bounding box of the hull: intersect pairs of edges is overkill; use a coarse scan
    g = np.mgrid[-6:6:0.05, -6:6:0.05].reshape(2, -1).T
    gin = g[inside(pl, g)]
    if len(gin) == 0:
        return None
    lo, hi = gin.min(0) - 0.05, gin.max(0) + 0.05
    xs = np.arange(lo[0], hi[0], cell) + cell / 2
    ys = np.arange(lo[1], hi[1], cell) + cell / 2
    grid = np.stack(np.meshgrid(xs, ys, indexing="ij"), -1).reshape(-1, 2)
    region = inside(pl, grid)
    ncell = int(region.sum())
    covered = np.zeros(len(grid), bool)
    if sel.any():
        ij = np.floor((q[sel] - [xs[0] - cell / 2, ys[0] - cell / 2]) / cell).astype(np.int64)
        ok = (ij[:, 0] >= 0) & (ij[:, 0] < len(xs)) & (ij[:, 1] >= 0) & (ij[:, 1] < len(ys))
        covered[ij[ok, 0] * len(ys) + ij[ok, 1]] = True
    holes = float((region & ~covered).sum()) / max(ncell, 1)
    out = {"region_m2": ncell * cell * cell, "holes_pct": 100 * holes, "samples": int(sel.sum())}
    if sel.sum() > 100:
        p = pts[sel]
        c = p.mean(0)
        n = np.linalg.svd(p - c, full_matrices=False)[2][2]
        r = (p - c) @ n
        out["rms_mm"] = 1000 * float(np.sqrt(np.mean(r * r)))
        out["robust_mm"] = 1000 * 1.4826 * float(np.median(np.abs(r - np.median(r))))
    return out


def edge_setup(planes, top=None):
    if top is None:
        hz = [p for p in planes if p["kind"] == "horizontal"]
        if len(hz) < 2:
            return None
        top = max(hz, key=lambda p: p["height"])
    best = None
    for p in planes:
        if p["kind"] != "vertical":
            continue
        d = np.cross(top["n"], p["n"]); d /= np.linalg.norm(d)
        # a point on both planes
        A = np.array([top["n"], p["n"], d]); b = np.array([top["n"] @ top["c"], p["n"] @ p["c"], d @ top["c"]])
        x0 = np.linalg.solve(A, b)
        ts = np.arange(-4, 4, 0.01)
        line = x0 + ts[:, None] * d
        def near(pl):
            q = np.c_[(line - pl["c"]) @ pl["u"], (line - pl["c"]) @ pl["w"]]
            return inside(pl, q, shrink=-0.06)  # hull grown by 6 cm
        both = near(top) & near(p)
        if both.sum() >= 20 and (best is None or both.sum() > best[0]):
            best = (both.sum(), p, line[both], d)
    if best is None:
        return None
    _, front, line, d = best
    return {"top": top, "front": front, "line": line, "dir": d}


def edge_metrics(e, pts, nrm):
    tree = cKDTree(pts)
    dist, _ = tree.query(e["line"], distance_upper_bound=0.08)
    corner = float(np.median(dist[np.isfinite(dist)])) if np.isfinite(dist).any() else float("nan")
    # samples within 8 cm of the line segment
    x0, d = e["line"][0], e["dir"]
    t = (pts - x0) @ d
    L = float(np.linalg.norm(e["line"][-1] - x0))
    perp = pts - x0 - t[:, None] * d
    near = (t >= 0) & (t <= L) & (np.linalg.norm(perp, axis=1) < 0.08)
    a1 = np.degrees(np.arccos(np.clip(np.abs(nrm[near] @ e["top"]["n"]), 0, 1)))
    a2 = np.degrees(np.arccos(np.clip(np.abs(nrm[near] @ e["front"]["n"]), 0, 1)))
    bevel = ((a1 > 30) & (a1 < 60) & (a2 > 30) & (a2 < 60)).sum()
    return {"edge_len_m": L, "bevel_mm": 1000 * bevel / SAMPLES_PER_M2 / max(L, 1e-6),
            "corner_mm": 1000 * corner}


SAMPLES_PER_M2 = 90000  # 9 per cm2: a 1 cm cell without a sample is a real hole


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--ref", required=True)
    ap.add_argument("--json", required=True)
    ap.add_argument("--edge", action="store_true")
    ap.add_argument("--edge-top", default="", help="lo,hi: find the top plane of the edge among "
                    "horizontal surface within this height window (cluttered tops are small)")
    ap.add_argument("--names", default="", help="comma-separated labels for the meshes")
    ap.add_argument("--min-vertices", type=int, default=9, help="drop pieces with fewer vertices (0: off)")
    ap.add_argument("meshes", nargs="+")
    a = ap.parse_args()
    names = a.names.split(",") if a.names else [os.path.basename(m) for m in a.meshes]
    vr, fr = load(a.ref)
    fr_raw = fr
    if a.min_vertices > 0:
        fr, _ = drop_small_pieces(vr, fr, a.min_vertices)
    planes = find_planes(vr, fr)
    edge = None
    if a.edge:
        top = None
        if a.edge_top:
            lo, hi = [float(x) for x in a.edge_top.split(",")]
            tops = find_planes(vr, fr, max_planes=1, min_area=0.03, ywin=(lo, hi), horizontal_only=True)
            top = tops[0] if tops else None
        edge = edge_setup(planes, top)
    result = {"ref": a.ref, "min_vertices": a.min_vertices, "planes": [{k: (v.tolist() if isinstance(v, np.ndarray) else v)
                                        for k, v in p.items() if k not in ("eq", "u", "w")} for p in planes],
              "edge": None if edge is None else {"len_m": float(np.linalg.norm(edge["line"][-1] - edge["line"][0])),
                                                 "top_height": edge["top"]["height"],
                                                 "top_area_m2": edge["top"]["ref_area_m2"],
                                                 "front_n": edge["front"]["n"].tolist(),
                                                 "start": edge["line"][0].tolist(), "end": edge["line"][-1].tolist()},
              "meshes": {}}
    for name, path in [("tango3dr", a.ref)] + list(zip(names, a.meshes)):
        v, f = (vr, fr_raw) if path == a.ref else load(path)
        r = {"obj": path, "raw_triangles": int(len(f))}
        if a.min_vertices > 0:
            f, r["raw_components"] = drop_small_pieces(v, f, a.min_vertices)
        g = mesh_stats.geometry_stats([tuple(x) for x in v], [tuple(x) for x in f], 0.0005)
        r.update({k: g[k] for k in ("triangles", "components", "largest_comp", "open_edge_share",
                                    "nonmanifold_edges", "area_m2")})
        if path != a.ref:
            r.update(vs_reference(vr, fr, v, f))
        pts, nrm, _ = surface(v, f, SAMPLES_PER_M2)
        r["planes"] = [plane_metrics(p, pts, nrm) for p in planes]
        if edge is not None:
            r["edge"] = edge_metrics(edge, pts, nrm)
        result["meshes"][name] = r
        print(name, json.dumps({k: (round(x, 3) if isinstance(x, float) else x) for k, x in r.items()
                                if k not in ("planes", "obj")}), flush=True)
    with open(a.json, "w") as fh:
        json.dump(result, fh, indent=1, default=float)


if __name__ == "__main__":
    sys.exit(main())
