"""Does the error also depend on the row's place in a group? Scores, with a free constant an
edge, offsets by the column's place in four (k/16) plus offsets by the row modulo `period`."""
import pickle, sys, collections
name = sys.argv[1]
rows = pickle.load(open(f"build/aa1/{name}-rows.pkl", "rb"))
edges = collections.defaultdict(list)
for frame, band, y, px, d, p, e, inner, outer, a, b in rows:
    g = ((min(a[0], b[0]) // 16) + 1) & ~1
    edges[(frame, band)].append((float(p - (128 - 128 * d)) + ((px - g) % 4) / 16, y))
def score(period, r):
    met = 0
    for v in edges.values():
        ev = []
        for l, y in v:
            s = r[y % period]; ev.append((l + s, 1)); ev.append((l + 1 + s, -1))
        ev.sort(key=lambda t: (t[0], t[1])); count = top = 0
        for value, step in ev:
            count += step; top = max(top, count)
        met += top
    return met
for period in (2, 4, 8, 16):
    r = [0.0] * period; best = score(period, r)
    for sweep in range(3):
        for i in range(1, period):
            for delta in (-0.08, -0.04, -0.02, -0.01, 0.01, 0.02, 0.04, 0.08):
                t = list(r); t[i] += delta; s = score(period, t)
                if s > best: best, r = s, t
    print(period, best, [round(x, 2) for x in r])
