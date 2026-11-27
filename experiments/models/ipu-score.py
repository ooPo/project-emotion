import importlib.machinery, importlib.util, sys, os, concurrent.futures
os.environ.setdefault("PS2EMU_BUILD", "dev")
sys.dont_write_bytecode = True
l = importlib.machinery.SourceFileLoader("ip", "scripts/ipu-probe"); s = importlib.util.spec_from_loader("ip", l)
ip = importlib.util.module_from_spec(s); l.exec_module(ip)
ip.EMULATOR_FLAGS[:] = ["--software-gs"]
names = ["bdec-intra", "bdec-intra-big", "bdec-non-intra", "bdec-non-intra-big", "bdec-mpeg1", "bdec-mpeg1-non-intra", "bdec-range", "bdec-edges", "idec"]
def score(name):
    probe = ip.SUITES[name](); data = probe.data()
    ps2 = ip.parse(ip.run_on_ps2(name, data, None, True), probe.commands)
    emu = ip.parse(ip.run_in_emulator(data, None, "score-" + name), probe.commands)
    one = big = 0
    for (label, word, _, kind), a, b in zip(probe.commands, ps2, emu):
        for x, y in zip(ip.values(kind, a["out"]), ip.values(kind, b["out"])):
            if x != y:
                if abs(x - y) == 1: one += 1
                else: big += 1
    return name, one, big
with concurrent.futures.ThreadPoolExecutor(9) as pool:
    res = list(pool.map(score, names))
print(os.environ.get("IPU_ROW", "exact"), "off-by-1", sum(r[1] for r in res), "bigger", sum(r[2] for r in res), " ".join(f"{n}:{o}/{b}" for n, o, b in res))
