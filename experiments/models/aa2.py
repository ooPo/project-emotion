import importlib.machinery, importlib.util, sys, gzip, struct, collections, pickle
sys.dont_write_bytecode = True
l = importlib.machinery.SourceFileLoader("gp", "scripts/gs-probe"); s = importlib.util.spec_from_loader("gp", l)
gp = importlib.util.module_from_spec(s); l.exec_module(gp)
W, H, C = gp.WIDTH, gp.HEIGHT, gp.CELL
kinds = ["POINT", "SPRITE", "LINE", "TRIANGLE"]; variants = ["flat", "blended", "gouraud", "fogged"]
data = {}
for suite in ("antialiased-2", "z-antialiased-2"):
    cmds = gp.SUITES[suite]().bytes()
    ps2 = struct.unpack(f"<{W*H}I", gzip.decompress((gp.RESULTS / f"{suite}.out.gz").read_bytes())[:W*H*4])
    emu = struct.unpack(f"<{W*H}I", gp.run_in_emulator(cmds, "aa2-" + suite)[:W*H*4])
    data[suite] = (ps2, emu)
    stats = collections.Counter()
    for i in range(W * H):
        if ps2[i] == emu[i]: continue
        x, y = i % W, i // W
        index = (y // C) * (W // C) + x // C
        key = (kinds[index % 4], variants[(index // 4) % 4])
        kind = "covered" if (ps2[i] == 0) != (emu[i] == 0) else "valued"
        if kind == "covered": kind += " (ps2 only)" if emu[i] == 0 else " (emulator only)"
        stats[key + (kind,)] += 1
    print(suite)
    for k, n in sorted(stats.items()): print("  ", k, n)
pickle.dump(data, open("build/aa2.pkl", "wb"))
