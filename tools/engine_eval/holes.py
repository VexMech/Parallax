#!/usr/bin/env python3
"""Open edges of models: their length, and how much of it belongs to small holes.

  python tools/engine_eval/holes.py a.obj b.obj ...

Vertices are welded at 0.1 mm. Every open edge is followed around its border; a border's size is the diagonal of its box.
"""
import collections
import sys

import numpy as np


def load(path):
    v, f = [], []
    for line in open(path, errors="replace"):
        if line[:2] == "v ":
            v.append([float(x) for x in line.split()[1:4]])
        elif line[:2] == "f ":
            f.append([int(x.split("/")[0]) - 1 for x in line.split()[1:4]])
    v, same = np.unique(np.round(np.array(v), 4), axis=0, return_inverse=True)
    f = same.reshape(-1)[np.array(f)]
    return v, f[(f[:, 0] != f[:, 1]) & (f[:, 1] != f[:, 2]) & (f[:, 0] != f[:, 2])]


def borders(f):
    """Closed loops of vertices along the open edges."""
    edges = set(map(tuple, np.concatenate([f[:, [0, 1]], f[:, [1, 2]], f[:, [2, 0]]]).tolist()))
    following = collections.defaultdict(list)
    for a, b in edges:
        if (b, a) not in edges:
            following[a].append(b)
    loops = []
    for start in list(following):
        while following[start]:
            path, position = [start], {start: 0}
            while following[path[-1]]:
                n = following[path[-1]].pop()
                if n in position:
                    loop = path[position[n]:]
                    loops.append(loop)
                    for q in loop[1:]:
                        del position[q]
                    path = path[:position[n] + 1]
                else:
                    position[n] = len(path)
                    path.append(n)
    return loops


for name in sys.argv[1:]:
    v, f = load(name)
    points = [v[loop] for loop in borders(f)]
    length = np.array([np.linalg.norm(p - np.roll(p, -1, 0), axis=1).sum() for p in points])
    size = np.array([np.linalg.norm(p.max(0) - p.min(0)) for p in points])
    small = ", ".join("< %d cm: %d holes, %.1f m" % (s, (size < s / 100).sum(), length[size < s / 100].sum()) for s in (3, 5, 8, 12))
    print("%s: %d triangles, open edges %.1f m; %s" % (name, len(f), length.sum(), small))
