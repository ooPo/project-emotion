"""The multiplier's rows joined as fpu-mul-rows.py's groups, row 0, rows 1 to 3, 4 to 6 and the
rest, with each join's low columns dropped on either side and digit 7's 1 put in at each of
three places: every such choice scored on the products of all rows. usage: tree.py"""
import importlib.util, itertools, pickle
spec = importlib.util.spec_from_file_location("rows", "experiments/models/fpu-mul-rows.py")
rows = importlib.util.module_from_spec(spec); spec.loader.exec_module(rows)
booth = rows.booth
fl = lambda v, c: v >> c << c

def load():
    cases = []
    pairs, results = pickle.load(open("build/efu/fpu-mul-1.pkl", "rb")); cases += list(zip(pairs, results))
    pairs, results, isolated = pickle.load(open("build/efu/fpu-mul-2.pkl", "rb")); cases += list(zip(pairs[isolated:], results[isolated:]))
    _, pairs, results = pickle.load(open("build/efu/fpu-mul-5.pkl", "rb")); cases += list(zip(pairs, results))
    out = []
    for (a, b), r in cases:
        ma, mb = (a & 0x7FFFFF) | 0x800000, (b & 0x7FFFFF) | 0x800000
        d = booth.digits(mb); w = rows.rows(ma, d)
        p = ma * mb; shift = 24 if p >> 47 else 23
        out.append((w[0], w[1] + w[2] + w[3], w[4] + w[5] + w[6], sum(w[7:]), 1 << 14 if d[7] < 0 else 0,
                    shift, p >> shift, r != booth.exact(a, b)))
    return out

CASES = load()
best = []
for a0, a1, b0, b1, s7, c in itertools.product((12, 13), (12, 13), (12, 13, 14), (12, 13, 14), (0, 1, 2), (12, 14, 15)):
    right = 0
    for r0, g1, g2, rest, s, shift, top, low in CASES:
        t = fl(r0, a0) + fl(g1, a1)
        t = fl(t, b0) + fl(g2, b1)
        if s7 == 1: t += s
        t = fl(t, c) + rest + (s if s7 == 2 else 0)
        right += ((t >> shift) < top) == low
    best.append((right, a0, a1, b0, b1, s7, c))
best.sort(reverse=True)
print("of", len(CASES))
for row in best[:12]: print(row)
print("plain:", [b for b in best if b[1:] == (12, 12, 12, 12, 0, 12)])

def by_set(choice):
    a0, a1, b0, b1, s7, c = choice
    marks = [0, 3000, 6000, 26000, 34000, 74000, len(CASES)]
    names = ["1.0 first", "1.0 second", "random", "one bit or a run", "at a step", "three rows"]
    out = []
    for n, lo, hi in zip(names, marks, marks[1:]):
        right = 0
        for r0, g1, g2, rest, s, shift, top, low in CASES[lo:hi]:
            t = fl(r0, a0) + fl(g1, a1); t = fl(t, b0) + fl(g2, b1)
            if s7 == 1: t += s
            t = fl(t, c) + rest + (s if s7 == 2 else 0)
            right += ((t >> shift) < top) == low
        out.append(f"{n} {right} of {hi - lo}")
    print(choice, "; ".join(out))
for choice in ((12, 12, 12, 12, 0, 12), (12, 12, 12, 14, 0, 12), (12, 12, 14, 12, 0, 12), (12, 12, 14, 14, 0, 12), (12, 13, 13, 14, 0, 12), (12, 12, 12, 13, 0, 12)):
    by_set(choice)
