"""For each edge of a set of whole triangles: how far inward of the rule's line (in 1/2^21 of a
pixel, 1024 to a unit of coverage's 1/2^11) the console's must be to meet every pixel laid to
it, beside the slope and where the outermost vertex sits.  usage: whole3.py <name>"""
import sys, collections
sys.argv = sys.argv[:2]
from whole import *
by = collections.defaultdict(list)
for ti, i, x, y, p, o, tall, wide in pixels: by[(ti, i)].append((x, y, p, o))
out = []
for (ti, i), v in by.items():
    frame, cell, a, b, c = tris[ti]; es = ((a, b), (b, c), (c, a))
    e = setup(es[i][0], es[i][1], v[0][3], {}, (a, b, c))
    lo, hi = -10**9, 10**9
    for x, y, p, o in v:
        # cover() with the line moved d inward: find d's range giving p
        k = (x - e["g"]) & 3
        if e["steep"]:
            row = (y & ~1) | e["r0"]; line = e["om"] * U + (row * 16 - e["oM"]) * e["s"] + (y - row) * e["D"] * 16
            steps = k - e["j0"] if e["inward"] else e["j0"] - k
        else:
            col = x - k + e["j0"]; line = e["om"] * U + (col * 16 - e["oM"]) * e["s"] + (k - e["j0"]) * e["D"] * 16
            steps = (y & 1) - e["r0"] if e["inward"] else e["r0"] - (y & 1)
        pixel = x if e["steep"] else y
        if e["inward"]:
            # p = (2048 (pixel + 1) - ceil((line + d) / 1024) - t steps) >> 4
            A = 2048 * (pixel + 1) - e["t"] * steps          # ceil(...) in [A - 16 p - 15, A - 16 p]
            l, h = (A - 16 * p - 16) * 1024 - line + 1, (A - 16 * p) * 1024 - line
        else:
            A = -2048 * (pixel - 1) - e["t"] * steps         # floor((line - d) / 1024) in [16 p - A, 16 p - A + 15]
            l, h = line - ((16 * p - A + 16) * 1024 - 1), line - (16 * p - A) * 1024
        lo, hi = max(lo, l), min(hi, h)
    out.append((e["steep"], e["inward"], abs(e["s"]), e["s"] > 0, lo, hi, len(v), e["major"], e["om"] % 16, e["oM"] % 16))
for steep in (True, False):
    print("steep" if steep else "shallow", "(inward, |s|, s > 0): window of the shift inward; pixels, length, outer vertex's fractions")
    for o in sorted(r for r in out if r[0] == steep and r[6] >= 12):
        print(f"   {o[1]!s:5} {o[2]:6} {o[3]!s:5} [{o[4]:6},{o[5]:6}]{'  UNMET' if o[4] > o[5] else ''}   {o[6]:3} {o[7]:4} {o[8]:2} {o[9]:2}")
