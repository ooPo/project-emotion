import importlib.machinery, importlib.util, sys
from math import floor
sys.dont_write_bytecode = True
l = importlib.machinery.SourceFileLoader("ci", "scripts/gs-interpolation"); s = importlib.util.spec_from_loader("ci", l)
c = importlib.util.module_from_spec(s); l.exec_module(c)
def mirror_model(offset_px, offset_16):
    def model(v, rows, channel):
        if c.middle_on_left(v):
            m = [(offset_16 - p[0], p[1], p[2]) for p in v]
            rule = c.block_rule(m, channel)
            return lambda x, y: floor(rule(offset_px - x, y))
        rule = c.block_rule(v, channel)
        return lambda x, y: floor(rule(x, y))
    return model
suites = c.SUITES + ["bottom-left-ramps"]
models = {"1 - x (now)": mirror_model(1, 16), "-x": mirror_model(0, 0), "-x, vertex 16 - x": mirror_model(0, 16), "1 - x, vertex -x": mirror_model(1, 0)}
totals = {k: [0, 0] for k in models}
for name in suites:
    line = f"{name:24}"
    for label, m in models.items():
        r, t = c.score(name, m); totals[label][0] += r; totals[label][1] += t
        line += f" {100*r/t:7.2f}%"
    print(line, flush=True)
print("all" + " " * 21 + "".join(f" {100*a/b:7.3f}%" for a, b in totals.values()))
print("models:", list(models))
