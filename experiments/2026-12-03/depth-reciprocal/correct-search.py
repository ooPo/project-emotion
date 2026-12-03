"""A search over ways of working depth's 32-bit reciprocal out from the setup table's entry A
by two corrections, each 'add what is missing': e1 = 1 - d * A cut to t1 places (signed: the
area is either side of the centre), R1 = A + A * e1 kept to r1 places (the product cut down,
or toward zero); e2 = 1 - d * R1 cut to t2 places, R2 = R1 + (R1's top k bits) * e2, then
r/8 added and cut to 32 bits. Scores each against the areas of points.py asked through two
products, and prints the best.
usage: correct-search.py"""
import sys, itertools
sys.path.insert(0, "experiments/2026-12-03/depth-reciprocal")
from points import points
from newton import UNDER
def entry(d):
    n = d.bit_length(); l = n - 9
    c2 = ((d >> l << l) << 1) + (1 << l)
    return (1 << (32 + n)) // c2 + (0 if UNDER[(d >> l << 1) | 1] else 1)
cases = [(d, d.bit_length(), entry(d), (1 << (31 + d.bit_length())) // d + over) for d, over, f, source in points() if source != "table" and d.bit_length() >= 10]
def first(d, n, A, t1, toward_zero, r1):
    e1 = (1 << t1) - ((d * A) >> (n + 31 - t1))  # 1 - d * A, t1 places
    product = A * e1  # 31 + t1 places
    shift = 31 + t1 - r1
    if toward_zero and product < 0: add = -((-product) >> shift)
    else: add = product >> shift
    return (A << (r1 - 31)) + add
def second(d, n, R1, r1, t2, k, o2, r):
    e2 = (1 << t2) - ((d * R1) >> (n + r1 - t2)) - o2
    top = R1 >> (r1 + 1 - k) if k else R1; places = k - 1 if k else r1
    S = R1 + ((top * e2) >> (places + t2 - r1))
    return (S + (r << (r1 - 34))) >> (r1 - 31)
if __name__ == "__main__":
    print(len(cases), "areas")
    results = []
    for t1 in range(20, 41):
        for toward_zero in (0, 1):
            for r1 in range(34, 41):
                firsts = [(d, n, first(d, n, A, t1, toward_zero, r1), want) for d, n, A, want in cases]
                for t2, k, o2, r in itertools.product(range(32, 45), (0, 12, 14, 16, 18, 20, 24), (0, 1), range(0, 8)):
                    good = sum(second(d, n, R1, r1, t2, k, o2, r) == want for d, n, R1, want in firsts)
                    if good >= 110: results.append((good, t1, "toward zero" if toward_zero else "down", r1, t2, k, o2, f"{r}/8"))
    results.sort(reverse=True)
    for r in results[:30]: print(r)
