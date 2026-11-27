import sys, math, struct, collections
exec(open("experiments/models/lod-analysis.py").read().split("stats = collections.Counter()")[0])
def bits_of(f): return struct.unpack("<I", struct.pack("<f", f))[0]
def log_exact(q): return math.log2(abs(q))
def log_exponent(q): return ((bits_of(q) >> 23) & 0xFF) - 127
def log_linear(n):
    def f(q):
        b = bits_of(q); e = ((b >> 23) & 0xFF) - 127; m = (b & 0x7FFFFF) >> (23 - n)
        return e + m / (1 << n)
    return f
models = {"exact": log_exact, "exponent": log_exponent, "linear 4": log_linear(4),
          "linear 8": log_linear(8), "linear 23": log_linear(23)}
pix = []
for (x, y), (v, tex1) in final.items():
    mmin = (tex1 >> 6) & 7; lcm = tex1 & 1; L = (tex1 >> 19) & 3; k = (tex1 >> 32) & 0xFFF
    if k & 0x800: k -= 0x1000
    if mmin != 2: continue
    (x0, y0, _, q0), (x1, y1, _, q1), (x2, y2, _, q2) = v
    d = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0)
    px, py = x * 16, y * 16
    w1 = ((px - x0) * (y2 - y0) - (x2 - x0) * (py - y0)) / d
    w2 = ((x1 - x0) * (py - y0) - (px - x0) * (y1 - y0)) / d
    q = q0 + w1 * (q1 - q0) + w2 * (q2 - q0)
    pix.append((q, k, L, lcm, ((answers[y * 512 + x] >> 16) & 0xFF) // 36))
for label, lg in models.items():
    for rounding in ("floor", "round"):
        right = 0
        for q, k, L, lcm, want in pix:
            lod = k / 16 if lcm else k / 16 - lg(q) * (1 << L)
            level = math.floor(lod) if rounding == "floor" else math.floor(lod + 0.5)
            right += min(6, max(0, level)) == want
        print(f"{label:10} {rounding:6} {100 * right / len(pix):6.2f}% of {len(pix)}")
