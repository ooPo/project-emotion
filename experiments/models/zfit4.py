import pickle
from fractions import Fraction
data = pickle.load(open("build/zfit.pkl","rb"))
s={}
for v,sh in data:
    v0,v1,v2=v; det=abs((v1[0]-v0[0])*(v2[1]-v0[1]) - (v2[0]-v0[0])*(v1[1]-v0[1])); s[det]=sh
items=list(s.items())
def rnd(x, bits, mode):  # x Fraction > 0, to `bits` significant bits
    e = x.numerator.bit_length() - x.denominator.bit_length()
    # scale so that mantissa in [2^(bits-1), 2^bits)
    sh = bits - 1 - e
    y = x * (Fraction(2) ** sh)
    while y >= 2**bits: sh -= 1; y = x * (Fraction(2) ** sh)
    while y < 2**(bits-1): sh += 1; y = x * (Fraction(2) ** sh)
    n = {"t": y.numerator // y.denominator, "u": -(-y.numerator // y.denominator),
         "r": (2*y.numerator + y.denominator) // (2*y.denominator)}[mode]
    return Fraction(n) / (Fraction(2) ** sh)
best=[]
for N in range(16, 42):
  for nm in "tur":
    rs = {d: rnd(Fraction(1, d), N, nm) for d, _ in items}
    for M in list(range(8, 44)) + [None]:
      for mm in "tur":
        if M is None and mm != "t": continue
        ok = 0
        for d, short in items:
            p = Fraction(d, 32) * rs[d]
            if M is not None: p = rnd(p, M, mm)
            ok += (p < Fraction(1, 32)) == short
        best.append((ok, N, nm, M, mm))
best.sort(key=lambda r: -r[0]); print(len(items), best[:12])
