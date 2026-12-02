"""MUL.S on the console, a few of the multiplier's rows at a time.

fpu-mul-booth.py's model, Booth rows each cut at column 12, gives 96% of the products that sit
just above a step, and nothing said where the rest goes. This asks the console for products
whose second operand has only one, two or three Booth digits below its top, so only those
rows are at work, with the first operand chosen so the exact product ends just above a step:
then whether the console's result is a step low says how much those rows lost between them.

What they show:
  - A row alone, or rows 1 to 3 together, or rows 4 to 6 together, lose only what lies below
    column 12, as the old model has it.
  - Row 0 with any of rows 1 to 3 loses column 12 as well: a carry out of it isn't taken.
    Rows 0 to 3 with any of rows 4 to 6 lose columns 12 and 13. So the rows are added in
    groups, (0), (1, 2, 3), (4, 5, 6) and so on up, and where two groups meet, the low columns
    of one don't carry into the other. As a sum: row 0, plus rows 1 to 3 cut at column 13,
    plus rows 4 to 6 cut at column 14, plus the rest. That gives every one of the 29,920
    products of two rows and the 15,280 of the first set.
  - Three rows from different groups break it in 175 of 62,208, always by the console losing
    less. Most have digit 7 negative: its 1, at column 14, is lost when the row is alone, and
    kept when a carry out of columns 12 and 13 is lost beside it, both coming through
    together. So two small things at column 14 are halved into one at column 15, and one
    alone is dropped: an adder there whose sum bit isn't kept.
  - With every row at work the grouped sum does no better than the old model, 38,466 of the
    40,000 against 38,538. The tree that joins the groups isn't found.

Data, asked through efu_ask.ask_fpu("mul", ...) by ask() when missing, kept in build/efu:
  fpu-mul-3.pkl  one low digit, or one and its neighbour: 15,280 products
  fpu-mul-4.pkl  every pattern of two digits among rows 0 to 9: 29,920
  fpu-mul-5.pkl  420 patterns of three digits, and pairs among rows 5 to 10 further from the
                 step: 62,208
"""
import importlib.util, os, pickle, random, sys

_spec = importlib.util.spec_from_file_location("booth", os.path.join(os.path.dirname(__file__), "fpu-mul-booth.py"))
booth = importlib.util.module_from_spec(_spec); _spec.loader.exec_module(booth)
ONE = 0x3F800000

def near_a_step(cases, r, pattern, low, limit_bits, count):
    """Adds `count` first operands whose product with 1.0 + low ends t << s above a step."""
    s = (low & -low).bit_length() - 1
    width = 23 - s
    inverse = pow(low >> s, -1, 1 << width)
    limit = 1 << max(2, limit_bits - s)
    ts = list(range(limit)) if limit <= count else list(range(16)) + [r.randrange(limit) for _ in range(count - 16)]
    for t in ts:
        w = (t * inverse) & ((1 << width) - 1)
        ma = (0x800000 | ((r.getrandbits(s) << width) if s else 0) | w) & 0xFFFFFF
        cases.append((pattern, low, t << s, ma))

def patterns(limit, keep):
    found = {}
    for low in range(1, limit):
        digits = booth.digits(0x800000 | low)[:11]
        pattern = tuple((i, d) for i, d in enumerate(digits) if d)
        if keep(pattern):
            found.setdefault(pattern, low)
    return sorted(found.items())

def ask():
    sys.path.insert(0, "experiments/models")
    import efu_ask
    def keep(name, cases):
        pairs = [(ONE | (ma & 0x7FFFFF), ONE | low) for _, low, _, ma in cases]
        pickle.dump((cases, pairs, efu_ask.ask_fpu("mul", pairs)), open(name, "wb"))
    if not os.path.exists("build/efu/fpu-mul-3.pkl"):
        r, cases = random.Random(2026), []
        for c in (1, 3, 5, 7):
            for j in range(22):
                if (c << j) < 1 << 22:
                    low = c << j
                    near_a_step(cases, r, tuple((i, d) for i, d in enumerate(booth.digits(0x800000 | low)[:11]) if d), low, 16, 400)
        keep("build/efu/fpu-mul-3.pkl", cases)
    if not os.path.exists("build/efu/fpu-mul-4.pkl"):
        r, cases = random.Random(77), []
        for pattern, low in patterns(1 << 20, lambda p: len(p) <= 2 and all(i <= 9 for i, _ in p)):
            near_a_step(cases, r, pattern, low, 16, 160)
        keep("build/efu/fpu-mul-4.pkl", cases)
    if not os.path.exists("build/efu/fpu-mul-5.pkl"):
        r, cases = random.Random(99), []
        triples = patterns(1 << 22, lambda p: len(p) == 3 and p[-1][0] <= 9)
        r.shuffle(triples)
        for pattern, low in triples[:420]:
            near_a_step(cases, r, pattern, low, 17, 110)
        for pattern, low in patterns(1 << 22, lambda p: len(p) <= 2 and p[0][0] >= 5):
            near_a_step(cases, r, pattern, low, 21, 160)
        keep("build/efu/fpu-mul-5.pkl", cases)

def rows(ma, digits):
    """Each row cut at column 12; a negative one the complement from its own lowest column,
    with its 1 for digits 6 and 8 up."""
    out = [0] * 13
    for i, d in enumerate(digits):
        if d > 0:
            out[i] = ((d * ma) << (2 * i)) >> 12 << 12
        elif d < 0:
            out[i] = ((-((-d * ma) << (2 * i)) - (1 << (2 * i))) >> 12 << 12) + ((1 << (2 * i)) if i >= 6 and i != 7 else 0)
    return out

def uniform(w):
    return sum(w)

def grouped(w):
    return w[0] + ((w[1] + w[2] + w[3]) >> 13 << 13) + ((w[4] + w[5] + w[6]) >> 14 << 14) + sum(w[7:])

def right(pairs, results, total):
    count = 0
    for (a, b), result in zip(pairs, results):
        ma, mb = (a & 0x7FFFFF) | 0x800000, (b & 0x7FFFFF) | 0x800000
        product = ma * mb
        shift = 24 if product >> 47 else 23
        low = result != booth.exact(a, b)
        count += ((total(rows(ma, booth.digits(mb))) >> shift) < (product >> shift)) == low
    return count

if __name__ == "__main__":
    ask()
    sets = []
    for name, file in (("one digit, or two together", "fpu-mul-3"), ("two rows", "fpu-mul-4"), ("three rows, and upper pairs", "fpu-mul-5")):
        _, pairs, results = pickle.load(open(f"build/efu/{file}.pkl", "rb"))
        sets.append((name, pairs, results))
    pairs, results, isolated = pickle.load(open("build/efu/fpu-mul-2.pkl", "rb"))
    sets.append(("every row, just above a step", pairs[isolated:], results[isolated:]))
    pairs, results = pickle.load(open("build/efu/fpu-mul-1.pkl", "rb"))
    sets.append(("1.0 first, 1.0 second, random", pairs, results))
    for name, pairs, results in sets:
        print(f"{name:30} rows cut at 12 {right(pairs, results, uniform):6}, in groups {right(pairs, results, grouped):6}, of {len(pairs)}")
