import pickle, math, collections
d = pickle.load(open("build/aa.pkl", "rb"))
W = 512
for variant in ("closed", "half-open", "half-open-end", "pixel-centres"):
    st = collections.Counter(); miss = []
    for idx, (kind, col, v, sc) in enumerate(d["prims"]):
        if kind & 7 != d["LINE"] or not kind & d["BLENDED"]: continue
        (ax, ay), (bx, by) = [(a / 16, b / 16) for a, b in v]
        exx, eyy = bx - ax, by - ay; steep = abs(eyy) > abs(exx)
        cx0, cx1, cy0, cy1 = sc & 0x7FF, (sc >> 16) & 0x7FF, (sc >> 32) & 0x7FF, (sc >> 48) & 0x7FF
        lo, hi = sorted((ay, by)) if steep else sorted((ax, bx))
        for y in range(cy0, cy1 + 1):
            for x in range(cx0, cx1 + 1):
                i = y * W + x; p, b = d["ps2"][i], d["bg"][i]
                c = y if steep else x
                dd = (x - (ax + (y - ay) / eyy * exx)) if steep else (y - (ay + (x - ax) / exx * eyy))
                inr = {"closed": lo <= c <= hi, "half-open": lo <= c < hi, "half-open-end": lo < c <= hi,
                       "pixel-centres": math.ceil(lo - 0.5) <= c < math.ceil(hi - 0.5)}[variant]
                pred = math.floor(128 * (1 - abs(dd))) if inr and abs(dd) < 1 else None
                if pred == 0: pred = None
                got = None if p == b else (pred if pred is not None else 1)
                if pred is None and got is None: continue
                if pred is None or got is None:
                    st["extra on ps2" if pred is None else "missing on ps2"] += 1; miss.append((idx, x, y, c, lo, hi, pred, got))
                elif pred == got: st["right"] += 1
                else: st[f"off {got - pred:+d}"] += 1
    print(variant, sorted(st.items(), key=lambda kv: -kv[1])[:6])
    if variant == "half-open":
        for m in miss[:12]: print("  ", m)
