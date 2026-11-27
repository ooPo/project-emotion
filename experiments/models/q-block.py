import sys, math, collections
sys.argv = ["x", "q-ramps"]
exec(open("experiments/models/lod-analysis.py").read().split("stats = collections.Counter()")[0])
# For each block (left pixel even), the console level gives bounds on (log-term shift) at the block's sample point.
lo_all = collections.defaultdict(list)
for (x, y), (v, tex1) in final.items():
    if x % 2 or y % 2: continue
    L = (tex1 >> 19) & 3; k = (tex1 >> 32) & 0xFFF
    (x0, _, _, q0), (x1, _, _, q1), _ = v
    for ax in (0.0, 0.5, 1.0):
        q = q0 + ((x + ax) * 16 - x0) / (x1 - x0) * (q1 - q0)
        t = math.log2(q) * (1 << L)
        lvl = ((answers[y*512+x] >> 16) & 0xFF) // 36
        if lvl in (0, 6): continue
        # level = floor(k/16 - (t + s) + 0.5) => lvl - 0.5 <= k/16 - t - s < lvl + 0.5
        # => s in (k/16 - t - lvl - 0.5, k/16 - t - lvl + 0.5]
        a = (k / 16 - t - lvl - 0.5) * 16; b = (k / 16 - t - lvl + 0.5) * 16
        lo_all[(ax, L)].append((a, b))
for key in sorted(lo_all):
    iv = lo_all[key]
    lo = max(a for a, b in iv); hi = min(b for a, b in iv)
    # fraction of intervals containing best s
    best = max(((sum(a < s <= b for a, b in iv), s) for s in [i / 32 for i in range(-64, 64)]))
    print(key, f"intersection ({lo:.2f}, {hi:.2f}]", "best s", best[1], f"{best[0]}/{len(iv)}")
