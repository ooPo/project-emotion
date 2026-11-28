"""Every place along the lines between the entries of the GS's 1/Q table: Q keeps all 15 bits
(7 choosing the entry, 7 along the line), S is a half to one times Q, and the texture is 1,024
texels wide, so one sixteenth of a texel in U is 2 to 4 units of the reciprocal. Each frame takes
every entry at 32 places along its line, 4 values of S each; frames differ in the places and in
S. Keeps, in build/gs-ask/q-lines.pkl, for each (entry, place) the reciprocals, as the entry less
them, that give every U drawn. Usage: q-lines.py frames...

The console draws these at half the red the emulator does: V sits on the line between the
texture's two rows, and the row above the first seems to be read as black, not as the second.
Nothing is lost by it, as red still has a value for each sixteenth."""
import sys, random, importlib, time, pickle
from fractions import Fraction
from math import floor
sys.path.insert(0, "experiments/models")
sg = importlib.import_module("stq_grid")
from sprite_steps import red_of
from stq_model import TABLE
def frame(n):
    rng = random.Random("q lines %d" % n); out = []
    for i in range(128):
        for f in range(n % 4, 128, 4):
            q15 = ((128 + i) << 7) + f
            for _ in range(4):
                s15 = rng.randrange(q15 * 5 // 8, q15)
                out.append((i, f, s15, q15, sg.f32(s15 / (1 << 14)), sg.f32(q15 / (1 << 14))))
    return out
def fitting(frames, emulator=False):
    fits = {}
    for n in frames:
        rows = frame(n); reds = sg.ask([(s, q) for *_, s, q in rows], emulator, wide=True)
        for (i, f, s15, q15, s, q), red in zip(rows, reds):
            centre = TABLE[i] - (TABLE[i] - TABLE[i + 1]) * f // 128
            ok = {TABLE[i] - r for r in range(centre - 8, centre + 9) if red_of((s15 * r) >> 16) >> 1 == red}        # Red comes back halved: see below
            fits[i, f] = fits.get((i, f), set(range(-600, 600))) & ok
        if not emulator: time.sleep(5)
    return fits
if __name__ == "__main__":
    fits = fitting([int(a) for a in sys.argv[1:]]); pickle.dump(fits, open("build/gs-ask/q-lines.pkl", "wb"))
    sizes = [len(v) for v in fits.values()]
    print(len(fits), "places:", sizes.count(0), "with no reciprocal fitting,", sizes.count(1), "pinned to one")
    for i in (0, 54, 66, 89):
        print("entry", i, " ".join("%d:%s" % (f, ",".join(map(str, sorted(fits[i, f])))) for f in sorted(f for j, f in fits if j == i)))
