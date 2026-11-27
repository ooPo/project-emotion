import gzip, struct, sys
from fractions import Fraction
name = sys.argv[1] if len(sys.argv) > 1 else "uv-ramps"
ans = struct.unpack("<131072I", gzip.decompress(open(f"tests/hardware/results/{name}.out.gz","rb").read())[:524288])
for band in (7, 14, 3):
    y = band * 2
    x0 = Fraction(4 * 16 + band * 9, 16)
    first = 8 * 16 + band % 16  # sixteenths at x0
    start = -(-(4 * 16 + band * 9) // 16) // 2 * 2
    print(f"band {band}: x0 {float(x0)} start {start}")
    lines = []
    for x in range(start, start + 420):
        p = ans[y * 512 + x]
        if not p: continue
        t = p & 0xFF
        exact = first + Fraction(1, 2) * (x - x0)  # sixteenths: 13 texels over 416 px
        lo, hi = t * 16 - exact, (t + 1) * 16 - exact  # console U - exact, in sixteenths
        if lo > -2 or hi < 2:  # near a crossing, where the bound says something
            lines.append(f"x {x:3} pos {(x - start) % 4} dist {float(x - x0):6.1f} console - exact in [{float(lo):+7.3f}, {float(hi):+7.3f})")
    print("\n".join(lines[:16]))
