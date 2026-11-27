import importlib.machinery, importlib.util, sys, os, collections, struct, pickle
os.environ.setdefault("PS2EMU_BUILD", "dev")
sys.dont_write_bytecode = True
l = importlib.machinery.SourceFileLoader("vp", "scripts/vu-probe"); s = importlib.util.spec_from_loader("vp", l)
vp = importlib.util.module_from_spec(s); l.exec_module(vp)
data = {}
for name in vp.EFU_OPS:
    programs, see = vp.efu_values(name)
    blob = vp.commands(programs)
    ps2 = vp.parse(vp.run_on_ps2(f"values-{name}", blob, None, True), len(programs))
    emu = vp.parse(vp.run_in_emulator(blob, []), len(programs))
    ulps = collections.Counter(); rows = []
    for prog, (_, a), (_, b) in zip(programs, ps2, emu):
        ins = [struct.unpack_from("<4I", prog.data, i * 16) for i in range(vp.EFU_INPUTS)]
        for i, (x, y) in enumerate(zip(see(a), see(b))):
            ulps[x - y] += 1
            rows.append((ins[i], x, y))
    data[name] = rows
    print(f"{name:8}", dict(sorted(ulps.items())))
pickle.dump(data, open("build/efu.pkl", "wb"))
