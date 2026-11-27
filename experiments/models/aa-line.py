import pickle, math, collections
d = pickle.load(open("build/aa.pkl", "rb"))
W = 512
out = collections.Counter(); ex = []
for idx, (kind, col, v, sc) in enumerate(d["prims"]):
    if kind & 7 != d["LINE"]: continue
    bl = bool(kind & d["BLENDED"])
    (ax, ay), (bx, by) = [(a / 16, b / 16) for a, b in v]
    exx, eyy = bx - ax, by - ay; steep = abs(eyy) > abs(exx)
    cx0, cx1, cy0, cy1 = sc & 0x7FF, (sc >> 16) & 0x7FF, (sc >> 32) & 0x7FF, (sc >> 48) & 0x7FF
    for y in range(cy0, cy1 + 1):
        for x in range(cx0, cx1 + 1):
            i = y * W + x; p, b, e = d["ps2"][i], d["bg"][i], d["emu"][i]
            if p == b and e == b: continue
            # minor-axis offset of the centre from the line, and position along major axis
            if steep:
                t = (y - ay) / eyy; dd = x - (ax + t * exx)
            else:
                t = (x - ax) / exx; dd = y - (ay + t * eyy)
            a = (p >> 24) & 0xFF if p != b else None
            if len(ex) < 40 and not bl: ex.append((idx, x, y, round(t, 2), round(dd, 3), "emu" if e != b else "-", a))
            if not bl and p != b and 0.02 < t < 0.98:
                out[(round(dd * 8) / 8, a // 8 * 8 if a is not None else None)] += 1
for e_ in ex: print(e_)
