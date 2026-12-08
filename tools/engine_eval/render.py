#!/usr/bin/env python3
"""Offscreen renders of several meshes from the same viewpoints, side by side (small PNGs).

  python tools/engine_eval/render.py --dataset testdata/desk.dataset --frame 30 [--back 0.6]
         --out docs/engine_comparison/desk.png --labels "Tango3DR,fork 2 cm,..." a.obj b.obj ...

Viewpoint: the COLOR_CAMERA pose of a dataset frame (so the view matches what the phone saw),
moved --back metres backwards, in the OBJ export frame (rotation.txt yaw). Each mesh is drawn
twice: shaded grey geometry (shows detail and noise) and colour (vertex colours, or the texture
atlases of a textured OBJ such as the app's Tango3DR model). Software rendering: dense surface
samples z-buffered per pixel; no GPU or extra packages (numpy, scipy-free, Pillow).
"""
import argparse, os

import numpy as np
from PIL import Image, ImageDraw


def load_obj(path):
    """Vertices, vertex colours (or None), faces, per-face UV triples and texture ids."""
    v, vc, vt, faces, fuv, ftex = [], [], [], [], [], []
    mats, cur, mtllib = {}, -1, None
    with open(path, encoding="utf-8", errors="replace") as fh:
        for line in fh:
            if line.startswith("v "):
                p = line.split()
                v.append([float(x) for x in p[1:4]])
                if len(p) >= 7:
                    vc.append([float(x) for x in p[4:7]])
            elif line.startswith("vt "):
                vt.append([float(x) for x in line.split()[1:3]])
            elif line.startswith("f "):
                t = [x.split("/") for x in line.split()[1:]]
                for k in range(1, len(t) - 1):
                    tri = (t[0], t[k], t[k + 1])
                    faces.append([int(x[0]) - 1 for x in tri])
                    if len(tri[0]) > 1 and tri[0][1]:
                        fuv.append([int(x[1]) - 1 for x in tri])
                        ftex.append(cur)
            elif line.startswith("usemtl"):
                name = line.split(None, 1)[1].strip()
                cur = mats.setdefault(name, len(mats))
            elif line.startswith("mtllib"):
                mtllib = line.split(None, 1)[1].strip()
    v = np.array(v, np.float64)
    f = np.array(faces, np.int64).reshape(-1, 3)
    vc = np.array(vc, np.float64) if len(vc) == len(v) and len(v) else None
    tex = None
    if fuv and mtllib:
        images = {}
        mtl = os.path.join(os.path.dirname(path), mtllib)
        name = None
        if os.path.exists(mtl):
            for line in open(mtl, encoding="utf-8", errors="replace"):
                if line.startswith("newmtl"):
                    name = line.split(None, 1)[1].strip()
                elif line.strip().startswith("map_Kd") and name in mats:
                    img = os.path.join(os.path.dirname(path), line.split(None, 1)[1].strip())
                    if os.path.exists(img):
                        images[mats[name]] = np.asarray(Image.open(img).convert("RGB"), np.float64) / 255
        tex = (np.array(vt), np.array(fuv), np.array(ftex), images)
    return v, vc, f, tex


def samples(v, vc, f, tex, per_m2, seed=0):
    a, b, c = v[f[:, 0]], v[f[:, 1]], v[f[:, 2]]
    cr = np.cross(b - a, c - a)
    area = 0.5 * np.linalg.norm(cr, axis=1)
    n = cr / np.maximum(2 * area, 1e-12)[:, None]
    cnt = np.random.default_rng(seed).poisson(area * per_m2) + 1
    idx = np.repeat(np.arange(len(f)), cnt)
    r1, r2 = np.random.default_rng(seed + 1).random((2, len(idx)))
    s = np.sqrt(r1)
    w = np.stack([1 - s, s * (1 - r2), s * r2], 1)
    pts = w[:, :1] * a[idx] + w[:, 1:2] * b[idx] + w[:, 2:] * c[idx]
    col = np.full((len(idx), 3), 0.8)
    if vc is not None:
        col = w[:, :1] * vc[f[idx, 0]] + w[:, 1:2] * vc[f[idx, 1]] + w[:, 2:] * vc[f[idx, 2]]
    elif tex is not None:
        vt, fuv, ftex, images = tex
        uv = w[:, :1] * vt[fuv[idx, 0]] + w[:, 1:2] * vt[fuv[idx, 1]] + w[:, 2:] * vt[fuv[idx, 2]]
        for t, img in images.items():
            m = ftex[idx] == t
            h, wd = img.shape[:2]
            x = np.clip((uv[m, 0] * (wd - 1)).astype(int), 0, wd - 1)
            y = np.clip(((1 - uv[m, 1]) * (h - 1)).astype(int), 0, h - 1)
            col[m] = img[y, x]
    return pts, n[idx], col


def read_pose(dataset, frame):
    rows = [list(map(float, l.split())) for l in open(os.path.join(dataset, "%08d.mat" % frame)) if l.strip()]
    M = np.array(rows[:4]).T  # each line is a glm column
    yaw = np.radians(float(open(os.path.join(dataset, "rotation.txt")).read().split()[0]))
    s, c = np.sin(-yaw), np.cos(-yaw)
    R = np.array([[s, 0, -c], [0, 1, 0], [c, 0, s]])  # world -> export frame (exporter.cc)
    cam_R = R @ M[:3, :3]
    cam_t = R @ M[:3, 3]
    st = open(os.path.join(dataset, "state.txt")).read().split()
    tms = open(os.path.join(dataset, "%08d.tms" % frame)).read().split()
    K = [float(x) for x in tms[2:6]] if len(tms) >= 6 else [float(x) for x in st[3:7]]
    return cam_R, cam_t, K, int(st[1]), int(st[2])


def render(pts, nrm, col, cam_R, cam_t, K, W, H, scale, shaded):
    cx, cy, fx, fy = K
    p = (pts - cam_t) @ cam_R  # camera coords (x right, y down, z forward)
    ok = p[:, 2] > 0.05
    p, nrm, col = p[ok], nrm[ok], col[ok]
    u = (fx * p[:, 0] / p[:, 2] + cx) * scale
    v = (fy * p[:, 1] / p[:, 2] + cy) * scale
    w, h = int(W * scale), int(H * scale)
    x, y = u.astype(int), v.astype(int)
    ok = (x >= 0) & (y >= 0) & (x < w) & (y < h)
    x, y, z, nrm, col = x[ok], y[ok], p[ok, 2], nrm[ok], col[ok]
    pix = y * w + x
    zbuf = np.full(w * h, np.inf)
    np.minimum.at(zbuf, pix, z)
    front = z <= zbuf[pix] + 1e-9
    n_cam = nrm[front] @ cam_R
    light = np.abs(n_cam @ np.array([0.3, -0.4, -0.87]) / 1.0)  # two-sided, from upper-left-front
    shade = 0.25 + 0.75 * light
    img = np.ones((w * h, 3))
    if shaded:
        img[pix[front]] = (0.82 * shade)[:, None] * np.ones(3)
    else:
        img[pix[front]] = col[front] * (0.55 + 0.45 * light)[:, None]
    return (np.clip(img.reshape(h, w, 3), 0, 1) * 255).astype(np.uint8)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--dataset", required=True)
    ap.add_argument("--frame", type=int, required=True)
    ap.add_argument("--back", type=float, default=0.5)
    ap.add_argument("--up", type=float, default=0.0)
    ap.add_argument("--scale", type=float, default=0.25)
    ap.add_argument("--crop", default="", help="x0,y0,x1,y1 in output pixels (zoomed detail)")
    ap.add_argument("--zoom", type=float, default=1.0, help="focal length multiplier")
    ap.add_argument("--modes", default="shaded,colour")
    ap.add_argument("--density", type=float, default=600000, help="surface samples per m2")
    ap.add_argument("--labels", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("meshes", nargs="+")
    a = ap.parse_args()
    cam_R, cam_t, K, W, H = read_pose(a.dataset, a.frame)
    cam_t = cam_t - a.back * cam_R[:, 2] - a.up * cam_R[:, 1]
    K = [K[0], K[1], K[2] * a.zoom, K[3] * a.zoom]
    labels = a.labels.split(",")
    rows = []
    for mode in a.modes.split(","):
        tiles = []
        for path in a.meshes:
            v, vc, f, tex = load_obj(path)
            pts, nrm, col = samples(v, vc, f, tex, per_m2=a.density)
            img = render(pts, nrm, col, cam_R, cam_t, K, W, H, a.scale, mode == "shaded")
            if a.crop:
                x0, y0, x1, y1 = [int(t) for t in a.crop.split(",")]
                img = img[y0:y1, x0:x1]
            tiles.append(img)
        rows.append(tiles)
    if not a.crop:  # crop every tile to the union of what any tile shows
        mask = np.zeros(rows[0][0].shape[:2], bool)
        for tiles in rows:
            for img in tiles:
                mask |= img.min(2) < 250
        ys, xs = np.nonzero(mask)
        if len(ys):
            y0, y1, x0, x1 = ys.min(), ys.max() + 1, xs.min(), xs.max() + 1
            rows = [[img[y0:y1, x0:x1] for img in tiles] for tiles in rows]
    th, tw = rows[0][0].shape[:2]
    pad, top = 4, 18
    canvas = Image.new("RGB", (len(a.meshes) * (tw + pad) + pad, len(rows) * (th + pad + top) + pad), "white")
    draw = ImageDraw.Draw(canvas)
    for r, tiles in enumerate(rows):
        for c, img in enumerate(tiles):
            x = pad + c * (tw + pad)
            y = pad + r * (th + pad + top)
            draw.text((x + 2, y + 2), labels[c] if c < len(labels) else "", fill=(0, 0, 0))
            canvas.paste(Image.fromarray(img), (x, y + top))
    canvas = canvas.convert("P", palette=Image.ADAPTIVE, colors=255)
    canvas.save(a.out, optimize=True)
    print("wrote", a.out, canvas.size, os.path.getsize(a.out) // 1024, "KB")


if __name__ == "__main__":
    main()
