#!/usr/bin/env python3
"""The mesh on the screen at the end of a live scan, from the mesh previews (<n>.bin) in its dataset.

  python tools/engine_eval/live_mesh.py DATASET out.obj [--frames N]

Each <n>.bin holds the blocks that changed with frame n; the last version of every block is the mesh on the screen.
Datasets of scans made with Tango3DR (before 2026-12-23) give its live mesh, to compare the engines. Welded,
with vertex colours, in the frame of the app's OBJ export, as eval_parallax writes it.
"""
import argparse, os, struct

import numpy as np


def read_blocks(path):
    data = open(path, "rb").read()
    count, = struct.unpack_from("<i", data)
    at = 4 + 12 * count
    keys = np.frombuffer(data, "<i4", 3 * count, 4).reshape(-1, 3)
    for key in keys:
        faces, vertices = struct.unpack_from("<II", data, at)
        at += 8
        v = np.frombuffer(data, "<f4", 3 * vertices, at).reshape(-1, 3)
        at += 24 * vertices  # positions, normals
        c = np.frombuffer(data, "u1", 4 * vertices, at).reshape(-1, 4)
        at += 4 * vertices
        f = np.frombuffer(data, "<u4", 3 * faces, at).reshape(-1, 3)
        at += 12 * faces
        yield tuple(int(k) for k in key), (v, c, f)
    assert at == len(data), path


def live_mesh(dataset, frames=None):
    blocks = {}
    n = 0
    while os.path.exists(path := os.path.join(dataset, f"{n:08d}.bin")) and (frames is None or n < frames):
        blocks.update(read_blocks(path))
        n += 1
    v, c, f, base = [], [], [], 0
    for bv, bc, bf in blocks.values():
        v.append(bv); c.append(bc); f.append(bf + base)
        base += len(bv)
    return np.concatenate(v), np.concatenate(c), np.concatenate(f), len(blocks)


def main():
    p = argparse.ArgumentParser()
    p.add_argument("dataset")
    p.add_argument("out")
    p.add_argument("--frames", type=int)
    a = p.parse_args()
    v, c, f, blocks = live_mesh(a.dataset, a.frames)
    _, first, same = np.unique(np.round(v, 5), axis=0, return_index=True, return_inverse=True)
    v, c, f = v[first], c[first], same.reshape(-1)[f]
    f = f[(f[:, 0] != f[:, 1]) & (f[:, 1] != f[:, 2]) & (f[:, 0] != f[:, 2])]
    rotation = os.path.join(a.dataset, "rotation.txt")
    yaw = np.radians(float(open(rotation).read()) if os.path.exists(rotation) else -90.0)
    s, k = np.sin(-yaw), np.cos(-yaw)
    v = np.stack([v[:, 0] * s - v[:, 2] * k, v[:, 1], v[:, 0] * k + v[:, 2] * s], 1)
    with open(a.out, "w") as out:
        for p3, rgb in zip(v, c / 255):
            out.write("v %.5f %.5f %.5f %.3f %.3f %.3f\n" % (*p3, *rgb[:3]))
        for t in f + 1:
            out.write("f %d %d %d\n" % tuple(t))
    print(f"{blocks} blocks, {len(v)} vertices, {len(f)} triangles")


if __name__ == "__main__":
    main()
