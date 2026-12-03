"""The words FDEC reads back in each case of ipu-probe's chain-interludes, on the console and
here, as runs: where in the chain's data each side is, case by case. A word is 0xMMIIJJ.. as
the suite numbers it: mark MM (which tag's data), quadword II, word JJ.
usage: words.py [text a case's label must hold]"""
import importlib.machinery, importlib.util, sys, itertools
sys.dont_write_bytecode = True
_l = importlib.machinery.SourceFileLoader("ip", "scripts/ipu-probe"); _s = importlib.util.spec_from_loader("ip", _l)
ip = importlib.util.module_from_spec(_s); _l.exec_module(ip)
want = sys.argv[1] if len(sys.argv) > 1 else ""
probe = ip.chain_interludes_suite(); data = probe.data()
ps2 = ip.parse(ip.run_on_ps2("chain-interludes", data, None, True), probe.commands)
ip.build_probe()
here = ip.parse(ip.run_in_emulator(data, None, "words"), probe.commands)
def runs(words):
    out = []
    for w in words:
        if w is None: key = "never"
        else: key = f"{w >> 24:x}.{(w >> 8) & 0xFFFF}"   # mark.quadword
        if out and out[-1][0] == key: out[-1][1] += 1
        else: out.append([key, 1])
    return " ".join(f"{k}x{n}" for k, n in out)
cases = {}
for command, a, b in zip(probe.commands, ps2, here):
    label = command[0] if isinstance(command, tuple) else getattr(command, "label", str(command))
    if ", after, word" not in label: continue
    case = label.split(", after, word")[0]
    cases.setdefault(case, ([], []))
    for side, r in zip(cases[case], (a, b)):
        side.append(r)
print("a result is:", ps2[len(ps2) // 2])
def word(r):
    if not r["finished"]: return None
    v = r["cmd"] & 0xFFFFFFFF
    return int.from_bytes(v.to_bytes(4, "big"), "little")   # FDEC gives the stream's bytes first to last
for case, (a, b) in cases.items():
    if want not in case: continue
    wa, wb = [word(r) for r in a], [word(r) for r in b]
    print(case); print("   PS2 ", runs(wa)); print("   here", runs(wb)) if wa != wb else print("   here the same")
