import importlib.machinery, importlib.util, sys, gzip, collections
sys.dont_write_bytecode = True
l = importlib.machinery.SourceFileLoader("gf", "scripts/gs-frame"); s = importlib.util.spec_from_loader("gf", l)
gf = importlib.util.module_from_spec(s); l.exec_module(gf)
name = "cube"
commands = gzip.decompress(gf.saved(name, "cmd").read_bytes())
clearing = gf.Commands(); gf.clear_vram(clearing)
writes = gf.recorded_writes_from(commands)[len(clearing.words) - 1:]
_, frames = gf.build_commands(writes)
emu = gf.run_in_emulator(commands); hw = gzip.decompress(gf.saved(name, "out").read_bytes())
at = gf.VRAM_WIDTH * gf.VRAM_HEIGHT * 4
base, w, h, psm, bpp = frames[0]
ps2, ours = hw[at:at + w*h*4], emu[at:at + w*h*4]
ch = lambda b, i: tuple(b[i:i+4])
cat = collections.Counter(); ex = []
for i in range(0, w*h*4, 4):
    if ps2[i:i+4] == ours[i:i+4]: continue
    P, O = ch(ps2, i), ch(ours, i)
    k = ("rgb same" if P[:3] == O[:3] else "rgb differs") + (", alpha same" if P[3] == O[3] else ", alpha differs")
    k += ", ps2 bg" if P == (0,0,0,0) or P[3] == 0 else ""
    k += ", ours bg" if O[3] == 0 else ""
    cat[k] += 1
    if len(ex) < 25: ex.append(((i//4) % w, (i//4)//w, P, O))
print(cat)
for e in ex: print(e)
