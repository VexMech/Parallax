#!/usr/bin/env python3
"""Does a textured model look like the photos of its scan, allowing small shifts?

  python tools/engine_eval/texture_match.py DATASET a.obj b.obj ... [--frames 10] [--shift 16] [--steady]

Each model is drawn from the place of some of the photos (texture_view.py): evenly spaced ones, or with --steady the one of
each tenth (--frames) of the scan during which the phone moved least. A blurred photo is a bad judge: a sharp texture matches it worse. Every 12 cm or so of the picture (64 x 64 photo
pixels) with some contrast is compared with the photo at the best of all shifts up to 16 pixels (--shift). Printed per model:
  match  mean correlation (1 = the same picture). Blur, double images and seams make it lower; colour and exposure do not
  bad    share of the places below 0.5
  shift  median distance of the best shift from the usual one in that photo (photo pixels): marks in the wrong place
"""
import argparse, os
import numpy as np
from scipy.ndimage import uniform_filter
from PIL import Image
from texture_view import camera, draw

ap = argparse.ArgumentParser(); ap.add_argument('dataset'); ap.add_argument('models', nargs='+'); ap.add_argument('--frames', type=int, default=10); ap.add_argument('--shift', type=int, default=16); ap.add_argument('--steady', action='store_true')
a = ap.parse_args()
n, W, H = map(int, open(a.dataset + '/state.txt').read().split()[:3])
S, B, R = 0.5, 32, a.shift // 2
total = {p: [[], []] for p in a.models}

def steady():
    """The photo of each part of the scan with the least turn (rad/s) + movement (m/s) between the photos before and after."""
    ok = [i for i in range(n) if all(os.path.exists('%s/%08d%s' % (a.dataset, i, e)) for e in ('.mat', '.tms', '.jpg'))]
    M = {i: camera(a.dataset, i)[0] for i in ok}; time = {i: float(open('%s/%08d.tms' % (a.dataset, i)).read().split()[0]) for i in ok}
    speed = {}
    for i in ok:
        if i - 1 not in M or i + 1 not in M: continue
        A, C = M[i - 1], M[i + 1]; turn = np.arccos(np.clip((np.sum(A[:3, :3] * C[:3, :3]) - 1) / 2, -1, 1))
        speed[i] = (turn + np.linalg.norm(A[:3, 3] - C[:3, 3])) / max(time[i + 1] - time[i - 1], 1e-3)
    return [min(part, key=speed.get) for part in np.array_split(sorted(speed), a.frames) if len(part)]

for f in steady() if a.steady else np.linspace(0, n - 1, a.frames + 2).astype(int)[1:-1]:
    if not os.path.exists('%s/%08d.mat' % (a.dataset, f)): continue
    M, K, turn = camera(a.dataset, f); size = (int(W * S), int(H * S))
    photo = np.asarray(Image.open('%s/%08d.jpg' % (a.dataset, f)).convert('L').resize(size, Image.BOX), np.float32)
    ys, xs = np.mgrid[R + B // 2:size[1] - R - B // 2:B, R + B // 2:size[0] - R - B // 2:B]
    box = lambda x: uniform_filter(x, B, mode='nearest')
    pm = box(photo); pv = box(photo * photo) - pm * pm
    use = (pv[ys, xs] > 36); shots = []
    for p in a.models:
        rgb = np.asarray(draw(p, M, K, turn, [0, 0, W, H], S), np.float32)
        solid = box((rgb.min(2) < 254).astype(np.float32))
        use &= solid[ys, xs] > .98; shots.append(rgb @ np.array([.299, .587, .114], np.float32))
    o = np.arange(-B // 2, B // 2, 2); oy, ox = np.meshgrid(o, o, indexing='ij'); yy, xx = ys[use], xs[use]
    look = lambda im, dy, dx: im[(yy + dy)[:, None] + oy.ravel(), (xx + dx)[:, None] + ox.ravel()]  # places x pixels
    q = look(photo, 0, 0); q = (q - q.mean(1, keepdims=True)) / q.std(1, keepdims=True)
    for p, im in zip(a.models, shots):
        best = np.full(len(yy), -1.); w = np.zeros((len(yy), 2))
        for dy in range(-R, R + 1):
            for dx in range(-R, R + 1):
                s = look(im, dy, dx); s = s - s.mean(1, keepdims=True)
                c = (q * s).mean(1) / np.maximum(s.std(1), 2)
                g = c > best; best[g] = c[g]; w[g] = (dy, dx)
        total[p][0].append(best); total[p][1].append(np.linalg.norm(w - np.median(w, 0), axis=1) / S if len(w) else [])
for p, (m, s) in total.items():
    m, s = np.concatenate(m), np.concatenate(s)
    print('%-22s match %.3f bad %.1f%% shift %.1f px | %d places' % ("/".join(p.replace("\\","/").split("/")[-3:])[-22:], m.mean(), 100 * (m < .5).mean(), np.median(s), len(m)))
