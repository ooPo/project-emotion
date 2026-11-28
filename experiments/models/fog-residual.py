"""Where gs-probe's fog suite still differs from a PS2: for every pixel, the fog values that
would give the console's colour, with colour by the measured rule (scripts/gs-interpolation),
against the fog that rule interpolates; by the triangle's shape."""
import gzip, struct, sys, collections, importlib.machinery, importlib.util
from math import floor
l = importlib.machinery.SourceFileLoader("gi", "scripts/gs-interpolation"); s = importlib.util.spec_from_loader("gi", l)
gi = importlib.util.module_from_spec(s); l.exec_module(gi)
def fogged(commands):
    words = struct.unpack(f"<{(len(commands) - 8) // 8}Q", commands[8:])
    registers, vertices, found, i = {}, [], [], 0
    while i < len(words) and words[i] != 0:
        if words[i] == 2: i += 5; continue
        register, value = words[i + 1], words[i + 2]; i += 3
        registers[register] = value
        if register == 0x00: vertices = []
        elif register in (0x04, 0x05):
            rgba = registers.get(0x01, 0)
            vals = tuple((rgba >> sh) & 0xFF for sh in (0, 8, 16, 24)) + ((value >> 56) & 0xFF,)
            vertices.append((value & 0xFFFF, (value >> 16) & 0xFFFF, vals))
            prim = registers.get(0x00, 0)
            if prim & 7 == 3 and len(vertices) == 3:
                if prim & 0x20:
                    sc = registers.get(0x40, 0)
                    found.append((list(vertices), (sc & 0x7FF, (sc >> 32) & 0x7FF, (sc >> 16) & 0x7FF, (sc >> 48) & 0x7FF), registers.get(0x3D, 0)))
                vertices = []
    return found
def shape(v):
    top, middle, bottom = sorted(v, key=lambda p: (p[1], p[0])); left = min(v, key=lambda p: (p[0], p[1]))
    return ("mirrored" if gi.middle_on_left(v) else "plain") + " left=" + ("top" if left is top else "middle" if left is middle else "bottom")
if __name__ == "__main__":
    name = sys.argv[1] if len(sys.argv) > 1 else "fog"
    commands, answers = gi.load(name)
    final = {}
    tris = fogged(commands)
    for n, (v, sc, fc) in enumerate(tris):
        for y, xs in gi.covered(v, sc).items():
            for x in xs: final[(x, y)] = n
    need = collections.Counter(); byshape = collections.defaultdict(lambda: [0, 0]); rules = {}
    for (x, y), n in final.items():
        v, sc, fc = tris[n]
        if n not in rules: rules[n] = [gi.block_model(v, None, ch) for ch in (0, 1, 2, 4)]
        def clampv(ch, val): return max(min(p[2][ch] for p in v), min(max(p[2][ch] for p in v), val))
        c = [clampv(ch, rules[n][i](x, y)) for i, ch in enumerate((0, 1, 2))]
        f = clampv(4, rules[n][3](x, y))
        got = [(answers[y * gi.WIDTH + x] >> (8 * i)) & 0xFF for i in range(3)]
        fog = [(fc >> (8 * i)) & 0xFF for i in range(3)]
        def blend(F, C=c): return [(F * C[i] + (256 - F) * fog[i]) >> 8 for i in range(3)]
        ok = blend(f) == got
        byshape[shape(v)][0] += not ok; byshape[shape(v)][1] += 1
        if not ok:
            fits = [F - f for F in range(256) if blend(F) == got]
            near = min(fits, key=abs) if fits else None
            need["fog off by %+d fits" % near if near is not None and abs(near) <= 2 else "no fog near fits" if near is None or abs(near) > 2 else ""] += 1
    print(name, "pixels wrong:", sum(v[0] for v in byshape.values()), "of", len(final))
    for k, (bad, tot) in sorted(byshape.items()): print("   %-24s %5d of %6d (%.2f%%)" % (k, bad, tot, 100 * bad / tot))
    print("  ", dict(need))
