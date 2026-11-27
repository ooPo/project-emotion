import pickle, collections
d = pickle.load(open("build/aa.pkl", "rb"))
W = 512
def clip(poly, a, b, c):  # keep a*x+b*y+c >= 0
    out = []
    for i in range(len(poly)):
        p, q = poly[i], poly[(i + 1) % len(poly)]
        fp, fq = a*p[0]+b*p[1]+c, a*q[0]+b*q[1]+c
        if fp >= 0: out.append(p)
        if (fp >= 0) != (fq >= 0):
            t = fp / (fp - fq); out.append((p[0] + t*(q[0]-p[0]), p[1] + t*(q[1]-p[1])))
    return out
def area(poly):
    return abs(sum(poly[i][0]*poly[(i+1)%len(poly)][1] - poly[(i+1)%len(poly)][0]*poly[i][1] for i in range(len(poly)))) / 2
def coverage(tri, x, y, ox=0.0, oy=0.0):
    poly = [(x - .5 + ox, y - .5 + oy), (x + .5 + ox, y - .5 + oy), (x + .5 + ox, y + .5 + oy), (x - .5 + ox, y + .5 + oy)]
    (x0, y0), (x1, y1), (x2, y2) = tri
    s = 1 if (x1-x0)*(y2-y0) - (x2-x0)*(y1-y0) > 0 else -1
    for (ax, ay), (bx, by) in ((tri[0], tri[1]), (tri[1], tri[2]), (tri[2], tri[0])):
        poly = clip(poly, -(by-ay)*s, (bx-ax)*s, ((by-ay)*ax - (bx-ax)*ay)*s)
        if not poly: return 0
    return area(poly)
rows = []
for idx, (kind, col, v, sc) in enumerate(d["prims"]):
    if kind & 7 == d["LINE"]: continue
    blended = bool(kind & d["BLENDED"])
    tri = [(a / 16, b / 16) for a, b in v]
    cx0, cx1, cy0, cy1 = sc & 0x7FF, (sc >> 16) & 0x7FF, (sc >> 32) & 0x7FF, (sc >> 48) & 0x7FF
    for y in range(cy0, cy1 + 1):
        for x in range(cx0, cx1 + 1):
            i = y * W + x
            p, b, e = d["ps2"][i], d["bg"][i], d["emu"][i]
            cov = coverage(tri, x, y)
            if p == e and p == b and cov == 0: continue
            rows.append((idx, blended, x, y, cov, p, b, e, col))
pickle.dump(rows, open("build/aa-rows.pkl", "wb"))
# summary by category
cat = collections.Counter()
for idx, bl, x, y, cov, p, b, e, col in rows:
    drawn_emu = e != b
    k = ("bl" if bl else "op", "emu-drawn" if drawn_emu else "emu-not", "ps2=emu" if p == e else ("ps2=bg" if p == b else "ps2-other"), "full" if cov > 0.999 else ("zero" if cov == 0 else "part"))
    cat[k] += 1
for k, n in sorted(cat.items()): print(k, n)
