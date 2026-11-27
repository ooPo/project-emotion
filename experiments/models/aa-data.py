import importlib.machinery, importlib.util, sys, gzip, struct, pickle
sys.dont_write_bytecode = True
l = importlib.machinery.SourceFileLoader("gp", "scripts/gs-probe"); s = importlib.util.spec_from_loader("gp", l)
gp = importlib.util.module_from_spec(s); l.exec_module(gp)
prims = []
orig_vertex, orig_color, orig_reg = gp.vertex, gp.color, gp.Commands.reg
cur = {}
def rec_color(c, r, g, b, a): cur["color"] = (r, g, b, a); orig_color(c, r, g, b, a)
def rec_vertex(c, x, y, *rest):
    cur.setdefault("v", []).append((x, y))
    need = 2 if cur["kind"] & 7 == gp.LINE else 3
    if len(cur["v"]) == need: prims.append((cur["kind"], cur["color"], list(cur["v"]), cur.get("sc"))); cur["v"] = []
def rec_reg(self, r, v):
    if r == gp.PRIM: cur["kind"] = v; cur["v"] = []
    if r == gp.SCISSOR_1: cur["sc"] = v
    orig_reg(self, r, v)
gp.color, gp.vertex, gp.Commands.reg = rec_color, rec_vertex, rec_reg
bg_cmds = gp.antialiased(44).bytes()
gp.color, gp.vertex, gp.Commands.reg = orig_color, orig_vertex, orig_reg
full = gp.antialiased(44).bytes()
assert gzip.decompress((gp.RESULTS / "antialiased.cmd.gz").read_bytes()) == full
ps2 = gzip.decompress((gp.RESULTS / "antialiased.out.gz").read_bytes())
bg = gp.run_in_emulator(bg_cmds)
emu = gp.run_in_emulator(full)
n = gp.WIDTH * gp.HEIGHT
u = lambda b: struct.unpack(f"<{n}I", b[:n * 4])
pickle.dump({"prims": prims, "ps2": u(ps2), "bg": u(bg), "emu": u(emu), "LINE": gp.LINE, "AA1": gp.AA1, "BLENDED": gp.BLENDED}, open("build/aa.pkl", "wb"))
print(len(prims), prims[:2])
