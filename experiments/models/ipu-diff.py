import importlib.machinery, importlib.util, sys, os, collections
os.environ.setdefault("PS2EMU_BUILD", "dev")
sys.dont_write_bytecode = True
l = importlib.machinery.SourceFileLoader("ip", "scripts/ipu-probe"); s = importlib.util.spec_from_loader("ip", l)
ip = importlib.util.module_from_spec(s); l.exec_module(ip)
ip.EMULATOR_FLAGS[:] = ["--software-gs"]
for name in sys.argv[1:]:
    probe = ip.SUITES[name](); data = probe.data()
    ps2 = ip.parse(ip.run_on_ps2(name, data, None, True), probe.commands)
    emu = ip.parse(ip.run_in_emulator(data, None, "diff-" + name), probe.commands)
    diffs = collections.Counter(); byval = collections.Counter(); n = 0
    for (label, word, _, kind), a, b in zip(probe.commands, ps2, emu):
        if kind != "raw16": continue
        va, vb = ip.values(kind, a["out"]), ip.values(kind, b["out"])
        for x, y in zip(va, vb):
            n += 1
            if x != y:
                diffs[x - y] += 1
                byval[("ps2>emu" if x > y else "ps2<emu", "neg" if y < 0 else "pos")] += 1
    print(name, n, "samples;", sum(diffs.values()), "differ;", dict(sorted(diffs.items())), dict(byval))
