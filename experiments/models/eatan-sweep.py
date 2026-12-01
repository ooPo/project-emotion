"""EATAN on the console over a sweep, beside the manual's series in PS2 arithmetic.

Asks a PS2 for EATAN of 4,000 x from 2^-12 to 2^12 and 500 negative ones, and for the division
(x - 1) / (x + 1) of each, so the series' argument is the console's own; then scores
eatan-orders.cpp's variants (which order the terms are added in, how the powers and products are
formed) against the results. Build that first:

    g++ -std=c++23 -O2 -I src experiments/models/eatan-orders.cpp src/common/ps2_float.cpp \
        -o build/efu/eatan-orders

What it showed, 2026-12-02: the series is the manual's, pi/4 first and the terms from the lowest
(1,046 of 1,999 results for x > 1 exact with the terms from the highest; the host's atan, 173),
but no variant in single precision is the console's: its small results aren't whole steps of
2^-24, EATAN(1) is 0x3F490FDA where pi/4 as the manual gives it is 0x3F490FDB, and EATAN(0) is
230 * 2^-31. The sum is kept wider than a float.
"""
import math, pickle, struct, subprocess, sys
sys.path.insert(0, "experiments/models")
import efu_ask

f = lambda v: struct.unpack("<I", struct.pack("<f", v))[0]
g = lambda w: struct.unpack("<f", struct.pack("<I", w))[0]
xs = [2.0 ** (-12 + 24 * i / 4000) for i in range(4000)]
xs += [-x for x in xs[::8]]
ws = [f(x) for x in xs]
results = efu_ask.ask("eatan", [(w, 0, 0, 0) for w in ws])

# x - 1 and x + 1 as PS2 arithmetic gives them, exact here but for the last place: Python's
# doubles hold both, and a PS2 cuts toward zero.
def cut(v):
    w = f(v)
    return w - 1 if abs(g(w)) > abs(v) else w
parts = [(cut(x - 1.0), cut(x + 1.0)) for x in xs]
ts = efu_ask.ask_q("div", [(n, d, 0, 0) for n, d in parts])

for label, chosen in (("x <= 1", [i for i in range(4000) if xs[i] <= 1]),
                      ("x > 1", [i for i in range(4000) if xs[i] > 1])):
    lines = "\n".join("%08x %08x %08x" % (ws[i], ts[i], results[i]) for i in chosen)
    scores = subprocess.run(["build/efu/eatan-orders"], input=lines, capture_output=True,
                            text=True).stdout.splitlines()
    scores.sort(key=lambda line: -int(line.split(": ")[1].split()[0]))
    host = sum(f(math.atan(xs[i])) == results[i] for i in chosen)
    print(label, "the host's atan:", host, "of", len(chosen))
    print("\n".join("  " + line for line in scores[:4]))

for x in (0.0, 1.0, 3.0, 2.0 ** 26):
    print(f"EATAN({x!r}) = {efu_ask.ask('eatan', [(f(x), 0, 0, 0)])[0]:08x}")
