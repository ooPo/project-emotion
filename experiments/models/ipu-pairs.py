import importlib.machinery, importlib.util, sys, os, collections, math, random, struct
os.environ.setdefault("PS2EMU_BUILD", "dev")
sys.dont_write_bytecode = True
l = importlib.machinery.SourceFileLoader("ip", "scripts/ipu-probe"); s = importlib.util.spec_from_loader("ip", l)
ip = importlib.util.module_from_spec(s); l.exec_module(ip)
ip.EMULATOR_FLAGS[:] = ["--software-gs"]
ZZ = [0,1,8,16,9,2,3,10,17,24,32,25,18,11,4,5,12,19,26,33,40,48,41,34,27,20,13,6,7,14,21,28,
      35,42,49,56,57,50,43,36,29,22,15,23,30,37,44,51,58,59,52,45,38,31,39,46,53,60,61,54,47,55,62,63]
def blocks(name):
    """The coefficient blocks each suite's macroblocks hold, in order."""
    out = []
    if name == "bdec-pairs":
        for dc in (400, 700, -700):
            for position in (1, 2, 3, 5, 9, 14, 20, 35, 63):
                for level in (100, 300, 600, -600):
                    out.append([(0, dc), (position, level)])
    else:
        rng = random.Random("bdec pairs")
        for group in range(4):
            for _ in range(64):
                first, second = sorted(rng.sample(range(64), 2))
                levels = [rng.choice([-1, 1]) * rng.randint(1, 250) for _ in range(2)]
                out.append([(first, levels[0]), (second, levels[1])])
    return out
def coeffs(pairs):
    c = [0] * 64
    for pos, level in pairs:
        v = 2 * level + (1 if level > 0 else -1)
        c[ZZ[pos]] = max(-2048, min(2047, v))
    if sum(c) % 2 == 0: c[63] ^= 1
    return c
def exact(c):
    out = []
    for y in range(8):
        for x in range(8):
            s = 0.0
            for v in range(8):
                for u in range(8):
                    cu = math.sqrt(0.5) if u == 0 else 1; cv = math.sqrt(0.5) if v == 0 else 1
                    s += cu * cv * c[v*8+u] * math.cos((2*x+1)*u*math.pi/16) * math.cos((2*y+1)*v*math.pi/16)
            out.append(s / 4)
    return out
rows = []
for name in sys.argv[1:]:
    probe = ip.SUITES[name](); data = probe.data()
    ps2 = ip.parse(ip.run_on_ps2(name, data, None, True), probe.commands)
    emu = ip.parse(ip.run_in_emulator(data, None, "pairs-" + name), probe.commands)
    raw = [(a, b) for (label, word, _, kind), a, b in zip(probe.commands, ps2, emu) if kind == "raw16"]
    for pairs, (a, b) in zip(blocks(name), raw):
        va = ip.values("raw16", a["out"]); vb = ip.values("raw16", b["out"])
        e = exact(coeffs(pairs))
        for i in range(64):
            y, x = divmod(i, 8)
            k = y * 16 + x
            rows.append((name, tuple(pairs), i, e[i], va[k], vb[k]))
import pickle; pickle.dump(rows, open("build/ipu-pairs.pkl", "wb"))
st = collections.Counter()
for name, pairs, i, e, p, m in rows:
    st[(name, "ps2==emu" if p == m else ("off1" if abs(p - m) == 1 else "big"))] += 1
print(st)
