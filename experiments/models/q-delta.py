import gzip, struct, math
ans = struct.unpack("<131072I", gzip.decompress(open("tests/hardware/results/q-ramps.out.gz","rb").read())[:524288])
ok = bad = 0; rows = []
for band in range(128):
    y = band * 2
    l = band % 4
    k = (16 << l) + (band * 5) % max(16, 7 * 16 - (16 << l))
    x0 = (4 * 16 + band * 9) / 16
    def lod16(x): return k - math.log2(1 + (x - x0) / 416) * (1 << l) * 16
    row = [(x, ((ans[y*512+x] >> 16) & 0xFF) // 36) for x in range(512) if ans[y*512+x]]
    for i in range(1, len(row)):
        (xa, la), (xb, lb) = row[i-1], row[i]
        if lb == la - 1 and la <= 6:
            # Console: level la at xa, lb at xb, so its LOD16 >= lb*16+8 at xa and < at xb.
            # Its excess over exact at the crossing, in sixteenths, lies in:
            lo = (lb * 16 + 8) - lod16(xa)   # excess at xa at least this
            hi = (lb * 16 + 8) - lod16(xb)   # excess at xb below this
            t_a = k - lod16(xa); t_b = k - lod16(xb)  # log term, sixteenths
            rows.append((band, l, round(lo, 3), round(hi, 3), round(t_a % 1, 3), round(t_b % 1, 3)))
print("band L  excess in [lo, hi)   frac(t) at a, b")
for r in rows[:40]: print(r)
