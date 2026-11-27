import gzip, struct, sys
name = sys.argv[1] if len(sys.argv) > 1 else "uv-ramps"
ans = struct.unpack("<131072I", gzip.decompress(open(f"tests/hardware/results/{name}.out.gz","rb").read())[:524288])
for band in list(range(0, 6)) + [16, 17, 40]:
    y = band * 2
    row = [(x, ans[y*512+x]) for x in range(512) if ans[y*512+x]]
    x_first = row[0][0]
    x0 = (4*16 + band*9) / 16
    first = (8*16 + band % 16) / 16  # texels at x0
    us = [(x, p & 0xFF) for x, p in row]; vs = [(x, (p >> 8) & 0xFF) for x, p in row]
    uc = [x for i,(x,u) in enumerate(us[1:],1) if u != us[i-1][1]]
    vc = [x for i,(x,v) in enumerate(vs[1:],1) if v != vs[i-1][1]]
    # exact U at pixel x: first + (x - x0) / 32 texels; crossing where that reaches a whole number
    exact_u = [x0 + (k - first) * 32 for k in range(9, 14)]
    print(f"band {band} x0 {x0} first {first}: U steps at {uc[:5]}  exact U crossings {[round(e,2) for e in exact_u]}")
    print(f"      V steps at {vc[:5]}  (second row same: {[ans[(y+1)*512+x] for x in uc[:2]] == [ans[y*512+x] for x in uc[:2]]})")
