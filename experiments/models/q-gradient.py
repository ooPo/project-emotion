"""Q's own gradient across a triangle, from the kept st-q-ramps suites: with S / Q now exact
(stq_model.py), each pixel's red says which 15-bit mantissas Q can have had there, so a ramp's
pixels bound the gradient Q was stepped by. For each ramp, the range of gradients, in scaled
units (the largest value's first bit at bit 30) for a sixteenth of a pixel, that give every pixel
drawn, beside the exact gradient and the emulator's."""
import sys, gzip, struct, importlib
from fractions import Fraction
from math import floor, ceil
sys.path.insert(0, "experiments/models")
from sprite_steps import red_of
import stq_model as m
qr = importlib.import_module("q_ramps")
W = 512
def exponent(x): return (qr.bits(x) >> 23 & 255) - 127
def scaled(x, e): return floor(Fraction(x) * (1 << 30 - e)) >> 16 << 16
def u_of(s15, q):
    """U in sixteenths for S's 15 bits and Q in scaled units, as the emulator has it."""
    top = q.bit_length(); mant = q >> (top - 15)
    start, fall = m.LINES[(mant >> 7) & 127]; r = (start * 32 - fall * (mant & 127) - 1) >> 6
    return (s15 * r) >> (top - 11)
def allowed(s15, red, guess):
    """The range [lo, hi) of Q around `guess` whose U draws `red`, or None."""
    if red_of(u_of(s15, guess)) != red:
        for k in range(1, 400):
            for g in (guess + k * 4096, guess - k * 4096):
                if g > 0 and red_of(u_of(s15, g)) == red: guess = g; break
            else: continue
            break
        else: return None
    def edge(step):
        lo, hi = 0, 1
        while red_of(u_of(s15, guess + step * hi)) == red: hi *= 2
        while hi - lo > 1:
            mid = (lo + hi) // 2
            if red_of(u_of(s15, guess + step * mid)) == red: lo = mid
            else: hi = mid
        return guess + step * lo
    return edge(-1), edge(1) + 1
def study(name, whole):
    ramps = qr.make(128, whole=whole)
    raw = gzip.decompress(open("tests/hardware/results/%s.out.gz" % name, "rb").read())
    px = struct.unpack("<%dI" % (W * 256), raw[:W * 256 * 4]); none = 0; rows = []
    for i, (x0, w, h, s, q0, q1) in enumerate(ramps):
        e = max(exponent(s), exponent(q0), exponent(q1)); s15 = scaled(s, e) >> 16; a, b = scaled(q0, e), scaled(q1, e)
        exact = Fraction(b - a, w); lo, hi = None, None; bad = 0
        for x in range(-(-x0 // 16), min(511, (x0 + w - 1) // 16) + 1):
            d = 16 * x - x0
            if d <= 0: continue
            got = allowed(s15, px[i * 2 * W + x] & 255, a + floor(exact * d))
            if got is None: bad += 1; continue
            glo, ghi = Fraction(got[0] - a, d), Fraction(got[1] - a, d)
            lo = glo if lo is None else max(lo, glo); hi = ghi if hi is None else min(hi, ghi)
        rows.append((i, exact, lo, hi, bad, w, h, a, b))
    return rows
if __name__ == "__main__":
    for name, whole in (("st-q-ramps", True), ("st-q-ramps-floats", False)):
        rows = study(name, whole); empty = sum(1 for r in rows if r[2] >= r[3]); print(name, "ramps with no gradient fitting:", empty, "of", len(rows))
        for i, exact, lo, hi, bad, w, h, a, b in rows[:24]:
            print("  ramp %3d w %4d h %3d exact %12.4f  fits [%12.4f, %12.4f)%s  exact/4 %.3f lo/4 %.3f hi/4 %.3f" % (i, w, h, float(exact), float(lo), float(hi), "  EMPTY" if lo >= hi else "", float(exact / 4), float(lo / 4), float(hi / 4)))
