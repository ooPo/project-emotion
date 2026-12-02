"""With the groups-of-four model and each edge's best constant: the constants, and where the
rows it still misses fall."""
import pickle, sys, collections
name = sys.argv[1]; O = [0, .06, .11, .17]
rows = pickle.load(open(f"build/aa1/{name}-rows.pkl", "rb"))
edges = collections.defaultdict(list)
for frame, band, y, px, d, p, e, inner, outer, a, b in rows:
    edges[(frame, band, a, b)].append((px, float(p - (128 - 128 * d)), y, p))
miss = []; cs = []
for (frame, band, a, b), v in edges.items():
    g = ((min(a[0], b[0]) // 16) + 1) & ~1
    ev = []
    for px, l, y, p in v:
        s = O[(px - g) % 4]; ev.append((l + s, 1)); ev.append((l + 1 + s, -1))
    ev.sort(key=lambda t: (t[0], t[1])); count = top = 0; lo = hi = None
    for i, (value, step) in enumerate(ev):
        count += step
        if count > top: top, lo, hi = count, value, ev[i + 1][0]
    c = (lo + hi) / 2; cs.append((frame, band, a, b, lo, hi, len(v) - top))
    for px, l, y, p in v:
        s = O[(px - g) % 4]
        if not (l + s <= c < l + 1 + s): miss.append((frame, band, y, px, (px - g) % 4, c - (l + s) if c < l + s else c - (l + 1 + s), p, a, b))
for frame, band, a, b, lo, hi, m in cs[:48]:
    dx, dy = b[0] - a[0], b[1] - a[1]
    print(f"f{frame} b{band} c in [{lo:+.3f},{hi:+.3f}) missed {m:2}  dx={dx:5} dy={dy} a={a} minx frac={min(a[0],b[0])%16:2}")
print("misses", len(miss), "by k:", sorted(collections.Counter(m[4] for m in miss).items()), "by y//32:", sorted(collections.Counter(m[2] // 32 for m in miss).items()))
print("by amount:", sorted(collections.Counter(round(m[5], 1) for m in miss).items()))
for m in miss[:30]: print("  ", m[:7])
