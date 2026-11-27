import sys, math, collections
exec(open("experiments/models/lod-rand-grid.py").read().split("res = []")[0].replace('print("level changes', '#'))
src = open("experiments/models/lod-analysis.py").read().split("stats = collections.Counter()")[0]
sys.argv = ["x", "q-ramps"]; g = {}; exec(src, g)
qp = [(x, y, v, t, ((g["answers"][y*512+x] >> 16) & 0xFF) // 36) for (x, y), (v, t) in g["final"].items()
      if (t >> 6) & 7 == 2 and not t & 1]
cands = [("top-right P8 9/256", 1, 0, 8, 9/256), ("top-left P8 9/256", 0, 0, 8, 9/256),
         ("top-left P7 7/256", 0, 0, 7, 7/256), ("top-left P8 6/256", 0, 0, 8, 6/256),
         ("top-left P8 12/256", 0, 0, 8, 12/256), ("top-left exact 10/256", 0, 0, None, 10/256),
         ("pixel P10 floor16 (old)", None, None, None, None)]
for label, ax, ay, P, e in cands:
    def f(x, y, v, t):
        if ax is None:
            L = (t >> 19) & 3; k = (t >> 32) & 0xFFF
            if k & 0x800: k -= 0x1000
            (x0, y0, _, q0), (x1, y1, _, q1), (x2, y2, _, q2) = v
            d = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0)
            w1 = ((x*16 - x0) * (y2 - y0) - (x2 - x0) * (y*16 - y0)) / d
            w2 = ((x1 - x0) * (y*16 - y0) - (x*16 - x0) * (y1 - y0)) / d
            q = q0 + w1 * (q1 - q0) + w2 * (q2 - q0); q = min(max(q, min(q0,q1,q2)), max(q0,q1,q2))
            tt = math.floor(math.log2(q) * (1 << L) * 16) / 16
            return min(6, max(0, math.floor(k / 16 - tt + 0.5)))
        return lvl(v, t, x // 2 * 2 + ax, y // 2 * 2 + ay, P, e)
    r = sum(f(x, y, v, t) != w for x, y, v, t, w in pts); q = sum(f(x, y, v, t) != w for x, y, v, t, w in qp)
    print(f"{label:26} random {r:4}  q-ramps {q:5}  total {r + q}")
