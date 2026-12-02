"""Tests the groups-of-four model on the rows of build/aa1/<name>-rows.pkl: the console's
coverage is floor(exact + c - o[k]), c one constant an edge and k the fringe column's place in a
group of four columns that starts at an even column by the triangle's least x. Prints how many
rows a common o meets, searching o around a common step."""
import pickle, sys, collections, itertools
name = sys.argv[1]
rows = pickle.load(open(f"build/aa1/{name}-rows.pkl", "rb"))
edges = collections.defaultdict(list)
for frame, band, y, px, d, p, e, inner, outer, a, b in rows:
    exact = 128 - 128 * d
    edges[(frame, band, a, b)].append((px, float(p - exact)))
def origin(a, b, rule):
    m = min(a[0], b[0]) // 16 if name.endswith("left") else max(a[0], b[0]) // 16
    return {"even-up": (m + 1) & ~1, "even-down": m & ~1, "zero": 0, "two": 2}[rule]
def score(o, rule):
    met = total = 0
    for (frame, band, a, b), v in edges.items():
        g = origin(a, b, rule)
        events = []
        for px, l in v:
            s = o[(px - g) % 4]
            events.append((l + s, 1)); events.append((l + 1 + s, -1))
        events.sort(key=lambda t: (t[0], t[1])); count = top = 0
        for value, step in events:
            count += step; top = max(top, count)
        met += top; total += len(v)
    return met, total
for rule in ("even-up", "even-down", "zero", "two"):
    print(rule, "flat:", score((0, 0, 0, 0), rule), " 0.065 a column:", score((0, .065, .13, .195), rule))
best = max(((score((0, a / 200, b / 200, c / 200), "even-up")[0], a, b, c) for a in range(6, 22, 2) for b in range(16, 36, 2) for c in range(28, 50, 2)))
print("best offsets, even-up:", best[0], [0, best[1] / 200, best[2] / 200, best[3] / 200])
