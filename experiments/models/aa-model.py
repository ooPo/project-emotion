import pickle, math, collections
d = pickle.load(open("build/aa.pkl", "rb"))
W = 512
def edges(tri):
    (x0, y0), (x1, y1), (x2, y2) = tri
    s = 1 if (x1-x0)*(y2-y0) - (x2-x0)*(y1-y0) > 0 else -1
    out = []
    for (ax, ay), (bx, by) in ((tri[0], tri[1]), (tri[1], tri[2]), (tri[2], tri[0])):
        ex, ey = bx - ax, by - ay
        out.append((ax, ay, ex, ey, s, max(abs(ex), abs(ey))))
    return out
def dvals(es, px, py):
    return [((ex * (py - ay) - ey * (px - ax)) * s) / m for ax, ay, ex, ey, s, m in es]
stats = collections.Counter(); bad = []
for mode in ("floor", "round"):
    stats = collections.Counter()
    for idx, (kind, col, v, sc) in enumerate(d["prims"]):
        if kind & 7 == d["LINE"] or kind & d["BLENDED"]: continue
        tri = [(a / 16, b / 16) for a, b in v]; es = edges(tri)
        cx0, cx1, cy0, cy1 = sc & 0x7FF, (sc >> 16) & 0x7FF, (sc >> 32) & 0x7FF, (sc >> 48) & 0x7FF
        for y in range(cy0, cy1 + 1):
            for x in range(cx0, cx1 + 1):
                i = y * W + x; p, b, e = d["ps2"][i], d["bg"][i], d["emu"][i]
                normal = e != b
                ds = dvals(es, x, y)
                dm = min(ds)
                if normal: pred = 128
                elif dm > -1:
                    v_ = 128 + 128 * dm
                    pred = math.floor(v_) if mode == "floor" else math.floor(v_ + 0.5)
                    if pred <= 0: pred = None
                else: pred = None
                got = None if p == b else (p >> 24) & 0xFF
                if pred is None and got is None: continue
                if pred is None or got is None: stats["set wrong" + (" (extra on ps2)" if pred is None else " (missing on ps2)")] += 1
                elif pred == got: stats["alpha right"] += 1
                else: stats[f"alpha off {got - pred:+d}"] += 1
    print(mode, sorted(stats.items(), key=lambda kv: -kv[1])[:10])
