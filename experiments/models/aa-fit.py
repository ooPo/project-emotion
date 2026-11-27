import pickle, math, collections
d = pickle.load(open("build/aa.pkl", "rb"))
rows = pickle.load(open("build/aa-rows.pkl", "rb"))
prims = d["prims"]
pts = []
for idx, bl, x, y, cov, p, b, e, col in rows:
    if bl or p == b: continue
    a = (p >> 24) & 0xFF
    tri = [(u / 16, w / 16) for u, w in prims[idx][2]]
    (x0, y0), (x1, y1), (x2, y2) = tri
    s = 1 if (x1-x0)*(y2-y0) - (x2-x0)*(y1-y0) > 0 else -1
    pts.append((a, x, y, tri, s))
def dists(tri, s, px, py):
    out = []
    for (ax, ay), (bx, by) in ((tri[0], tri[1]), (tri[1], tri[2]), (tri[2], tri[0])):
        ex, ey = bx - ax, by - ay
        f = (ex * (py - ay) - ey * (px - ax)) * s  # >0 inside
        L = math.hypot(ex, ey)
        major = max(abs(ex), abs(ey))
        out.append((f / L, f / major))   # perpendicular, and along minor axis (x for steep, y for flat)
    return out
for ox, oy in ((0, 0), (0.5, 0.5), (-0.5, -0.5), (0.5, 0), (0, 0.5)):
    for which, label in ((0, "perp"), (1, "axis")):
        res = []
        for a, x, y, tri, s in pts:
            ds = dists(tri, s, x + ox, y + oy)
            dmin = min(dd[which] for dd in ds)
            res.append((dmin, a))
        # linear fit a = c0 + c1*d over a in (1..127)
        sel = [(dd, a) for dd, a in res if 0 < a < 128]
        n = len(sel); sx = sum(dd for dd, _ in sel); sy = sum(a for _, a in sel)
        sxx = sum(dd*dd for dd, _ in sel); sxy = sum(dd*a for dd, a in sel)
        c1 = (n*sxy - sx*sy) / (n*sxx - sx*sx); c0 = (sy - c1*sx) / n
        err = math.sqrt(sum((a - c0 - c1*dd)**2 for dd, a in sel) / n)
        print(f"offset {ox},{oy} {label}: a = {c0:.1f} + {c1:.1f} d, rms {err:.2f} over {n}")
