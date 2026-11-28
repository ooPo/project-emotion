"""What gradient each of depth-ramps' 64 long ramps really steps by: from the console's Z along a
row, the range of gradients a straight line could have, as a shortfall from the exact one in
units of its 32nd significant bit. Each band is a triangle whose Z changes only across, by about
ten million a pixel, so the gradient shows to about one part in 2^31."""
import gzip, struct, sys, random
from fractions import Fraction as Fr
from math import floor
sys.path.insert(0, "experiments/models")
import importlib.machinery, importlib.util
l = importlib.machinery.SourceFileLoader("gp", "scripts/gs-probe"); s = importlib.util.spec_from_loader("gp", l)
gp = importlib.util.module_from_spec(s); l.exec_module(gp)
def bands(seed):
    r = random.Random(seed); out = []
    for band in range(gp.HEIGHT // 8):
        y = band * 8
        x0 = r.randrange(0, 32 * 16); x1 = x0 + r.randrange(64 * 16, (gp.WIDTH - 1) * 16 - x0)
        start, end = r.randrange(2**32), r.randrange(2**32)
        top = y * 16 + r.randrange(16)
        out.append((y, x0, x1, start, end, top))
    return out
def study(name, seed):
    ans = gzip.decompress((gp.RESULTS / f"{name}.out.gz").read_bytes())
    z = struct.unpack(f"<{len(ans) // 4}I", ans)
    rows = []
    for y, x0, x1, start, end, top in bands(seed):
        row = y + 3
        xs = [x for x in range(-(-x0 // 16) + 1, x1 // 16 - 8) if z[row * 512 + x] not in (0,)]
        if len(xs) < 40: continue
        g = Fr((end - start) * 16, x1 - x0)                        # exact, a pixel
        lo, hi = None, None
        for i in range(0, len(xs) // 3):
            for j in range(len(xs) - len(xs) // 3, len(xs)):
                dz = z[row * 512 + xs[j]] - z[row * 512 + xs[i]]; dx = xs[j] - xs[i]
                l_, h_ = Fr(dz - 1, dx), Fr(dz + 1, dx)
                lo = l_ if lo is None else max(lo, l_); hi = h_ if hi is None else min(hi, h_)
        # relative deviation, in units of 2^-32 of the gradient
        unit = abs(g) / (1 << 32)
        a, b = float((lo - g) / unit), float((hi - g) / unit)
        if g < 0: a, b = -b, -a
        width16 = x1 - x0
        rows.append((y, float(g), a, b, width16))
    return rows
if __name__ == "__main__":
    import re
    src = open("scripts/gs-probe").read()
    for name, seed in re.findall(r'"(depth-ramps[^"]*)": .*?depth_ramps\(([^)]*)\)', src):
        print(name)
        for y, g, a, b, w in study(name, eval(seed)):
            print("  band %3d  gradient %14.2f a pixel, width %5d sixteenths: its size less the exact one's, in 2^-32s: [%+.2f, %+.2f]" % (y, g, w, a, b))
