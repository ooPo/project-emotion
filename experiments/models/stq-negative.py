"""Negative S and Q through the GS's S / Q: a frame of 16,384 sprites (stq_grid.py), a quarter
each with S negative, Q negative, both and neither, and how many of each the candidate rules
give: whether a negative value is cut to its 15 bits toward zero or toward minus infinity, and
whether the quotient is cut toward zero or toward minus infinity."""
import sys, random, importlib, itertools
from fractions import Fraction
from math import floor
sys.path.insert(0, "experiments/models")
sg = importlib.import_module("stq_grid")
from sprite_steps import red_of
import stq_model as m
def exponent(x): return (sg.bits(x) >> 23 & 255) - 127
def pairs():
    rng = random.Random("stq negative"); out = []
    for k in range(sg.PER):
        s = rng.randrange(1, 1 << 15) / 2048 * rng.choice((1, 1, 1 / 64, 1 / 512)); q = rng.choice((1.0, 1.25, 1.7, 0.7, 1.9999, 3.0, rng.uniform(0.5, 4)))
        out.append((sg.f32(s * (-1 if k & 1 else 1)), sg.f32(q * (-1 if k & 2 else 1))))
    return out
def u_of(s, q, cut_s, cut_q, cut_u):
    e = max(exponent(s), exponent(q)); unit = Fraction(2) ** (e - 14)
    def held(x, cut):
        v = Fraction(x) / unit; return floor(v) if cut == "down" or v >= 0 else -floor(-v)
    s15, q15 = held(s, cut_s), held(q, cut_q)
    if q15 == 0: return None
    r, shift = m.reciprocal(abs(q15)); product = abs(s15) * r; down = 20 - shift
    negative = (s15 < 0) != (q15 < 0)
    if not negative: return product >> down
    return -(product >> down) if cut_u == "zero" else -(-(-product >> down))
if __name__ == "__main__":
    ps = pairs(); reds = sg.ask(ps)
    emu = sg.ask(ps, True)
    names = ["neither negative", "S negative", "Q negative", "both negative"]
    print("the emulator:", ", ".join("%s %d of %d" % (names[k], sum(reds[i] == emu[i] for i in range(k, len(ps), 4)), len(ps) // 4) for k in range(4)))
    for cut_s, cut_q, cut_u in itertools.product(("zero", "down"), ("zero", "down"), ("zero", "down")):
        counts = [0] * 4
        for i, ((s, q), red) in enumerate(zip(ps, reds)):
            u = u_of(s, q, cut_s, cut_q, cut_u); counts[i & 3] += u is not None and red_of(u) == red
        print("S cut toward %-4s, Q toward %-4s, U toward %-4s: " % (cut_s, cut_q, cut_u) + ", ".join("%s %d" % (names[k], counts[k]) for k in range(4)))
