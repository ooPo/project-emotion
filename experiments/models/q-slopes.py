"""The line between two entries of the table behind the GS's 1/Q, read to a unit or two: S is
made 8 to 32 times Q, so that at their shared exponent Q keeps only 11 or 10 bits (7 choosing
the entry after the first, and 3 or 2 along the line) and one sixteenth of a texel in U is 4
units of the reciprocal or fewer. For each entry and each place along its line, the reciprocals
that give every U the console drew. A U of 2048 texels or more is drawn as 2047 15/16, so pairs
that far are left out. Usage: q-slopes.py [frames]"""
import sys, random, importlib, time
from fractions import Fraction
from math import floor
sys.path.insert(0, "experiments/models")
sg = importlib.import_module("stq_grid")
from sprite_steps import red_of
from stq_model import TABLE
def exponent(x): return (sg.bits(x) >> 23 & 255) - 127
def held(s, q):
    """S and Q as the GS holds them: 15-bit whole numbers at the larger's exponent."""
    unit = Fraction(2) ** (max(exponent(s), exponent(q)) - 14)
    return floor(Fraction(s) / unit), floor(Fraction(q) / unit)
def frame(n):
    """Frame 0: Q in 11 bits, S 8 to 32 times it. Frame 1: Q in 10 bits, S 16 to 64 times it (half
    of it past 2048 texels). Later frames: Q in 11 bits again, fresh S."""
    rng = random.Random("q slopes %d" % (5 if n < 2 else n)); bits = 2 if n == 1 else 3; out = []
    for i in range(128):
        for p in range(1 << bits):
            q15 = ((128 + i) << bits) + p
            for _ in range(sg.PER // (128 << bits)):
                out.append((sg.f32(rng.randrange(1 << 14, 1 << 15) / (1 << 14) * 32), sg.f32(q15 / 512)))
    return out
def fitting(frames, emulator=False):
    fits = {}
    for n in frames:
        pairs = frame(n); reds = sg.ask(pairs, emulator)
        for (s, q), red in zip(pairs, reds):
            s15, q15 = held(s, q)
            if Fraction(s) / Fraction(q) >= 31.9: continue      # 2048 texels of the 64
            shift = 15 - q15.bit_length(); m = q15 << shift; i = (m >> 7) & 127; f = m & 127; down = 20 - shift
            centre = TABLE[i] - (TABLE[i] - TABLE[i + 1]) * f // 128
            ok = {r for r in range(centre - 8, centre + 9) if red_of((s15 * r) >> down) == red}
            fits[i, f] = fits.get((i, f), set(range(centre - 8, centre + 9))) & ok
        time.sleep(5)
    return fits
if __name__ == "__main__":
    fits = fitting([int(a) for a in sys.argv[1:]] or [0, 1]); odd = 0
    for i in range(128):
        d = TABLE[i] - TABLE[i + 1]; line = []
        for f in sorted(f for j, f in fits if j == i):
            got = sorted(TABLE[i] - r for r in fits[i, f]); line.append("%3d:%s" % (f, ",".join(map(str, got)))); odd += got != [d * f // 128]
        print("entry %3d (%d, next is %d less):" % (i, TABLE[i], d), "  ".join(line))
    print("%d places where the entry less the cut-down step isn't the only fit" % odd)
