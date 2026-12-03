"""Every line of gs-probe's lines suites with an end exactly on the edge of a pixel's diamond
(|dx| + |dy| of half a pixel from its sample point), where src/gs/coverage.h's rule has to
say whether the edge is inside: which end, where on the diamond it is (dx, dy in sixteenths),
which way the line runs, whether the line reaches the pixel's position anyway, where the
other end is, and whether the console drew the pixel.
usage: edges.py [suite...]   (default: lines lines-2)"""
import gzip, struct, sys, importlib.machinery, importlib.util
sys.dont_write_bytecode = True
_l = importlib.machinery.SourceFileLoader("gp", "scripts/gs-probe"); _s = importlib.util.spec_from_loader("gp", _l)
gp = importlib.util.module_from_spec(_s); _l.exec_module(gp)
def lines_of(name):
    commands = gzip.decompress((gp.RESULTS / f"{name}.cmd.gz").read_bytes())
    raw = gzip.decompress((gp.RESULTS / f"{name}.out.gz").read_bytes()); px = struct.unpack(f"<{gp.WIDTH * gp.HEIGHT}I", raw[:gp.WIDTH * gp.HEIGHT * 4])
    words = struct.unpack(f"<{(len(commands) - 8) // 8}Q", commands[8:]); i = 0; kind = None; queue = []; out = []
    while i < len(words) and words[i] != 0:
        if words[i] == 2: i += 5; continue
        r, v = words[i + 1], words[i + 2]; i += 3
        if r == 0x00: kind = v & 7; queue = []
        if r in (0x04, 0x05) and kind in (1, 2):
            queue.append((v & 0xFFFF, (v >> 16) & 0xFFFF))
            if len(queue) == 2:
                out.append(tuple(queue)); queue = [queue[1]] if kind == 2 else []
    return out, px
def distance(x, y, px, py): return abs(x - px * 16) + abs(y - py * 16)
rows = []
for name in sys.argv[1:] or ["lines", "lines-2"]:
    found, px = lines_of(name)
    for (x0, y0), (x1, y1) in found:
        x_major = abs(x1 - x0) > abs(y1 - y0)
        m0, n0, m1, n1 = (x0, y0, x1, y1) if x_major else (y0, x0, y1, x1)
        if m0 == m1: continue
        for c in range(min(m0, m1) // 16 - 1, max(m0, m1) // 16 + 2):
            num = n0 * (m1 - m0) + (c * 16 - m0) * (n1 - n0) + 8 * (m1 - m0); den = 16 * (m1 - m0)
            if den < 0: num, den = -num, -den
            q = num // den
            p = (c, q) if x_major else (q, c)
            reaches = min(m0, m1) <= c * 16 <= max(m0, m1)
            ds, de = distance(x0, y0, *p), distance(x1, y1, *p)
            if 8 not in (ds, de): continue
            if ds != 8 and not reaches and ds > 8: continue      # Not drawn whatever the end's edge says
            drawn = px[p[1] * gp.WIDTH + p[0]] != 0
            where = lambda x, y: (x - p[0] * 16, y - p[1] * 16)
            rows.append((name, "start" if ds == 8 else "", "end" if de == 8 else "", where(x0, y0), where(x1, y1),
                         "x-major" if x_major else "y-major", ("right" if x1 > x0 else "left") + (" down" if y1 > y0 else " up"),
                         "reaches" if reaches else "short", ds, de, "DRAWN" if drawn else "not"))
for row in rows: print(*row)
print(len(rows), "ends on an edge")
