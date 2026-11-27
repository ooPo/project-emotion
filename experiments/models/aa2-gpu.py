import importlib.machinery, importlib.util, sys, struct, pickle, os
os.environ["PS2EMU_BUILD"] = "dev"
sys.dont_write_bytecode = True
l = importlib.machinery.SourceFileLoader("gp", "scripts/gs-probe"); s = importlib.util.spec_from_loader("gp", l)
gp = importlib.util.module_from_spec(s); l.exec_module(gp)
W, H, C = gp.WIDTH, gp.HEIGHT, gp.CELL
cmds = gp.SUITES["antialiased-2"]().bytes()
sw = struct.unpack(f"<{W*H}I", gp.run_in_emulator(cmds, "sw")[:W*H*4])
gp.REPLAY_FLAGS[:] = ["--gpu"]
gpu = struct.unpack(f"<{W*H}I", gp.run_in_emulator(cmds, "gpu")[:W*H*4])
ch = lambda v: tuple((v >> s) & 0xFF for s in (0, 8, 16, 24))
for i in range(W*H):
    if sw[i] != gpu[i]:
        x, y = i % W, i // W; index = (y // C) * 16 + x // C
        print((x, y), "cell", index, "kind", ["POINT","SPRITE","LINE","TRIANGLE"][index % 4], ["flat","blended","gouraud","fogged"][(index//4)%4], "software", ch(sw[i]), "gpu", ch(gpu[i]))
