import importlib.machinery, importlib.util, sys, struct, math, collections
from fractions import Fraction
sys.dont_write_bytecode = True
l = importlib.machinery.SourceFileLoader("ci", "scripts/gs-interpolation"); s = importlib.util.spec_from_loader("ci", l)
c = importlib.util.module_from_spec(s); l.exec_module(c)
name = sys.argv[1] if len(sys.argv) > 1 else "marked-mipmaps"
commands, answers = c.load(name)
def f32(bits): return struct.unpack("<f", struct.pack("<I", bits & 0xFFFFFFFF))[0]
words = struct.unpack(f"<{(len(commands) - 8) // 8}Q", commands[8:])
regs, verts, tris, i = {}, [], [], 0
while i < len(words) and words[i] != 0:
    if words[i] == 2: i += 5; continue
    r, val = words[i + 1], words[i + 2]; i += 3
    regs[r] = val
    if r == 0x00: verts = []
    elif r in (0x04, 0x05):
        q = f32(regs.get(0x01, 0) >> 32)
        verts.append((val & 0xFFFF, (val >> 16) & 0xFFFF, (0, 0, 0, 0), q))
        if len(verts) == 3:
            sc = regs.get(0x40, 0); tex1 = regs.get(0x14, 0)
            tris.append((verts, (sc & 0x7FF, (sc >> 32) & 0x7FF, (sc >> 16) & 0x7FF, (sc >> 48) & 0x7FF), tex1))
            verts = []
final = {}
for v, sc, tex1 in tris:
    rows = c.covered([(p[0], p[1], p[2]) for p in v], sc)
    for y, xs in rows.items():
        for x in xs: final[(x, y)] = (v, tex1)
stats = collections.Counter(); frac_hit = collections.Counter(); frac_miss = collections.Counter()
for (x, y), (v, tex1) in final.items():
    mmin = (tex1 >> 6) & 7; lcm = tex1 & 1; L = (tex1 >> 19) & 3; k = (tex1 >> 32) & 0xFFF
    if k & 0x800: k -= 0x1000
    if mmin != 2: continue
    # Q by the exact plane at the pixel
    (x0, y0, _, q0), (x1, y1, _, q1), (x2, y2, _, q2) = v
    d = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0)
    px, py = x * 16, y * 16
    w1 = ((px - x0) * (y2 - y0) - (x2 - x0) * (py - y0)) / d
    w2 = ((x1 - x0) * (py - y0) - (px - x0) * (y1 - y0)) / d
    q = q0 + w1 * (q1 - q0) + w2 * (q2 - q0)
    lod = k / 16 if lcm else k / 16 - math.log2(abs(q)) * (1 << L)
    level_ps2 = ((answers[y * 512 + x] >> 16) & 0xFF) // 36
    stats["pixels"] += 1
    frac = round((lod - math.floor(lod)) * 8) / 8
    if lod < 0: continue
    want_round = min(6, max(0, math.floor(lod + 0.5)))
    want_floor = min(6, max(0, math.floor(lod)))
    stats["round matches"] += level_ps2 == want_round
    stats["floor matches"] += level_ps2 == want_floor
    stats["counted"] += 1
    key = (level_ps2 - want_floor)
    stats[f"ps2 - floor = {key}"] += 1
    if level_ps2 != want_round: frac_miss[frac] += 1
    else: frac_hit[frac] += 1
print(dict(stats))
print("round misses by LOD fraction:", sorted(frac_miss.items()))

per = collections.defaultdict(lambda: [set(), set(), 0])
for (x, y), (v, tex1) in final.items():
    mmin = (tex1 >> 6) & 7; lcm = tex1 & 1; L = (tex1 >> 19) & 3; k = (tex1 >> 32) & 0xFFF
    if k & 0x800: k -= 0x1000
    if mmin != 2 or lcm: continue
    (x0, y0, _, q0), (x1, y1, _, q1), (x2, y2, _, q2) = v
    d = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0)
    px, py = x * 16, y * 16
    w1 = ((px - x0) * (y2 - y0) - (x2 - x0) * (py - y0)) / d
    w2 = ((x1 - x0) * (py - y0) - (px - x0) * (y1 - y0)) / d
    q = q0 + w1 * (q1 - q0) + w2 * (q2 - q0)
    lod = k / 16 - math.log2(abs(q)) * (1 << L)
    per[id(v)][0].add(((answers[y * 512 + x] >> 16) & 0xFF) // 36)
    per[id(v)][1].add(min(6, max(0, math.floor(lod + 0.5))))
    per[id(v)][2] += 1
for key, (ps2, ours, n) in list(per.items())[:30]:
    print(f"  {n:4} pixels: console levels {sorted(ps2)}, per-pixel rounding {sorted(ours)}")
