"""Which pieces of the rule hold on whole triangles' steep edges, with the line free to shift:
for each way of making the other row's offset, each row of a pair on the line, with and
without the columns' shortfall, and the best of the four group starts, how many edges have
every pixel met.  usage: whole6.py <name> [steep|shallow]"""
import sys, collections, itertools
want = sys.argv[2] if len(sys.argv) > 2 else "steep"
sys.argv = sys.argv[:2]
from whole import *
by = collections.defaultdict(list)
for ti, i, x, y, p, o, tall, wide in pixels: by[(ti, i)].append((x, y, p, o))
def window(e, v):
    lo, hi = -10**9, 10**9
    for x, y, p, o in v:
        k = (x - e["g"]) & 3
        if e["steep"]:
            row = (y & ~1) | e["r0"]; line = e["om"] * U + (row * 16 - e["oM"]) * e["s"] + (y - row) * e["D"] * 16
            steps = k - e["j0"] if e["inward"] else e["j0"] - k
        else:
            col = x - k + e["j0"]; line = e["om"] * U + (col * 16 - e["oM"]) * e["s"] + (k - e["j0"]) * e["D"] * 16
            steps = (y & 1) - e["r0"] if e["inward"] else e["r0"] - (y & 1)
        pixel = x if e["steep"] else y
        if e["inward"]:
            A = 2048 * (pixel + 1) - e["t"] * steps; l, h = (A - 16 * p - 16) * 1024 - line + 1, (A - 16 * p) * 1024 - line
        else:
            A = -2048 * (pixel - 1) - e["t"] * steps; l, h = line - ((16 * p - A + 16) * 1024 - 1), line - (16 * p - A) * 1024
        lo, hi = max(lo, l), min(hi, h)
    return lo, hi
sgn = lambda s: 1 if s >= 0 else -1
WAYS = {"away": lambda s: sgn(s) * (-(-abs(s) // 64) * 64), "exact": lambda s: s, "toward": lambda s: sgn(s) * (abs(s) // 64 * 64),
        "near": lambda s: sgn(s) * ((abs(s) + 32) // 64 * 64), "floor": lambda s: s // 64 * 64, "ceil": lambda s: -(-s // 64) * 64}
met = collections.Counter(); n = 0
for (ti, i), v in sorted(by.items()):
    if len(v) < 16: continue
    frame, cell, a, b, c = tris[ti]; es = ((a, b), (b, c), (c, a))
    e = setup(es[i][0], es[i][1], v[0][3], {}, (a, b, c))
    if e["steep"] != (want == "steep"): continue
    n += 1
    for way, r0, t, j0 in itertools.product(WAYS, (0, 1), (0, 1), (range(4) if want == "shallow" else (2,))):
        best = False
        for G in range(4):
            lo, hi = window(dict(e, g=G, j0=j0 if want == "shallow" else (2 if e["inward"] else 1), D=WAYS[way](e["s"]), r0=r0, t=t), v)
            best = best or lo <= hi
        rel = "as the rule" if r0 == e["r0"] else "the other"
        met[(way, rel, t) + ((j0 - e["j0"]) % 4,) * (want == "shallow")] += best
print(n, want, "edges of 16 pixels or more")
for k, vv in sorted(met.items(), key=lambda z: -z[1])[:16]: print("   ", k, vv)
