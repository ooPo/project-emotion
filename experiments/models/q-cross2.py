import sys, math, collections
sys.argv = ["x", "q-ramps"]
exec(open("experiments/models/lod-analysis.py").read().split("stats = collections.Counter()")[0])
rows = collections.defaultdict(dict); meta = {}
for (x, y), (v, tex1) in final.items():
    rows[(id(v), y)][x] = ((answers[y * 512 + x] >> 16) & 0xFF) // 36; meta[(id(v), y)] = (v, tex1)
out = []
for key, r in rows.items():
    v, tex1 = meta[key]; y = key[1]
    L = (tex1 >> 19) & 3; k = (tex1 >> 32) & 0xFFF
    (x0, _, _, q0), (x1, _, _, q1), _ = v
    q_at = lambda x: q0 + (x * 16 - x0) / (x1 - x0) * (q1 - q0)
    xs = sorted(r)
    for a, b in zip(xs, xs[1:]):
        if r[a] == r[b] + 1:
            half = r[b] + 0.5; te = k / 16 - half
            qx = 2 ** (te / (1 << L))
            xe = (x0 + (qx - q0) / (q1 - q0) * (x1 - x0)) / 16
            if not (xs[0] + 2 < xe < xs[-1] - 2): continue
            ta = math.log2(q_at(a)) * (1 << L); tb = math.log2(q_at(b)) * (1 << L)
            out.append((L, round(qx - 1, 3), y // 2, k, r[b], x0 / 16, xe - x0 / 16, (ta - te) * 16, (tb - te) * 16))
out.sort()
for o in out:
    if o[0] == 1 and o[1] < 0.25: print(o)
