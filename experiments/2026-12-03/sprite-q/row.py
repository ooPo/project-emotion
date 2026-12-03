"""game-primitives-2's one sprite the emulator drew a row of differently (cell 42), by the
rule of docs/hardware/tables/gs_texturing.py: the texel row V on each of its pixel rows with
S, T and Q held at the exponent the second vertex's Q and the S and T give (-1), and at the
one the first vertex's Q of 1.248 gives (0). The console drew row 73 from texel row 29.
usage: row.py"""
import sys, importlib.machinery, importlib.util
from fractions import Fraction as F
sys.dont_write_bytecode = True
def load(name, path):
    l = importlib.machinery.SourceFileLoader(name, path); s = importlib.util.spec_from_loader(name, l)
    m = importlib.util.module_from_spec(s); l.exec_module(m); return m
tx = load("tx", "docs/hardware/tables/gs_texturing.py"); dp = load("dp", "experiments/models/depth-products.py")
t0, t1, q = 0x3efff480 & ~0xFF, 0x3e40ec3a & ~0xFF, 0x3f30eb6c
ay, by = 65 * 16 + 6, 78 * 16 + 14
for exponent in (-1, 0):
    T0, T1, Q = tx.held(t0, exponent, q), tx.held(t1, exponent, q), tx.held(q, exponent, q)
    gradient = dp.trunc(F(dp.through_tangent(T1 - T0, by - ay), 4)) * 4
    print("exponent", exponent, "V on rows 66 to 78:", [tx.divide(T0 + gradient * (y * 16 - ay), Q, 6) // 16 for y in range(66, 79)])
