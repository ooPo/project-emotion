"""How a sprite's S and T step, against U and V: sprites of one width, 4104 sixteenths, the
centre of its bucket, where the reciprocal is as good as exact, with S changes of either sign
drawn in either direction; and the gradient the console steps each by, beside the exact one."""
import sys, random, collections
sys.path.insert(0, "experiments/models")
from sprite_steps import *
def make(w=4104, count=256, seed="sprite st"):
    rng = random.Random(seed); out = []
    for i in range(count):
        du = rng.randrange(1500, 8000); u0 = rng.randrange(100, 4000); x0 = rng.randrange(0, 64)
        a = (x0, x0 + w, u0, u0 + du)
        if i & 1: a = (a[1], a[0], a[2], a[3])
        if i & 2: a = (a[0], a[1], a[3], a[2])
        out.append(a)
    return out
def gradient_of(s, red):
    x0, x1, u0, u1 = s; lo_x, hi_x = sorted((x0, x1)); exact = Fraction(u1 - u0, x1 - x0)
    def fits(g): return all(red_of(u0 + floor(g * (16 * x - x0))) == red[x] for x in range(max(0, -(-lo_x // 16)), min(511, (hi_x - 1) // 16) + 1))
    good = [k for k in range(-200, 201) if fits(exact + Fraction(k, 1 << 22))]
    return (exact * 32768 + Fraction(min(good), 128), exact * 32768 + Fraction(max(good), 128)) if good else None
if __name__ == "__main__":
    w = int(sys.argv[1]) if len(sys.argv) > 1 else 4104
    sprites = make(w); st = ask(sprites, st=True)
    table = collections.defaultdict(list)
    for s, red in zip(sprites, st):
        g = gradient_of(s, red)
        if not g: continue
        exact = Fraction(s[3] - s[2], s[1] - s[0]) * 32768; m = abs(exact); f = m - floor(m)
        mid = abs((g[0] + g[1]) / 2) - floor(m)        # where the console's lands, from the whole below
        table[("drawn " + ("rightward" if s[1] > s[0] else "leftward"), "S " + ("rising" if s[3] > s[2] else "falling"))].append((float(f), float(mid)))
    for key, rows in sorted(table.items()):
        print(key, " exact fraction -> console's, from the whole number below:")
        print("   " + "  ".join("%.2f>%.2f" % r for r in sorted(rows)[::2]))
