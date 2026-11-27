import gzip, struct, math
ans = struct.unpack("<131072I", gzip.decompress(open("tests/hardware/results/q-ramps.out.gz","rb").read())[:524288])
samples = []
for band in range(128):
    y = band * 2
    l = band % 4
    k = (16 << l) + (band * 5) % max(16, 7 * 16 - (16 << l))
    x0 = (4 * 16 + band * 9) / 16
    row = [(x, ((ans[y*512+x] >> 16) & 0xFF) // 36) for x in range(512) if ans[y*512+x]]
    for i in range(1, len(row)):
        (xa, la), (xb, lb) = row[i-1], row[i]
        if lb == la - 1 and la <= 6:
            # Between pixels xa and xb the level of detail fell through lb + 0.5.
            f = (k / 16 - lb - 0.5) / (1 << l)
            ma, mb = (xa - x0) / 416, (xb - x0) / 416
            samples.append((ma, mb, f, l))
samples.sort()
print(len(samples), "crossings")
for ma, mb, f, l in samples[::max(1, len(samples)//30)]:
    print(f"m in [{ma:.4f}, {mb:.4f})  f(m) = {f:.4f}   log2(1+m) = {math.log2(1+ma):.4f}..{math.log2(1+mb):.4f}   m = {ma:.4f}   L {l}")
