import sys, math
exec(open("experiments/models/lod-models.py").read().split("for label, lg in models.items():")[0])
def trunc(x, n): return math.floor(x * (1 << n)) / (1 << n)
def exact_n(n): return lambda q: trunc(math.log2(abs(q)), n)
def linear_n(n): return lambda q: trunc(log_linear(23)(q), n)
rows = []
for n in range(0, 9):
    for label, lg in (("exact", exact_n(n)), ("linear", linear_n(n))):
        for rounding in ("floor", "round"):
            right = 0
            for q, k, L, lcm, want in pix:
                lod = k / 16 if lcm else k / 16 - lg(q) * (1 << L)
                level = math.floor(lod) if rounding == "floor" else math.floor(lod + 0.5)
                right += min(6, max(0, level)) == want
            rows.append((100 * right / len(pix), f"{label} log2 to {n} bits, {rounding}"))
for score, label in sorted(rows, reverse=True)[:10]:
    print(f"{score:6.2f}%  {label}")
