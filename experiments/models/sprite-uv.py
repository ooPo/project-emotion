"""How a sprite's U and V step, scored on gs-probe's sprite suites over the coordinate texture
(texture-sprites, large-sprites): the emulator's rule, one product through a reciprocal
truncated at 28 bits, against a gradient worked out first, cut to some bits, and then stepped."""
import sys, gzip, struct, collections, importlib.machinery, importlib.util
from fractions import Fraction
from math import floor
sys.dont_write_bytecode = True
_l = importlib.machinery.SourceFileLoader("gp", "scripts/gs-probe"); _s = importlib.util.spec_from_loader("gp", _l)
gp = importlib.util.module_from_spec(_s); _l.exec_module(gp)
def sprites(name):
    commands = gzip.decompress((gp.RESULTS / f"{name}.cmd.gz").read_bytes())
    raw = gzip.decompress((gp.RESULTS / f"{name}.out.gz").read_bytes())
    answers = struct.unpack(f"<{len(raw) // 4}I", raw)
    words = struct.unpack(f"<{(len(commands) - 8) // 8}Q", commands[8:])
    reg, queue, found, i = {}, [], [], 0
    while i < len(words) and words[i] != 0:
        if words[i] == 2: i += 5; continue
        r, v = words[i + 1], words[i + 2]; i += 3
        reg[r] = v
        if r == 0x00: queue = []
        elif r in (0x04, 0x05):
            uv = reg.get(0x03, 0)
            queue.append((v & 0xFFFF, (v >> 16) & 0xFFFF, uv & 0x3FFF, (uv >> 16) & 0x3FFF))
            if reg.get(0x00, 0) & 7 == 6 and len(queue) == 2 and not reg.get(0x00, 0) & 0x10: queue = []
            elif reg.get(0x00, 0) & 7 == 6 and len(queue) == 2:
                s = reg.get(0x40, 0)
                found.append((queue[0], queue[1], (s & 0x7FF, (s >> 32) & 0x7FF, (s >> 16) & 0x7FF, (s >> 48) & 0x7FF))); queue = []
    return found, answers
def trunc(x): return floor(x) if x >= 0 else -floor(-x)
def emulator(bits=28):
    def along(a, b, start, end, pos):
        if end == start: return a
        r = trunc(Fraction(1 << bits, end - start)); p = (b - a) * (pos - start) * r
        return a + floor(Fraction(p, 1 << bits))
    return along
def stepped(recip_bits, grad_bits, significant=False):
    def along(a, b, start, end, pos):
        if end == start: return a
        w = end - start
        if significant:
            shift = recip_bits + abs(w).bit_length() - 1; r = Fraction(trunc(Fraction(1 << shift, w)), 1 << shift)
        else: r = Fraction(trunc(Fraction(1 << recip_bits, w)), 1 << recip_bits)
        g = Fraction(trunc((b - a) * r * (1 << grad_bits)), 1 << grad_bits)      # per sixteenth of a pixel
        return a + floor(g * (pos - start))
    return along
_owners = {}
def owners(name):
    """Each pixel's last sprite, as later ones draw over earlier."""
    if name not in _owners:
        found, answers = sprites(name); last = {}
        for n, (a, b, sc) in enumerate(found):
            x0, x1 = sorted((a[0], b[0])); y0, y1 = sorted((a[1], b[1]))
            for y in range(max(sc[1], -(-y0 // 16)), min(sc[3], (y1 - 1) // 16) + 1):
                for x in range(max(sc[0], -(-x0 // 16)), min(sc[2], (x1 - 1) // 16) + 1): last[(x, y)] = n
        _owners[name] = (found, answers, last)
    return _owners[name]
def score(name, along):
    found, answers, last = owners(name); bad = 0; us = {}; vs = {}
    for (x, y), n in last.items():
        a, b, sc = found[n]
        if (n, x) not in us: us[(n, x)] = along(a[2], b[2], a[0], b[0], x * 16)
        if (n, y) not in vs: vs[(n, y)] = along(a[3], b[3], a[1], b[1], y * 16)
        p = answers[y * 512 + x]
        bad += ((us[(n, x)] >> 4) & 63, (vs[(n, y)] >> 4) & 63) != (p & 255, (p >> 8) & 255)
    return bad, len(last)
if __name__ == "__main__":
    names = ("texture-sprites", "large-sprites")
    print("as the emulator has it:", [score(n, emulator()) for n in names])
    res = []
    for rb in (16, 20, 24, 28, 32, 36, 40):
        for gb in range(8, 30, 2):
            for sig in (False, True):
                s = [score(n, stepped(rb, gb, sig))[0] for n in names]
                res.append((sum(s), s, rb, gb, sig))
    for tot, s, rb, gb, sig in sorted(res)[:10]: print("reciprocal %d %s bits, gradient cut to %d bits a sixteenth: %s" % (rb, "significant" if sig else "fraction", gb, s))

def score_bilinear(name, along):
    """The same over the checker texture with bilinear filtering, whose red and green give each
    coordinate to a sixteenth of a texel."""
    found, answers, last = owners(name); bad = 0; us = {}; vs = {}
    for (x, y), n in last.items():
        a, b, sc = found[n]
        if (n, x) not in us: us[(n, x)] = along(a[2], b[2], a[0], b[0], x * 16) - 8
        if (n, y) not in vs: vs[(n, y)] = along(a[3], b[3], a[1], b[1], y * 16) - 8
        u, v = us[(n, x)], vs[(n, y)]; wu, wv = u & 15, v & 15
        r0, r1 = (255 if (u >> 4) & 1 else 0), (255 if ((u >> 4) + 1) & 1 else 0)
        g0, g1 = (255 if (v >> 4) & 1 else 0), (255 if ((v >> 4) + 1) & 1 else 0)
        red = ((r0 * (16 - wu) + r1 * wu) * 16) >> 8; green = ((g0 * 16) * (16 - wv) + (g1 * 16) * wv) >> 8
        p = answers[y * 512 + x]
        bad += (red, green) != (p & 255, (p >> 8) & 255)
    return bad, len(last)
def two_cuts(recip_bits, grad_bits):
    """The reciprocal cut to `recip_bits` below the point, then the gradient to `grad_bits`."""
    def along(a, b, start, end, pos):
        if end == start: return a
        r = Fraction(trunc(Fraction(1 << recip_bits, end - start)), 1 << recip_bits)
        g = Fraction(trunc((b - a) * r * (1 << grad_bits)), 1 << grad_bits)
        return a + floor(g * (pos - start))
    return along
def prestepped(prestep_bits, mode, split="floor", grad_bits=15):
    """The gradient as stepped() has it, the way to the first pixel cut on its own to
    `prestep_bits`, and whole pixels stepped from there."""
    def along(a, b, start, end, pos):
        if end == start: return a
        w = end - start; shift = 40 + abs(w).bit_length() - 1
        r = Fraction(trunc(Fraction(1 << shift, w)), 1 << shift)
        g = Fraction(trunc((b - a) * r * (1 << grad_bits)), 1 << grad_bits)
        d = pos - start
        n = d // 16 if split == "floor" else trunc(Fraction(d, 16))
        f = d - 16 * n
        p = g * f * (1 << prestep_bits)
        p = Fraction({"zero": trunc(p), "down": floor(p), "up": -floor(-p)}[mode], 1 << prestep_bits)
        return a + floor(p + 16 * g * n)
    return along
def centre_of(w):
    """Where a width's reciprocal is interpolated from: the width with everything below its top 9
    bits replaced by a half, which for a width of 9 bits or fewer is a fraction above it. A power
    of two is its own."""
    if w & (w - 1) == 0: return Fraction(w)
    low = w.bit_length() - 9
    if low > 0: return Fraction((w >> low << low) + (1 << low - 1))
    return w + Fraction(1, 1 << (1 - low))
def interpolated(grad_bits=15):
    """The gradient through a reciprocal interpolated in a straight line from the centre of the
    width's bucket, 1/w0 - (w - w0)/w0^2, cut toward zero to `grad_bits`; then stepped."""
    def along(a, b, start, end, pos):
        if end == start: return a
        w = abs(end - start); w0 = centre_of(w)
        r = Fraction(2 * w0 - w, w0 * w0) * (1 if end > start else -1)
        g = Fraction(trunc((b - a) * r * (1 << grad_bits)), 1 << grad_bits)
        return a + floor(g * (pos - start))
    return along
