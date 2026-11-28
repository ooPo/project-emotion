"""What the PS2's inverse DCT does where the exact transform is near a half: for every sample of
build/ipu-blocks.pkl, the PS2's value before wrapping (the integer nearest the exact result that
wraps to its sample) against the exact result."""
import pickle, math, collections, sys
rows = pickle.load(open("build/ipu-blocks.pkl", "rb"))
C = [[(math.sqrt(0.5) if u == 0 else 1.0) * math.cos((2 * x + 1) * u * math.pi / 16) / 2 for u in range(8)] for x in range(8)]
def exact(f):
    r = [[sum(C[x][u] * f[y * 8 + u] for u in range(8)) for x in range(8)] for y in range(8)]
    return [sum(C[y][v] * r[v][x] for v in range(8)) for y in range(8) for x in range(8)]
def wrapclip(v): return max(-256, min(255, ((v + 512) & 1023) - 512))
def ps2_integer(e, p):
    """The integer nearest e that gives sample p, or None if p is at a limit (many do)."""
    if p in (-256, 255): return None
    base = round(e)
    for d in (0, -1, 1, -2, 2, -3, 3):
        if wrapclip(base + d) == p: return base + d
    return "far"
if __name__ == "__main__":
    by_suite = collections.defaultdict(collections.Counter)
    band = collections.Counter()
    for name, f, ps2, pix in rows:
        e = exact(f)
        for i in range(64):
            n = ps2_integer(e[i], ps2[i])
            if n is None: by_suite[name]["limit"] += 1; continue
            if n == "far": by_suite[name]["far"] += 1; continue
            err = n - e[i]            # in (-0.5, 0.5] were it exact
            by_suite[name]["same" if n == round(e[i]) else "off"] += 1
            band[(round((abs(err) - 0.5) * 200), n == round(e[i]))] += 1
    for name, c in by_suite.items(): print(f"{name:22}", dict(c))
    print("distance past a half, in 1/200s (negative: inside), same/off counts:")
    for k in range(-12, 13):
        print(k, band[(k, True)], band[(k, False)])
