"""How the point where depth's 32-bit reciprocal turns from the one under 1/d to the one over
moves with an area's place in its bucket (its top 9 bits), over every area asked (areas.py):
fits threshold = a + k * place * g(m), place from 0 at the bucket's start to 1 at its end and
m the area as a fraction from 1/2 to 1, for several g, and prints how many areas each gets.
usage: ramp.py"""
import pickle, sys
from fractions import Fraction as F
from math import floor
def load():
    k = pickle.load(open("build/gs-ask/depth-areas.pkl", "rb")); out = []
    for d, over in {w * h: v for (w, h), v in k.items() if v is not None}.items():
        n = d.bit_length(); shift = 31 + n; exact = F(1 << shift, d)
        if n < 10: continue
        out.append((d, n, float(exact - floor(exact)), over, (d % (1 << n - 9)) / (1 << n - 9), d / (1 << n)))
    return out
FORMS = {"1": lambda m: 1, "1/m - 1": lambda m: 1 / m - 1, "1 - m": lambda m: 1 - m, "1/m^2 - 1": lambda m: 1 / m ** 2 - 1,
         "(1/m - 1)^2": lambda m: (1 / m - 1) ** 2, "1/m^3 - 1": lambda m: 1 / m ** 3 - 1, "1/m^4": lambda m: 1 / m ** 4, "1/m^3": lambda m: 1 / m ** 3, "1/m^2": lambda m: 1 / m ** 2, "1/m": lambda m: 1 / m}
if __name__ == "__main__":
    pts = load(); print(len(pts), "areas")
    for name, g in FORMS.items():
        best = max((sum((f >= a / 100 + k / 100 * pos * g(m)) == over for d, n, f, over, pos, m in pts), a / 100, k / 100) for a in range(25, 50) for k in range(0, 150, 2))
        print(f"g = {name:12}: threshold {best[1]:.2f} + {best[2]:.2f} * place * g gets {best[0]}")
