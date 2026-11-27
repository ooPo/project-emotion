import sys, math, collections
sys.argv = ["x", "q-ramps"]
exec(open("experiments/models/lod-analysis.py").read().split("stats = collections.Counter()")[0])
rows = collections.defaultdict(dict)
meta = {}
for (x, y), (v, tex1) in final.items():
    rows[(id(v), y)][x] = ((answers[y * 512 + x] >> 16) & 0xFF) // 36
    meta[(id(v), y)] = (v, tex1)
lag_px = collections.defaultdict(list); lag_16 = collections.defaultdict(list)
for key, r in rows.items():
    v, tex1 = meta[key]; y = key[1]
    L = (tex1 >> 19) & 3; k = (tex1 >> 32) & 0xFFF
    (x0, _, _, q0), (x1, _, _, q1), _ = v
    q_at = lambda x: q0 + (x * 16 - x0) / (x1 - x0) * (q1 - q0)
    lod_at = lambda x: k / 16 - math.log2(q_at(x)) * (1 << L)
    xs = sorted(r)
    for a, b in zip(xs, xs[1:]):
        if r[a] != r[b] and b == a + 1 and r[a] == r[b] + 1:
            half = r[b] + 0.5   # lod decreasing: crosses half between a and b
            # exact x where lod = half
            qx = 2 ** ((k / 16 - half) / (1 << L))
            xe = (x0 + (qx - q0) / (q1 - q0) * (x1 - x0)) / 16
            if not (xs[0] + 2 < xe < xs[-1] - 2): continue
            slope = (1 << L) / (q_at(xe) * math.log(2)) * (q1 - q0) / ((x1 - x0) / 16)
            lag = b - xe   # console's first pixel of the new level minus exact crossing
            lag_px[L].append(lag); lag_16[L].append(lag * slope * 16)
for L in sorted(lag_px):
    p = sorted(lag_px[L]); s = sorted(lag_16[L])
    print(f"L {L}: {len(p)} crossings, lag pixels min {p[0]:.2f} med {p[len(p)//2]:.2f} max {p[-1]:.2f}; sixteenths min {s[0]:.2f} med {s[len(s)//2]:.2f} max {s[-1]:.2f}")
# lag against mantissa
import statistics
data = collections.defaultdict(list)
for key, r in rows.items():
    v, tex1 = meta[key]
    L = (tex1 >> 19) & 3; k = (tex1 >> 32) & 0xFFF
    (x0, _, _, q0), (x1, _, _, q1), _ = v
    q_at = lambda x: q0 + (x * 16 - x0) / (x1 - x0) * (q1 - q0)
    xs = sorted(r)
    for a, b in zip(xs, xs[1:]):
        if r[a] == r[b] + 1:
            half = r[b] + 0.5
            qx = 2 ** ((k / 16 - half) / (1 << L))
            xe = (x0 + (qx - q0) / (q1 - q0) * (x1 - x0)) / 16
            if not (xs[0] + 2 < xe < xs[-1] - 2): continue
            # bound: the console's level changes between a and b: lod(a) >= half+lag... compute log-term at a and b
            ta = math.log2(q_at(a)) * (1 << L); tb = math.log2(q_at(b)) * (1 << L)
            te = (k / 16 - half)  # term value at exact crossing
            # console: at a still higher level -> its term(a) < te + d ; at b term(b) >= te + d? d = shift in term
            data[L].append((qx - 1, (ta - te) * 16, (tb - te) * 16))
for L in sorted(data):
    print(f"L {L}")
    for m, lo, hi in sorted(data[L])[::max(1, len(data[L]) // 24)]:
        print(f"   mantissa {m:.3f}: shift in [{lo:+.2f}, {hi:+.2f}) sixteenths")
