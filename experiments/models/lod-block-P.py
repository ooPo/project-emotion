import sys, math, collections
exec(open("experiments/models/lod-block-L.py").read().split("for ax, ay in")[0])
pre = []
for name, x, y, v, tex1, want in pts:
    k = (tex1 >> 32) & 0xFFF
    if k & 0x800: k -= 0x1000
    L = (tex1 >> 19) & 3
    t = term(v, tex1, x // 2 * 2 + 1, y // 2 * 2)
    pre.append((name, L, k, None if t is None else t / (1 << L), want))
res = []
for P in [None] + list(range(4, 12)):
    for mode in ("floor", "round"):
        if P is None and mode == "round": continue
        for e in [i / 64 for i in range(-96, 33)]:
            miss = collections.Counter()
            for name, L, k, lg, want in pre:
                if lg is None: got = -1
                else:
                    if P is not None:
                        lg = (math.floor(lg * 2**P) if mode == "floor" else math.floor(lg * 2**P + 0.5)) / 2**P
                    got = min(6, max(0, math.floor(k / 16 - lg * (1 << L) - e / 16 + 0.5)))
                miss[name] += got != want
            res.append((sum(miss.values()), P, mode, e, dict(miss)))
res.sort(key=lambda r: r[0])
for r in res[:10]: print(r)
