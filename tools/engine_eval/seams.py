#!/usr/bin/env python3
"""How visible are the seams of a textured model?

  python tools/engine_eval/seams.py a.obj b.obj ... [--seen MODEL.obj VIEWS.txt]

Points along the edges of the mesh: the colour 2 mm to one side against 2 mm to the other side, on seams (the texture jumps
to another place) and, for comparison, on the other edges. Edges sharper than 40 degrees are left out. Printed per model:
  seams  length per m2 of surface
  step   mean difference in brightness (0..255) on seams : on the other edges. The same = seams don't show
  big    share of the length where it is over 20, the same way
--seen: only edges whose two triangles both have a photo, by VIEWS.txt that eval_texture --views wrote for MODEL.obj; the other
models must have the same triangles, in any order. What no photo shows is smooth and makes the mean lower.
"""
import argparse
import numpy as np
from scipy.spatial import cKDTree
from PIL import Image
from textured_obj import obj
from texture_detail import bil, grey

ap = argparse.ArgumentParser(); ap.add_argument('models', nargs='+'); ap.add_argument('--seen', nargs=2)
a = ap.parse_args()
if a.seen:
    v, _, f, _, _, _ = obj(a.seen[0]); tree = cKDTree(v[f].mean(1)); shown = np.loadtxt(a.seen[1], dtype=int) >= 0
for path in a.models:
    v, vt, f, ft, m, tex = obj(path)
    has = np.ones(len(f), bool)
    if a.seen: d, i = tree.query(v[f].mean(1)); has = shown[i] & (d < 1e-4); print('%.1f %% of the triangles have a photo, %.1f %% not found' % (100 * has.mean(), 100 * (d >= 1e-4).mean()))
    ims = [grey(t) for t in tex]
    _, w = np.unique(np.round(v, 5), axis=0, return_inverse=True); w = w.ravel()[f]
    A = np.cross(v[f[:, 1]] - v[f[:, 0]], v[f[:, 2]] - v[f[:, 0]]); size = np.linalg.norm(A, axis=1); N = A / np.maximum(size, 1e-20)[:, None]
    e = np.concatenate([np.c_[w[:, k], w[:, (k + 1) % 3]] for k in range(3)]); t = np.tile(np.arange(len(f)), 3); c = np.repeat(np.arange(3), len(f))
    key = e.min(1).astype(np.int64) * (w.max() + 1) + e.max(1); order = np.argsort(key, kind='stable'); key, t, c = key[order], t[order], c[order]
    first = np.r_[True, key[1:] != key[:-1]]; start = np.where(first)[0]; pair = start[np.diff(np.r_[start, len(key)]) == 2]
    ta, ca, tb, cb = t[pair], c[pair], t[pair + 1], c[pair + 1]
    ok = (size[ta] > 1e-9) & (size[tb] > 1e-9) & (w[ta, ca] == w[tb, (cb + 1) % 3]) & ((N[ta] * N[tb]).sum(1) > .77) & has[ta] & has[tb]; ta, ca, tb, cb = ta[ok], ca[ok], tb[ok], cb[ok]
    uv = lambda t, c: vt[ft[t, c % 3]]
    seam = (np.abs(uv(ta, ca) - uv(tb, cb + 1)).max(1) > 1e-5) | (np.abs(uv(ta, ca + 1) - uv(tb, cb)).max(1) > 1e-5) | (m[ta] != m[tb])
    P = lambda t, c: v[f[t, c % 3]]
    long = np.linalg.norm(P(ta, ca + 1) - P(ta, ca), axis=1); g = np.random.default_rng(1)
    pick = g.choice(len(ta), 400000, p=long / long.sum()); r = g.random(len(pick)) * .8 + .1
    def colour(t, c, along):  # 2 mm into triangle t from its edge c
        height = size[t] / np.maximum(np.linalg.norm(P(t, c + 1) - P(t, c), axis=1), 1e-9); d = .002 / np.maximum(height, 1e-9)
        z = (uv(t, c) * (1 - along)[:, None] + uv(t, c + 1) * along[:, None]) * (1 - d)[:, None] + uv(t, c + 2) * d[:, None]; o = np.zeros(len(t))
        for k, im in enumerate(ims): q = m[t] == k; o[q] = bil(im, z[q, 0] * im.shape[1] - .5, (1 - z[q, 1]) * im.shape[0] - .5)
        return o, d < .8
    (x, in_a), (y, in_b) = colour(ta[pick], ca[pick], r), colour(tb[pick], cb[pick], 1 - r)
    use = in_a & in_b; s = seam[pick][use]; step = np.abs(x - y)[use]
    print('%-30s seams %.1f m/m2 step %.1f : %.1f big %.1f%% : %.1f%%' % (path.replace('\\', '/')[-30:], long[seam].sum() / (size[has].sum() / 2), step[s].mean(), step[~s].mean(), 100 * (step[s] > 20).mean(), 100 * (step[~s] > 20).mean()))
