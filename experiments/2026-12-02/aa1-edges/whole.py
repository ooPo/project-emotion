"""The edge rule in Python on a set of whole triangles (ask.py's `triangles`), nothing fitted,
with what's still open as choices: scored by the kind of edge a fringe pixel is laid to. A
pixel between the console's 0 and 128 is laid to the edge whose pixel nearest outside it is,
away from the edge's ends (two pixels) and where only one edge claims it.

usage: whole.py <name>"""
import pickle, sys, collections, itertools
name = sys.argv[1]
kind, side, tris, P, _ = pickle.load(open(f"build/aa1/{name}.pkl", "rb"))
W = 512; U = 1 << 17
def setup(u, v, o, choice, tri):
    ex, ey = v[0] - u[0], v[1] - u[1]
    steep = abs(ey) >= abs(ex); major = max(abs(ex), abs(ey))
    Mi, mi = (1, 0) if steep else (0, 1)
    dM, dm = v[Mi] - u[Mi], v[mi] - u[mi]
    inward = ((-ey if steep else ex) * o) > 0
    num = (-dm if dM < 0 else dm) * U; mag = abs(num); r = (2 * mag + major) // (2 * major)
    s = -r if num < 0 else r; up = (r + 63) // 64 * 64; D = -up if num < 0 else up
    first = (u[Mi] < v[Mi]) if u[mi] == v[mi] else ((u[mi] < v[mi]) == inward)
    O, other = (u, v) if first else (v, u)
    left_end = inward if steep else O[0] < other[0]
    top_end = (O[1] < other[1]) if steep else inward
    gx = choice.get("gx", lambda O, tri, left_end: O[0])(O, tri, left_end)
    if "left_end" in choice: left_end = choice["left_end"](O, other, tri, inward, steep)
    g = ((gx // 16) + (1 if left_end else 2)) & ~1
    return dict(steep=steep, inward=inward, s=s, D=D, om=O[mi], oM=O[Mi], g=g, j0=2 if left_end else 1, r0=0 if top_end else 1,
                t=0 if major & (major - 1) == 0 else 1, major=major)
def cover(e, x, y):
    k = (x - e["g"]) & 3
    if e["steep"]:
        row = (y & ~1) | e["r0"]
        line = e["om"] * U + (row * 16 - e["oM"]) * e["s"] + (y - row) * e["D"] * 16
        steps = k - e["j0"] if e["inward"] else e["j0"] - k
    else:
        col = x - k + e["j0"]
        line = e["om"] * U + (col * 16 - e["oM"]) * e["s"] + (k - e["j0"]) * e["D"] * 16
        steps = (y & 1) - e["r0"] if e["inward"] else e["r0"] - (y & 1)
    pixel = x if e["steep"] else y
    c = 2048 * (pixel + 1) + (-line) // 1024 - e["t"] * steps if e["inward"] else line // 1024 - 2048 * (pixel - 1) - e["t"] * steps
    return max(0, min(128, c >> 4))
# the pixels, each laid to one edge
pixels = []
for ti, (frame, cell, a, b, c) in enumerate(tris):
    x0, y0 = cell % 8 * 64, cell // 8 * 64
    area = (b[0] - a[0]) * (c[1] - a[1]) - (c[0] - a[0]) * (b[1] - a[1])
    if area == 0: continue
    o = 1 if area > 0 else -1
    es = ((a, b), (b, c), (c, a))
    tall = max((abs(q[1] - p[1]), i) for i, (p, q) in enumerate(es))[1]
    wide = max((abs(q[0] - p[0]), i) for i, (p, q) in enumerate(es))[1]
    for y in range(y0, y0 + 64):
        for x in range(x0, x0 + 64):
            p = P[frame][y * W + x] >> 24
            if p in (0, 128): continue
            claims = []
            for i, (u, v) in enumerate(es):
                ex, ey = v[0] - u[0], v[1] - u[1]; major = max(abs(ex), abs(ey))
                if major == 0: continue
                inside = (ex * (y * 16 - u[1]) - ey * (x * 16 - u[0])) * o
                steep = abs(ey) >= abs(ex); along = y * 16 if steep else x * 16
                lo, hi = (min(u[1], v[1]), max(u[1], v[1])) if steep else (min(u[0], v[0]), max(u[0], v[0]))
                if -16 * major <= inside <= 0 and lo - 16 <= along <= hi + 16: claims.append((i, min(along - lo, hi - along)))
            if len(claims) != 1 or claims[0][1] < 32: continue
            i = claims[0][0]
            pixels.append((ti, i, x, y, p, o, i == tall, i == wide))
print(len(pixels), "pixels away from ends and corners")
def score(choice, label):
    total = collections.Counter(); ok = collections.Counter(); cache = {}
    for ti, i, x, y, p, o, tall, wide in pixels:
        if (ti, i) not in cache:
            frame, cell, a, b, c = tris[ti]; es = ((a, b), (b, c), (c, a))
            cache[(ti, i)] = setup(es[i][0], es[i][1], o, choice, (a, b, c))
        e = cache[(ti, i)]
        key = ("steep" if e["steep"] else "shallow", (("left" if e["inward"] else "right") if e["steep"] else ("top" if e["inward"] else "bottom")),
               "tallest" if tall else "", "widest" if wide else "")
        total[key] += 1; ok[key] += cover(e, x, y) == p
    print(label, sum(ok.values()), "of", sum(total.values()))
    for key in sorted(total): print(f"     {' '.join(key):36} {total[key] - ok[key]:4} wrong of {total[key]:5}")
if __name__ == "__main__":
    score({}, "as the emulator:")
