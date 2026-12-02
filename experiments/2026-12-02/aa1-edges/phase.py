"""The per-column error against the column's place, by several origins, modulo 4 pixels: which
origin makes the sawtooth line up?"""
import pickle, sys, collections, statistics
name = sys.argv[1]
runs = pickle.load(open(f"build/aa1/{name}-runs.pkl", "rb")); rows = pickle.load(open(f"build/aa1/{name}-rows.pkl", "rb"))
edge = {(r[0], r[1]): (r[9], r[10]) for r in rows}
def table(title, origin, period=4.0, bins=8):
    out = {}
    for sign in (1, -1):
        b = collections.defaultdict(list)
        for (f, bd, px), (lo, hi, n, y0, y1) in runs.items():
            a, bb = edge[(f, bd)]
            if (bb[0] > a[0]) != (sign > 0) or hi - lo > 0.12 or lo >= hi: continue
            t = (px + 0.5 - origin(a, bb, bd)) * sign
            b[int((t % period) / period * bins)].append((lo + hi) / 2)
        out[sign] = b
    spread = statistics.mean(statistics.pstdev(v) for b in out.values() for v in b.values() if len(v) > 3)
    print(f"{title}: mean spread within a bin {spread:.3f}")
    for sign in (1, -1):
        print("   ", "right" if sign > 0 else "left ", " ".join(f"{statistics.mean(out[sign][k]):+.2f}" if out[sign][k] else "  .  " for k in range(bins)))
table("from a.x", lambda a, b, bd: a[0] / 16)
table("from floor(a.x)", lambda a, b, bd: a[0] // 16)
table("from b.x", lambda a, b, bd: b[0] / 16)
table("absolute x", lambda a, b, bd: 0)
table("from where the edge meets row 0", lambda a, b, bd: (a[0] + (b[0] - a[0]) * (0 - a[1]) / (b[1] - a[1])) / 16)
table("from the lesser x", lambda a, b, bd: min(a[0], b[0]) / 16)
