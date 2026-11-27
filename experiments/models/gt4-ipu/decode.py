import importlib.machinery, pathlib, sys
ROOT = pathlib.Path(__file__).resolve().parents[3]
mpeg = importlib.machinery.SourceFileLoader("mpeg", str(ROOT / "scripts/make_test_mpeg.py")).load_module()
T = mpeg.load_tables()
bits = sys.argv[1]
pos = 0
def take(n):
    global pos
    v = bits[pos:pos + n]; pos += n; return v
def match(table):
    for key, code in table.items():
        if bits.startswith(code, pos):
            return key, code
    return None, None
key, code = match({p: c for p, c in T.patterns.items()})
print("CBP", key, "code", code); take(len(code))
for block in range(6):
    if not (key >> (5 - block)) & 1:
        continue
    first = True
    print(f"block {block} at bit {pos}")
    while True:
        if first and bits.startswith("1", pos):
            take(1); s = take(1); print("   run 0 level 1", s); first = False; continue
        first = False
        k, c = match(T.coefficients[0])
        if k is None:
            print("   no code at", pos, bits[pos:pos + 24]); sys.exit()
        take(len(c))
        if k == "end":
            print("   end"); break
        if k == "escape":
            run = int(take(6), 2); level = int(take(12), 2)
            print(f"   escape run {run} level {level:#05x}"); continue
        s = take(1); print(f"   run {k[0]} level {k[1]} sign {s}")
print("ends at", pos)
