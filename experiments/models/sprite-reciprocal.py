"""How precise the reciprocal behind a sprite's U gradient is: long bilinear sprites
(sprite_steps.py) whose exact gradient times 2^15 is just above a whole number, so that a
reciprocal a little short takes the cut gradient one lower. Scores reciprocals truncated at n
bits below the point, and at n significant bits."""
import sys, random, collections
sys.path.insert(0, "experiments/models")
from sprite_steps import *
def trunc(x): return floor(x) if x >= 0 else -floor(-x)
def make(count=256, seed="sprite reciprocal"):
    rng = random.Random(seed); sprites = []
    while len(sprites) < count:
        w = rng.randrange(2000, 8100); du = rng.randrange(64, min(2 * w, 12000))
        frac = Fraction(du * 32768 % w, w)
        if frac == 0 or frac > Fraction(1, 12): continue
        x0 = rng.randrange(0, 48); u0 = rng.randrange(0, 4000)
        a = (x0, x0 + w, u0, u0 + du)
        kind = rng.randrange(4)             # left to right or right to left, U rising or falling
        if kind & 1: a = (a[1], a[0], a[2], a[3])
        if kind & 2: a = (a[0], a[1], a[3], a[2])
        sprites.append(a)
    return sprites
def wrong(sprite, red, g):
    x0, x1, u0, u1 = sprite; lo_x, hi_x = sorted((x0, x1))
    return sum(1 for x in range(max(0, -(-lo_x // 16)), min(511, (hi_x - 1) // 16) + 1) if red_of(u0 + floor(g * (16 * x - x0))) != red[x])
if __name__ == "__main__":
    sprites = make(); reds = ask(sprites)
    def score(reciprocal):
        fit = 0
        for s, red in zip(sprites, reds):
            w = s[1] - s[0]; r = reciprocal(abs(w)) * (1 if w > 0 else -1)
            g = Fraction(trunc((s[3] - s[2]) * r * 32768), 32768)
            fit += wrong(s, red, g) == 0
        return fit
    print("exact reciprocal: %d of %d sprites fit" % (score(lambda w: Fraction(1, w)), len(sprites)))
    for n in range(24, 41): print("truncated at %d bits below the point: %d" % (n, score(lambda w: Fraction((1 << n) // w, 1 << n))), flush=True)
    for n in range(14, 30, 2): print("truncated at %d significant bits: %d" % (n, score(lambda w: Fraction((1 << n + w.bit_length() - 1) // w, 1 << n + w.bit_length() - 1))), flush=True)
