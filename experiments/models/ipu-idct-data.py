"""The idct- suites' blocks beside the PS2's samples, into build/ipu-idct.pkl: a dict by suite of
(coefficients in raster order, the 64 samples in raster order)."""
import importlib.machinery, importlib.util, sys, pickle
sys.dont_write_bytecode = True
l = importlib.machinery.SourceFileLoader("ip", "scripts/ipu-probe"); s = importlib.util.spec_from_loader("ip", l)
ip = importlib.util.module_from_spec(s); l.exec_module(ip)
def positions(index):
    if index >= 4: return [256 + (index - 4) * 64 + i for i in range(64)]
    left, top = (index & 1) * 8, (index >> 1) * 8
    return [(top + y) * 16 + left + x for y in range(8) for x in range(8)]
out = {}
for name in [n for n in ip.SUITES if n.startswith("idct-")]:
    probe = ip.SUITES[name](); data = probe.data()
    ps2 = ip.parse(ip.run_on_ps2(name, data, None, True), probe.commands)
    rows, at = [], 0
    for (label, word, _, kind), a in zip(probe.commands, ps2):
        if kind != "raw16": continue
        samples = ip.values(kind, a["out"])
        for index in range(6):
            rows.append((tuple(probe.blocks[at]), tuple(samples[q] for q in positions(index)))); at += 1
    assert at == len(probe.blocks)
    out[name] = rows; print(name, len(rows))
pickle.dump(out, open("build/ipu-idct.pkl", "wb"))
