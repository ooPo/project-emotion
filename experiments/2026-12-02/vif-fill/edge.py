"""What a filled vector holds by where in the transfer its look-ahead falls: UNPACKs with CL 1
of WL 2 behind 0 to 15 NOPs, in the 32- and 16-bit formats, whose every element is its own
number in the packet (counted in elements, from 0x1000). Each filled vector is printed as
where its x and y came from, relative to the next vector's start, with the quadword and the
word within it that start is at, when it isn't what the rule in src/vif/vif.cpp gives: x the
element at the start, y the one after if in the same 64 bits, else 0.
usage: edge.py [--emulator] [--all] [--offline]"""
import importlib.machinery, importlib.util, pathlib, struct, sys
sys.dont_write_bytecode = True
_l = importlib.machinery.SourceFileLoader("vp", "scripts/vif-unpack-probe"); _s = importlib.util.spec_from_loader("vp", _l)
vp = importlib.util.module_from_spec(_s); _l.exec_module(vp)
vp.RESULTS = pathlib.Path("build/vif-fill")
READS = 10
tests, plans = [], []
for (vn, vl) in [(2, 0), (0, 0), (1, 0), (3, 0), (2, 1), (1, 1), (3, 1)]:
    size = [4, 2][vl]
    for nops in range(16):
        test = vp.Test(f"{vp.FORMATS[(vn, vl)]} behind {nops} NOPs")
        test.put(*[0] * nops, vp.code(0x05, 0, 0), vp.code(0x01, 0, 1 | 2 << 8),
                 vp.code(0x60 | vn << 2 | vl, 2 * READS, 1 << 14))
        start = len(test.words) * 4 // size
        elements = READS * (vn + 1)
        values = [0x1000 + start + i for i in range(elements + (-elements * size % 4) // size)]
        test.words += values if size == 4 else [values[i] | values[i + 1] << 16 for i in range(0, len(values), 2)]
        test.put(0, 0, 0, 0)
        tests.append(test); plans.append((vn, size, start))
data = vp.data_of(tests)
if "--emulator" in sys.argv:
    raw = vp.run_in_emulator(data, "fill-edge")
else:
    raw = vp.run_on_ps2("fill-edge", data, "192.168.1.251", "--offline" in sys.argv)
def source(value, at):
    return "0" if value == 0 else f"{value - 0x1000 - at:+d}" if 0x1000 <= value < 0x2000 else f"{value:#x}"
for test, (vn, size, start), (registers, memory) in zip(tests, plans, vp.parse(raw, len(tests))):
    for read in range(READS):
        at = start + (read + 1) * (vn + 1)          # The next vector's start, in elements
        byte = at * size
        x, y, z, w = memory[(2 * read + 1) * 4:(2 * read + 1) * 4 + 4]
        expected_y = "+1" if byte // 8 == (byte + size) // 8 else "0"
        got = (source(x, at), source(y, at), source(z, at), source(w, at))
        expected = ("+0", expected_y, "+0", expected_y) if vn else ("+0",) * 4
        if read == READS - 1:
            continue  # What follows the data is codes, the leftovers suite's matter
        if got != expected or "--all" in sys.argv:
            print(f"{test.label:22} after read {read}: next vector at quadword {byte // 16} byte {byte % 16:2}: "
                  f"x {got[0]} y {got[1]} z {got[2]} w {got[3]}   (rule: x +0 y {expected_y})")
