#!/usr/bin/env python3
"""Textured models from the place of one of the scan's photos, beside that photo.

  python tools/engine_eval/texture_view.py DATASET FRAME OUT.jpg a.obj b.obj ... [--crop x0,y0,x1,y1] [--scale 0.5] [--back 0]
         [--labels photo,a,b]

The models are in the frame of the app's saved models. --crop: photo pixels; --back: metres behind the photo's place (then the
photo tile isn't comparable); a face seen from behind is drawn blue, nothing is white.
"""
import argparse, math, os
import numpy as np
from PIL import Image, ImageDraw
from textured_obj import obj

def camera(ds, frame):
    M = np.array(open('%s/%08d.mat' % (ds, frame)).read().split()[:16], float).reshape(4, 4).T
    k = open('%s/%08d.tms' % (ds, frame)).read().split()
    st = open(ds + '/state.txt').read().split()
    try: yaw = float(open(ds + '/rotation.txt').read().split()[0])
    except OSError: yaw = -90.0
    a = math.radians(yaw); s, c = math.sin(-a), math.cos(-a)
    return M, [float(x) for x in (k[2:6] if len(k) >= 6 else st[3:7])], np.array([[s, 0, -c], [0, 1, 0], [c, 0, s]])

def draw(path, M, K, R, crop, scale):
    v, vt, f, ft, m, tex = obj(path)
    ims = [np.asarray(Image.open(x).convert('RGB'), np.float32) for x in tex]
    p = (v - R @ M[:3, 3]) @ (R @ M[:3, :3])
    cx, cy, fx, fy = K; x0, y0, x1, y1 = crop
    W, H = int((x1 - x0) * scale), int((y1 - y0) * scale)
    z = np.maximum(p[:, 2], 1e-6)
    s = np.c_[(fx * p[:, 0] / z + cx + .5 - x0) * scale, (fy * p[:, 1] / z + cy + .5 - y0) * scale]
    t = s[f]; keep = (p[f][:, :, 2] > .05).all(1) & (t[:, :, 0].max(1) > 0) & (t[:, :, 1].max(1) > 0) & (t[:, :, 0].min(1) < W) & (t[:, :, 1].min(1) < H)
    t, ft, m, z3 = t[keep], ft[keep], m[keep], z[f[keep]]
    a = (t[:, 1, 0] - t[:, 0, 0]) * (t[:, 2, 1] - t[:, 0, 1]) - (t[:, 1, 1] - t[:, 0, 1]) * (t[:, 2, 0] - t[:, 0, 0])
    img = np.zeros((H * W, 3)); hits = np.zeros(H * W); zb = np.full(H * W, np.inf)
    n = np.random.default_rng(1)
    i = np.repeat(np.arange(len(t)), n.poisson(np.minimum(np.abs(a) / 2, W * H) * 12) + 1)
    r = n.random((2, len(i))); q = np.sqrt(r[0]); w = np.c_[1 - q, q * (1 - r[1]), q * r[1]]
    at = (w[:, :, None] * t[i]).sum(1); iz = (w / z3[i]); depth = 1 / iz.sum(1); u = iz * depth[:, None]
    ok = (at >= 0).all(1) & (at[:, 0] < W) & (at[:, 1] < H)
    i, at, depth, u = i[ok], at[ok], depth[ok], u[ok]
    px = at[:, 1].astype(int) * W + at[:, 0].astype(int); np.minimum.at(zb, px, depth)
    ok = depth <= zb[px] * 1.004; i, px, u = i[ok], px[ok], u[ok]
    uv = (u[:, :, None] * vt[ft[i]]).sum(1); col = np.zeros((len(i), 3))
    for k, im in enumerate(ims):
        g = m[i] == k; h, wd = im.shape[:2]
        x = np.clip(uv[g, 0] * wd - .5, 0, wd - 1.001); y = np.clip((1 - uv[g, 1]) * h - .5, 0, h - 1.001)
        X, Y = x.astype(int), y.astype(int); fx_, fy_ = (x - X)[:, None], (y - Y)[:, None]
        col[g] = (im[Y, X] * (1 - fx_) + im[Y, X + 1] * fx_) * (1 - fy_) + (im[Y + 1, X] * (1 - fx_) + im[Y + 1, X + 1] * fx_) * fy_
    col[a[i] > 0] = (60, 90, 200)
    for k in range(3): img[:, k] = np.bincount(px, col[:, k], H * W)
    hits = np.bincount(px, minlength=H * W)
    img = np.where(hits[:, None] > 0, img / np.maximum(hits, 1)[:, None], 255)
    return Image.fromarray(img.reshape(H, W, 3).astype(np.uint8))

if __name__ == '__main__':
    ap = argparse.ArgumentParser(); ap.add_argument('dataset'); ap.add_argument('frame', type=int); ap.add_argument('out'); ap.add_argument('models', nargs='+')
    ap.add_argument('--crop', default=''); ap.add_argument('--scale', type=float, default=.5); ap.add_argument('--back', type=float, default=0); ap.add_argument('--labels', default='')
    a = ap.parse_args()
    M, K, R = camera(a.dataset, a.frame); M = M.copy(); M[:3, 3] -= a.back * M[:3, 2]
    photo = Image.open('%s/%08d.jpg' % (a.dataset, a.frame)).convert('RGB')
    crop = [int(x) for x in a.crop.split(',')] if a.crop else [0, 0, *photo.size]
    size = (int((crop[2] - crop[0]) * a.scale), int((crop[3] - crop[1]) * a.scale))
    tiles = [photo.crop(crop).resize(size, Image.LANCZOS)] + [draw(p, M, K, R, crop, a.scale) for p in a.models]
    labels = a.labels.split(',') if a.labels else ['photo'] + [os.path.basename(p) for p in a.models]
    out = Image.new('RGB', ((size[0] + 6) * len(tiles), size[1] + 16), 'white')
    for i, (tile, label) in enumerate(zip(tiles, labels)):
        out.paste(tile, (i * (size[0] + 6), 16)); ImageDraw.Draw(out).text((i * (size[0] + 6) + 2, 2), label, fill=(0, 0, 0))
    out.save(a.out, quality=88)
