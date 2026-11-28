"""The shortfall of the reciprocal behind a sprite's U gradient, width by width: for each width
32 sprites whose exact gradient times 2^15 is a chosen little above a whole number, bracketing
the shortfall at which the cut gradient drops by one. Prints it in units of 2^-32, absolute."""
import sys, random, importlib
sys.path.insert(0, "experiments/models")
from sprite_steps import *
sr = importlib.import_module("sprite-reciprocal")
def bracket(widths, per=32, top=3.0):
    rng = random.Random("by width"); sprites = []; meta = []
    for w in widths:
        cands = []
        for du in range(2000, min(2 * w, 12000)):
            r = du * 32768 % w
            t = r * 2**17 / (du * w)
            if 0 < t < top: cands.append((t, du))
        cands.sort(); pick = [cands[i * len(cands) // per] for i in range(per)] if len(cands) >= per else cands
        for t, du in pick:
            x0 = rng.randrange(0, 16); u0 = rng.randrange(0, 2000)
            sprites.append((x0, x0 + w, u0, u0 + du)); meta.append((w, t))
    reds = ask(sprites); out = {}
    for s, red, (w, t) in zip(sprites, reds, meta):
        exact = Fraction(s[3] - s[2], w); N = sr.trunc(exact * 32768)
        a = sr.wrong(s, red, Fraction(N, 32768)) == 0; b = sr.wrong(s, red, Fraction(N - 1, 32768)) == 0
        out.setdefault(w, []).append((t, "N" if a and not b else "L" if b and not a else "?"))
    return out
if __name__ == "__main__":
    widths = [int(a) for a in sys.argv[1:]] or [4096, 4097, 4099, 4100, 4104, 4112, 4128, 4160, 4224, 4352, 4608, 5120, 6144, 3000, 3001, 5000, 5001, 6000, 6001, 7000, 7001, 2048 + 1, 2048 * 3, 4096 + 2048 + 1, 8000, 7999, 5461, 4681]
    for w, rows in bracket(widths).items():
        rows.sort(); low = max([t for t, c in rows if c == "L"], default=0); high = min([t for t, c in rows if c == "N"], default=9)
        print("w %5d %14s: short by %.3f to %.3f; %s; 2^32/w loses %.3f, 2^44/w %.3f, 2^28 %.3f" % (w, bin(w)[2:], low, high, "".join(c for t, c in rows), 2**32 / w % 1, 2**44 / w % 1, 2**28 / w % 1), flush=True)
