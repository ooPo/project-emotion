import importlib.machinery, importlib.util, sys
from fractions import Fraction
sys.dont_write_bytecode = True
l = importlib.machinery.SourceFileLoader("gd", "scripts/gs-depth"); s = importlib.util.spec_from_loader("gd", l)
d = importlib.util.module_from_spec(s); l.exec_module(d)
c = d.colour
orig = d.gradients
def rounded(bits):
    def g(v, significant_bits):
        gx, gy = c.exact_gradients(v, 0)
        a = abs(c.doubled_area(v)); S = bits - 1 + a.bit_length()
        r = (2 * (1 << S) // a + 1) // 2
        f = Fraction(r * a, 1 << S)
        return gx * f, gy * f
    return g
suites = d.SUITES + ["z-bottom-left-ramps", "z-bottom-left-ramps-down", "z-bottom-left-ramps-vertical"]
cands = [("trunc40", orig)] + [(f"round{b}", rounded(b)) for b in map(int, sys.argv[1:])]
print(f"{'':30}" + "".join(f"{n:>10}" for n, _ in cands))
tot = [0]*len(cands)
for name in suites:
    line = f"{name:30}"
    for i, (n, g) in enumerate(cands):
        d.gradients = g
        r, t = d.score(name, d.fours())
        tot[i] += t - r
        line += f"{100*r/t:9.2f}%"
    print(line, flush=True)
print(f"{'pixels off':30}" + "".join(f"{x:10}" for x in tot))
