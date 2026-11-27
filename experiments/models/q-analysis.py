import gzip, struct, math
ans = struct.unpack("<131072I", gzip.decompress(open("tests/hardware/results/q-ramps.out.gz","rb").read())[:524288])
for band in range(0, 12):
    y = band * 2
    l = band % 4
    k = (16 << l) + (band * 5) % max(16, 7 * 16 - (16 << l))
    x0 = (4 * 16 + band * 9) / 16
    row = [(x, ans[y*512+x]) for x in range(512) if ans[y*512+x]]
    levels = [(x, ((p >> 16) & 0xFF) // 36) for x, p in row]
    changes = [(x, lv) for i, (x, lv) in enumerate(levels) if i and lv != levels[i-1][1]]
    def lod(x):
        q = 1 + (x - x0) / 416
        return k / 16 - math.log2(q) * (1 << l)
    # where exact rounding would change: LOD crosses n + 0.5
    exact_changes = []
    for i in range(1, len(levels)):
        a, b = levels[i-1][0], levels[i][0]
        if math.floor(lod(a) + 0.5) != math.floor(lod(b) + 0.5):
            exact_changes.append((b, math.floor(lod(b) + 0.5)))
    print(f"band {band:2} L {l} K {k/16:5.2f}: console {changes}")
    print(f"{'':20} exact   {exact_changes}")
