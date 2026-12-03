"""What channel 4 does started in chain mode with no data in flight, by CHCR's TAG as written:
a chain is run to its END, every word read, and the channel started again with QWC 0 and TAG
a REFE, a CNT, a NEXT, a REF or an END. After the first END's data sits a second chain (marks
5 and 6), where MADR is left; FDEC shows which data comes, if any. Every command is timed and
gives up, so nothing waits for ever.
usage: restart.py [--emulator]"""
import importlib.machinery, importlib.util, pathlib, sys
sys.dont_write_bytecode = True
_l = importlib.machinery.SourceFileLoader("ip", "scripts/ipu-probe"); _s = importlib.util.spec_from_loader("ip", _l)
ip = importlib.util.module_from_spec(_s); _l.exec_module(ip)
ip.RESULTS = pathlib.Path("build/ipu-chain"); ip.RESULTS.mkdir(parents=True, exist_ok=True)
def numbered(mark, n):
    return [sum((mark << 24 | i << 8 | j) << (32 * j) for j in range(4)) for i in range(n)]
probe = ip.Probe(); cases = []
for chcr in (0x104, 0x10000104, 0x20000104, 0x30000104, 0x70000104):
    probe.reset()
    quadwords, relocated = ip.ipu_chain([("CNT", numbered(1, 2)), ("END", numbered(3, 2)),
                                         ("CNT", numbered(5, 2)), ("END", numbered(6, 2))])
    probe.feed_chain(quadwords, relocated)
    for i in range(16):
        probe.timed(f"{chcr:#x} before {i}", ip.FDEC << 28 | (32 if i else 0), limit=200_000)
    probe.resume(chcr)
    for i in range(24):
        probe.timed(f"{chcr:#x} after {i}", ip.FDEC << 28 | 32, limit=200_000)
data = probe.data()
if "--emulator" in sys.argv:
    ip.build_probe(); raw = ip.run_in_emulator(data, None, "restart")
else:
    raw = ip.run_on_ps2("restart", data, "192.168.1.251", False)
results = ip.parse(raw, probe.commands)
def word(r):
    if not r["finished"]: return "never"
    v = int.from_bytes((r["cmd"] & 0xFFFFFFFF).to_bytes(4, "big"), "little")
    return f"{v >> 24:x}.{(v >> 8) & 0xFFFF}"
by = {}
for (label, *_), r in zip(probe.commands, results):
    chcr, when, _ = label.split(); by.setdefault((chcr, when), []).append(word(r))
for (chcr, when), words in by.items():
    runs = []
    for w in words:
        if runs and runs[-1][0] == w: runs[-1][1] += 1
        else: runs.append([w, 1])
    print(f"CHCR {chcr:10} {when:6}", " ".join(f"{w}x{n}" for w, n in runs))
