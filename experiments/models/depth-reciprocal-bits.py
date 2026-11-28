"""How many significant bits the reciprocal behind depth's gradients has: scripts/gs-depth's rule
scored on gs-probe's depth and depth-ramps suites, whose Z runs across all of Z32, with the
reciprocal truncated to each of 28 to 44 bits. The z- suites, with Z up to 255, can't tell."""
import gzip, struct, sys, importlib.machinery, importlib.util
from fractions import Fraction
from math import floor
def load(name, path):
    l = importlib.machinery.SourceFileLoader(name, path); s = importlib.util.spec_from_loader(name, l)
    m = importlib.util.module_from_spec(s); l.exec_module(m); return m
gd = load("gd", "scripts/gs-depth"); colour = gd.colour
def triangles(commands):
    words = struct.unpack(f"<{(len(commands) - 8) // 8}Q", commands[8:])
    registers, vertices, found, i = {}, [], [], 0
    while i < len(words) and words[i] != 0:
        if words[i] == 2: i += 5; continue
        register, value = words[i + 1], words[i + 2]; i += 3
        registers[register] = value
        if register == 0x00: vertices = []
        elif register in (0x04, 0x05):
            z = (value >> 32) & 0xFFFFFFFF if register == 0x05 else (value >> 32) & 0xFFFFFF
            vertices.append((value & 0xFFFF, (value >> 16) & 0xFFFF, (z, 0, 0, 0)))
            if registers.get(0x00, 0) & 7 == 3 and len(vertices) == 3:
                s = registers.get(0x40, 0)
                found.append((list(vertices), (s & 0x7FF, (s >> 32) & 0x7FF, (s >> 16) & 0x7FF, (s >> 48) & 0x7FF)))
                vertices = []
    return found
def score(name, model):
    commands = gzip.decompress((colour.RESULTS / f"{name}.cmd.gz").read_bytes())
    raw = gzip.decompress((colour.RESULTS / f"{name}.out.gz").read_bytes())
    answers = struct.unpack(f"<{len(raw) // 4}I", raw)
    final = {}
    for v, sc in triangles(commands):
        for y, xs in colour.covered(v, sc).items():
            for x in xs: final[(x, y)] = v
    built = {}; right = 0
    for (x, y), v in final.items():
        if id(v) not in built: built[id(v)] = model(v)
        lo = min(p[2][0] for p in v); hi = max(p[2][0] for p in v)
        right += max(lo, min(hi, built[id(v)](x, y))) == answers[y * colour.WIDTH + x]
    return right, len(final)
if __name__ == "__main__":
    for bits in (None, 28, 30, 31, 32, 33, 34, 36, 40, 44):
        line = "exact reciprocal" if bits is None else "%2d bits         " % bits
        for name in ("depth", "depth-ramps"):
            r, t = score(name, gd.fours(bits))
            line += "  %s: %d of %d wrong" % (name, t - r, t)
        print(line, flush=True)

def absolute(shift):
    """gs-depth's rule with the reciprocal cut at a fixed place, 2^-shift, whatever the area's size."""
    def gradients(v, _):
        gx, gy = colour.exact_gradients(v, 0)
        d = abs(colour.doubled_area(v))
        short = Fraction(((1 << shift) // d) * d, 1 << shift)
        return gx * short, gy * short
    def model(v):
        saved = gd.gradients; gd.gradients = gradients
        try: return gd.fours(40)(v)
        finally: gd.gradients = saved
    return model
if __name__ == "__main__":
    print("the reciprocal cut at a fixed place instead:")
    for shift in range(44, 62, 2):
        line = "2^-%d " % shift
        for name in ("depth", "depth-ramps"):
            r, t = score(name, absolute(shift))
            line += "  %s: %d of %d wrong" % (name, t - r, t)
        print(line, flush=True)
