import importlib.machinery, importlib.util, sys, struct, gzip, collections, math
sys.dont_write_bytecode = True
l = importlib.machinery.SourceFileLoader("gp", "scripts/gs-probe"); s = importlib.util.spec_from_loader("gp", l)
g = importlib.util.module_from_spec(s); l.exec_module(g)
lc = importlib.machinery.SourceFileLoader("ci", "scripts/gs-interpolation"); sc = importlib.util.spec_from_loader("ci", lc)
c = importlib.util.module_from_spec(sc); lc.exec_module(c)
cmds = g.SUITES["game-filters"]().bytes()
ans = struct.unpack("<131072I", gzip.decompress(open("tests/hardware/results/game-filters.out.gz","rb").read())[:524288])
emu = struct.unpack("<131072I", g.run_in_emulator(cmds)[:524288])
words = struct.unpack(f"<{(len(cmds) - 8) // 8}Q", cmds[8:])
regs, verts, tris, i = {}, [], [], 0
def f32(b): return struct.unpack("<f", struct.pack("<I", b & 0xFFFFFFFF))[0]
while i < len(words) and words[i] != 0:
    if words[i] == 2: i += 5; continue
    r, val = words[i + 1], words[i + 2]; i += 3; regs[r] = val
    if r == 0x00: verts = []
    elif r in (4, 5):
        verts.append((val & 0xFFFF, (val >> 16) & 0xFFFF, (0, 0, 0, 0), f32(regs.get(1, 0) >> 32)))
        if len(verts) == 3:
            sc_ = regs[0x40]; tris.append((verts, (sc_ & 0x7FF, (sc_ >> 32) & 0x7FF, (sc_ >> 16) & 0x7FF, (sc_ >> 48) & 0x7FF), regs[0x14], regs[0] & (1 << 8)))
            verts = []
target = sys.argv[1] if len(sys.argv) > 1 else "STQ MMAG-LINEAR MMIN-NEAREST"
hist = collections.Counter(); tot = collections.Counter()
for k, (v, sc_, tex1, uv) in enumerate(tris):
    if g.GAME_FILTERS[k % len(g.GAME_FILTERS)] != target: continue
    L = (tex1 >> 19) & 3; K = (tex1 >> 32) & 0xFFF
    if K & 0x800: K -= 0x1000
    rows = c.covered([(p[0], p[1], p[2]) for p in v], sc_)
    (x0, y0, _, q0), (x1, y1, _, q1), (x2, y2, _, q2) = v
    d = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0)
    for y, xs in rows.items():
        for x in xs:
            px, py = x * 16, y * 16
            w1 = ((px - x0) * (y2 - y0) - (x2 - x0) * (py - y0)) / d
            w2 = ((x1 - x0) * (py - y0) - (px - x0) * (y1 - y0)) / d
            q = q0 + w1 * (q1 - q0) + w2 * (q2 - q0)
            lod = K / 16 - (0 if uv else math.log2(abs(q))) * (1 << L) if not uv else K / 16
            b = round(lod * 4) / 4
            tot[b] += 1; hist[b] += ans[y*512+x] != emu[y*512+x]
print(target)
for b in sorted(tot): print(f"  LOD {b:+6.2f}: {hist[b]:3} of {tot[b]:3} differ")
