import importlib.machinery, importlib.util, sys
from fractions import Fraction
from math import floor, ceil
sys.dont_write_bytecode=True
l=importlib.machinery.SourceFileLoader("d","scripts/gs-depth"); s=importlib.util.spec_from_loader("d",l); d=importlib.util.module_from_spec(s); l.exec_module(d)
c=d.colour
def cut(g, bits, how):
    v = g * 2**bits
    r = {"zero": (floor(v) if v >= 0 else ceil(v)), "down": floor(v), "up": ceil(v)}[how]
    return Fraction(r, 2**bits)
def model_of(pos0, ystep="zero"):
    def rule(v):
        gx, gy = d.gradients(v, 20)
        gxb, gyb = c.toward_zero(gx,10), c.toward_zero(gy,10)
        gyi = cut(gy,4,ystep) if ystep != 'chain' else None
        top = min(v, key=lambda p:(p[1],p[0])); left = min(v, key=lambda p:(p[0],p[1]))
        start = -(-top[0]//16)//2*2
        def chain(x, row):
            return left[2][0] + gxb*(x - Fraction(left[0],16)) + gyb*(row - Fraction(left[1],16))
        def value(x, y):
            row = y//2*2 + (0 if left is top else 1)
            pos = (x - start) % 4
            a = chain(x - pos + 2, row)
            if pos == 2: on = a
            elif pos == 3: on = a + cut(gx,4,"down")
            elif pos == 1: on = a - cut(gx,4,"up")
            else: on = pos0(a, gx, chain(x, row))
            if ystep == 'chain':
                return on + (y-row)*gyb
            return on + (y-row)*gyi
        return value
    def model(v):
        if c.middle_on_left(v):
            m=[(16-p[0],p[1],p[2]) for p in v]; f=rule(m); return lambda x,y: floor(f(1-x,y))
        f=rule(v); return lambda x,y: floor(f(x,y))
    return model
up2 = lambda a,g,ch: a - cut(2*g,4,"up")
variants = {
  "rows toward zero": model_of(up2, "zero"),
  "rows down": model_of(up2, "down"),
  "rows up": model_of(up2, "up"),
  "rows on chain": model_of(up2, "chain"),
}
suites = sys.argv[1:] or ["z-shallow-ramps","z-half-ramps","z-ramps","z-unit-ramps","z-gouraud-triangles","z-invariance","z-bent-left-ramps"]
print(f"{'':20}" + "".join(f"{n[2:]:>18}" for n in suites))
for label, m in variants.items():
    line = f"{label:20}"
    for n in suites:
        r,t = d.score(n, m); line += f"{100*r/t:17.2f}%"
    print(line, flush=True)
