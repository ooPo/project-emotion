import importlib.machinery, importlib.util, sys, gzip, struct
from fractions import Fraction
from math import floor
sys.dont_write_bytecode = True
l = importlib.machinery.SourceFileLoader("d", "scripts/gs-depth"); s = importlib.util.spec_from_loader("d", l)
d = importlib.util.module_from_spec(s); l.exec_module(d)
c = d.colour
def uv_triangles(commands):
    words = struct.unpack(f"<{(len(commands) - 8) // 8}Q", commands[8:])
    regs, verts, out, i = {}, [], [], 0
    while i < len(words) and words[i] != 0:
        if words[i] == 2: i += 5; continue
        r, val = words[i + 1], words[i + 2]; i += 3
        regs[r] = val
        if r == 0x00: verts = []
        elif r in (0x04, 0x05):
            uv = regs.get(0x03, 0)
            verts.append((val & 0xFFFF, (val >> 16) & 0xFFFF, (uv & 0x3FFF, (uv >> 16) & 0x3FFF, 0, 0)))
            if regs.get(0x00, 0) & 7 == 3 and len(verts) == 3:
                sc = regs.get(0x40, 0)
                out.append((list(verts), (sc & 0x7FF, (sc >> 32) & 0x7FF, (sc >> 16) & 0x7FF, (sc >> 48) & 0x7FF)))
                verts = []
    return out
def rule(chain_bits, inside_bits, recip=40, unit=0):
    def make(v, ch):
        vv = [(p[0], p[1], (p[2][ch] << unit,)) for p in v]
        gx, gy = d.gradients(vv, recip)
        gxc, gyc = d.cut(gx, chain_bits, "zero"), d.cut(gy, chain_bits, "zero")
        if inside_bits is None:
            gyr = gyc; on = {3: gxc, 1: -gxc, 0: -2 * gxc, 2: 0}
        else:
            gyr = d.cut(gy, inside_bits, "zero")
            on = {3: d.cut(gx, inside_bits, "down"), 1: -d.cut(gx, inside_bits, "up"), 0: -d.cut(2 * gx, inside_bits, "up"), 2: 0}
        top = min(vv, key=lambda p: (p[1], p[0])); left = min(vv, key=lambda p: (p[0], p[1]))
        start = -(-top[0] // 16) // 2 * 2
        def value(x, y):
            row = y // 2 * 2 + (0 if left is top else 1)
            pos = (x - start) % 4
            anchor = left[2][0] + gxc * (x - pos + 2 - Fraction(left[0], 16)) + gyc * (row - Fraction(left[1], 16))
            return floor((anchor + on[pos] + (y - row) * gyr) / 2**unit)
        return value
    def model(v, ch):
        if c.middle_on_left(v):
            m = [(16 - p[0], p[1], p[2]) for p in v]; f = make(m, ch); return lambda x, y: f(1 - x, y)
        return make(v, ch)
    return model
def exact(v, ch):
    f = c.exact_model([(p[0], p[1], p[2]) for p in v], None, ch)
    return f
def score(name, model):
    commands, answers = c.load(name)
    final = {}
    for v, sc in uv_triangles(commands):
        rows = c.covered([(p[0], p[1], p[2]) for p in v], sc)
        for y, xs in rows.items():
            for x in xs: final[(x, y)] = v
    built = {}; right = total = 0
    for (x, y), v in final.items():
        for ch in (0, 1):
            key = (id(v), ch)
            if key not in built: built[key] = model(v, ch)
            low = min(p[2][ch] for p in v); high = max(p[2][ch] for p in v)
            u = max(low, min(high, built[key](x, y)))
            texel = (u >> 4) & 63
            right += texel == (answers[y * 512 + x] >> (8 * ch)) & 0xFF
            total += 1
    return 100 * right / total
models = {"exact plane": exact}
for cb in (10, 11, 12):
    for ib in (4, 6, 8, None):
        models[f"chain {cb}, inside {ib}"] = rule(cb, ib)
suites = sys.argv[1:] or ["uv-ramps", "texture-uv"]
for label, m in models.items():
    print(f"{label:22}" + "".join(f"  {n} {score(n, m):6.2f}%" for n in suites), flush=True)

def plane(bits, anchor, mirror=True):
    def make(v, ch):
        gx, gy = d.gradients([(p[0], p[1], (p[2][ch],)) for p in v], 40)
        gxc, gyc = d.cut(gx, bits, "zero"), d.cut(gy, bits, "zero")
        a = anchor(v)
        return lambda x, y: floor(a[2][ch] + gxc * (x - Fraction(a[0], 16)) + gyc * (y - Fraction(a[1], 16)))
    def model(v, ch):
        if mirror and c.middle_on_left(v):
            m = [(16 - p[0], p[1], p[2]) for p in v]; f = make(m, ch); return lambda x, y: f(1 - x, y)
        return make(v, ch)
    return model
leftmost = lambda v: min(v, key=lambda p: (p[0], p[1]))
top = lambda v: min(v, key=lambda p: (p[1], p[0]))
variants = {"11, leftmost, mirrored": plane(11, leftmost), "11, leftmost, unmirrored": plane(11, leftmost, False),
            "11, top, mirrored": plane(11, top), "11, first sent": plane(11, lambda v: v[0], False)}
print()
for label, m in variants.items():
    print(f"{label:26}" + "".join(f"  {n} {score(n, m):6.2f}%" for n in ["uv-ramps", "texture-uv"]), flush=True)
