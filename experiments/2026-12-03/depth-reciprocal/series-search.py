"""A search over ways of working depth's 32-bit reciprocal out as a series from the setup
table's entry A for the area's bucket, which keeps A's own error at the centre as the
console does (Newton's steps would correct it): x = (d - c) * A cut to tx places, x^2 cut to
t2, x^3 cut to t3, and R = A * (1 - x + x^2 - x^3), cut or rounded to 32 bits; sizes are
multiplied and cut, signs put back after. Scores each against the areas of points.py that
aren't centres, and prints the best.
usage: series-search.py [most to print]"""
import sys
sys.path.insert(0, "experiments/2026-12-03/depth-reciprocal")
from points import points
from newton import UNDER
def entry(d):
    n = d.bit_length(); l = n - 9
    c2 = ((d >> l << l) << 1) + (1 << l)  # Twice the centre
    return (1 << (32 + n)) // c2 + (0 if UNDER[(d >> l << 1) | 1] else 1), c2
cases = []
for d, over, f, source in points():
    n = d.bit_length()
    if n < 10 or source == "table": continue
    A, c2 = entry(d)
    if 2 * d != c2: cases.append((d, n, A, 2 * d - c2, (1 << (31 + n)) // d + over))
def sh(v, by): return v >> by if by >= 0 else v << -by
def run(n, A, delta2, tx, t2, t3, final, cubic):
    s = 1 if delta2 > 0 else -1
    X = (abs(delta2) * A) >> (n + 32 - tx)
    X2 = sh(X * X, 2 * tx - t2)
    X3 = sh(X2 * X, tx + t2 - t3) if cubic else 0
    tf = 48
    F = (1 << tf) - s * (X << (tf - tx)) + (X2 << (tf - t2)) - s * (X3 << (tf - t3))
    num = A * F
    return (num + (1 << tf - 1 if final else 0)) >> tf
if __name__ == "__main__":
    print(len(cases), "areas off their bucket's centre")
    results = []
    for tx in range(22, 45):
        for t2 in range(26, 47):
            for t3 in range(28, 47, 2):
                for final in (0, 1):
                    for cubic in (0, 1):
                        if not cubic and t3 > 28: continue
                        good = sum(run(n, A, delta2, tx, t2, t3, final, cubic) == want for d, n, A, delta2, want in cases)
                        results.append((good, tx, t2, t3, "rounded" if final else "cut", "cubic" if cubic else "square"))
    results.sort(reverse=True)
    for r in results[:int(sys.argv[1]) if len(sys.argv) > 1 else 15]: print(r)
