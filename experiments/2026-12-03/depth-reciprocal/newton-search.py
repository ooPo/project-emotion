"""A search over ways of working depth's 32-bit reciprocal out by Newton's steps from the
setup table's entry A for the area's bucket (32 bits, the one under 1/c or over as measured):
P1 = d * A cut to t1 places, R1 = A * (2 - P1) cut to r1 places, P2 = d * R1 cut to t2 places,
R2 = R1 * (2 - P2) cut or rounded to 32 bits; each '2 -' as a two's complement or a one's.
Scores each against the areas of points.py asked through two products (with `table`, the
table's own centres too, where R2 would have to give A back) and prints the best.
usage: newton-search.py [table]"""
import sys, itertools
sys.path.insert(0, "experiments/2026-12-03/depth-reciprocal")
from points import points
from newton import UNDER
def entry(d):
    n = d.bit_length(); l = n - 9
    c2 = ((d >> l << l) << 1) + (1 << l)  # Twice the centre
    top = (d >> l << 1) | 1
    under = (1 << (32 + n)) // c2
    return under + (0 if UNDER[top] else 1)
cases = []
for d, over, f, source in points():
    n = d.bit_length()
    if n < 10 or source == "table": continue
    cases.append((d, n, entry(d), (1 << (31 + n)) // d + over))
if "table" in sys.argv:  # The centres themselves, as areas of 20 bits: asked through one product
    for top, under in UNDER.items():
        d = top << 10; n = 20
        cases.append((d, n, entry(d), (1 << 51) // d + (0 if under else 1)))
print(len(cases), "areas")
def run(d, n, A, t1, o1, r1, t2, o2, final):
    P1 = (d * A) >> (n + 31 - t1)
    R1 = (A * ((2 << t1) - P1 - o1)) >> (t1 + 31 - r1)
    P2 = (d * R1) >> (n + r1 - t2)
    num = R1 * ((2 << t2) - P2 - o2); shift = r1 + t2 - 31
    return (num + final) >> shift if final < 2 else (num + (1 << shift - 1)) >> shift
results = []
for t1 in range(20, 41, 2):
    for r1 in range(31, 41):
        for t2 in range(32, 45):
            for o1, o2 in itertools.product((0, 1), repeat=2):
                for final in (0, 2):
                    good = sum(run(d, n, A, t1, o1, r1, t2, o2, final) == want for d, n, A, want in cases)
                    results.append((good, t1, o1, r1, t2, o2, "cut" if final == 0 else "rounded"))
results.sort(reverse=True)
for r in results[:20]: print(r)
