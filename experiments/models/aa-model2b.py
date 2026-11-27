import pickle, math, collections
exec(open("experiments/models/aa-model.py").read().split("stats = collections.Counter(); bad")[0])
def run(variant):
    stats = collections.Counter(); misses = []
    for idx, (kind, col, v, sc) in enumerate(d["prims"]):
        if kind & 7 == d["LINE"] or not kind & d["BLENDED"]: continue
        tri = [(a / 16, b / 16) for a, b in v]; es = edges(tri)
        cx0, cx1, cy0, cy1 = sc & 0x7FF, (sc >> 16) & 0x7FF, (sc >> 32) & 0x7FF, (sc >> 48) & 0x7FF
        for y in range(cy0, cy1 + 1):
            for x in range(cx0, cx1 + 1):
                i = y * W + x; p, b, e = d["ps2"][i], d["bg"][i], d["emu"][i]
                normal = e != b
                cands = []
                for (ax, ay, ex, ey, s, m), dv in zip(es, dvals(es, x, y)):
                    if not (-1 < dv < 0): continue
                    steep = abs(ey) >= abs(ex)
                    lo, hi = (min(ay, ay + ey), max(ay, ay + ey)) if steep else (min(ax, ax + ex), max(ax, ax + ex))
                    c = y if steep else x
                    if variant >= 1 and not (lo <= c <= hi): continue
                    if variant == 2 and not (lo <= c < hi): continue
                    if variant == 3 and not (math.ceil(lo) <= c <= math.floor(hi)): continue
                    cands.append(dv)
                neg = sum(1 for dv in dvals(es, x, y) if dv < 0)
                if normal: pred = 128
                elif cands:
                    pred = math.floor(128 + 128 * min(cands)) if variant != 4 else None
                    if variant == 4: pred = math.floor(128 + 128 * min(cands)) if neg == 1 else None
                    if pred is not None and pred <= 0: pred = None
                else: pred = None
                got = None if p == b else (pred if pred is not None else 1)
                if pred is None and got is None: continue
                if pred is None or got is None:
                    stats["extra on ps2" if pred is None else "missing on ps2"] += 1
                    misses.append((idx, x, y, pred, got, [round(dv, 2) for dv in dvals(es, x, y)]))
                elif pred == got: stats["right"] += 1
                else: stats[f"off {got - pred:+d}"] += 1
    return stats, misses
for variant in (0, 1, 2, 3):
    st, ms = run(variant)
    print(variant, sorted(st.items(), key=lambda kv: -kv[1])[:6])
st, ms = run(1)
for m in ms[:15]: print(m)
