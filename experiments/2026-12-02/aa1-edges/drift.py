"""Each edge's error as c + m * row - k / 16 (k the column's place in its group of four): the
range of m that meets every row, with c's range there; kept in build/aa1/<name>-drift.pkl."""
import pickle, sys, collections
name = sys.argv[1]
rows = pickle.load(open(f"build/aa1/{name}-rows.pkl", "rb"))
left = name.endswith("left")
edges = collections.defaultdict(list)
for frame, band, y, px, d, p, e, inner, outer, a, b in rows:
    edges[(frame, band, a, b)].append((px, float(p - (128 - 128 * d)), y))
out = {}; allmet = 0
for (frame, band, a, b), v in edges.items():
    g = (((min(a[0], b[0]) // 16) + 1) & ~1) if left else 0
    good = []
    for mi in range(-300, 301):
        m = mi / 100000
        lo = max(l + ((px - g) % 4) / 16 - m * y for px, l, y in v)
        hi = min(l + 1 + ((px - g) % 4) / 16 - m * y for px, l, y in v)
        if lo < hi: good.append((m, lo, hi))
    out[(frame, band, a, b)] = good
    allmet += bool(good)
    dx, dy = b[0] - a[0], b[1] - a[1]
    if good:
        print(f"f{frame} b{band} dx={dx:5} dy={dy} a={a}: m in [{good[0][0]*256:+.3f},{good[-1][0]*256:+.3f}] a frame, c at m's middle [{good[len(good)//2][1]:+.3f},{good[len(good)//2][2]:+.3f})")
    else:
        print(f"f{frame} b{band} dx={dx:5} dy={dy} a={a}: no m meets every row")
print(allmet, "of", len(edges), "edges met in full")
pickle.dump(out, open(f"build/aa1/{name}-drift.pkl", "wb"))
