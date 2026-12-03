"""Which quadwords the VIF found late, by how slowly it went: UNPACKs with CL 1 and WL from 2
to 6, so 1 to 5 vectors filled behind each one read, behind NOPs, every element numbered as
in edge.py. One line a test: for each quadword from the eighth whose first word starts a
vector, S where the filled vectors behind the vector before starved (hold the last data
read) and . where they were fed. V4-32 and V4-16 read a quadword and half of one a vector.
usage: pace.py [--emulator] [--offline]"""
import importlib.machinery, importlib.util, pathlib, sys
sys.dont_write_bytecode = True
_l = importlib.machinery.SourceFileLoader("vp", "scripts/vif-unpack-probe"); _s = importlib.util.spec_from_loader("vp", _l)
vp = importlib.util.module_from_spec(_s); _l.exec_module(vp)
vp.RESULTS = pathlib.Path("build/vif-fill")
tests, plans = [], []
for (vn, vl) in [(3, 0), (3, 1), (1, 0), (0, 0)]:
    size = [4, 2][vl]
    for wl in range(2, 7):
        for nops in (1, 5, 9, 13, 2, 3):
            reads = min(96 // wl, 255 // wl)
            test = vp.Test(f"{vp.FORMATS[(vn, vl)]} WL {wl} behind {nops:2} NOPs")
            test.put(*[0] * nops, vp.code(0x05, 0, 0), vp.code(0x01, 0, 1 | wl << 8),
                     vp.code(0x60 | vn << 2 | vl, reads * wl, 1 << 14))
            start = len(test.words) * 4 // size
            elements = reads * (vn + 1)
            values = [0x1000 + start + i for i in range(elements + (-elements * size % 4) // size)]
            test.words += values if size == 4 else [values[i] | values[i + 1] << 16 for i in range(0, len(values), 2)]
            test.put(0, 0, 0, 0)
            tests.append(test); plans.append((vn, size, start, wl, reads))
data = vp.data_of(tests)
if "--emulator" in sys.argv:
    raw = vp.run_in_emulator(data, "fill-pace")
else:
    raw = vp.run_on_ps2("fill-pace", data, "192.168.1.251", "--offline" in sys.argv)
print(" " * 30, "quadword:", " ".join(f"{q % 100:2}" for q in range(8, 60)))
for test, (vn, size, start, wl, reads), (registers, memory) in zip(tests, plans, vp.parse(raw, len(tests))):
    marks = {}
    for read in range(reads - 1):
        at = start + (read + 1) * (vn + 1)
        byte = at * size
        if byte % 16:
            continue
        x = memory[(wl * read + 1) * 4]
        same = all(memory[(wl * read + k) * 4] == x for k in range(1, wl))
        marks[byte // 16] = ("." if x == 0x1000 + at else "S" if x < 0x1000 + at else "?") if same else "m"
    print(f"{test.label:30}          ", " ".join(f"{marks.get(q, ' '):>2}" for q in range(8, 60)).rstrip())
