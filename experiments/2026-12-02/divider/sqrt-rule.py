"""The console's square roots (build/divider/sqrt.txt, from ask-sqrt.py) against one rule: the
root cut to 24 bits, and one more when what's left to the next root, times the root, is at
most k of a last place. Scans k.  usage: sqrt-rule.py"""
import math
rows = []
for line in open("build/divider/sqrt.txt"):
    m, odd, r = map(int, line.split())
    v = m << (23 + odd); fl = math.isqrt(v)
    # (fl + 1)^2 - v = what's short of the next root, in units where the root's last place is 1:
    # 2 * fl * (1 - frac) to first order. Kept exact, as an integer.
    rows.append((odd, (fl + 1) * (fl + 1) - v, fl, r - fl))
print(len(rows), "roots;", sum(u == 0 for o, s, fl, u in rows), "cut")
for shift in (20, 21, 22):
    best = max(range(0, 64), key=lambda k: sum((s <= (k << shift)) == u for o, s, fl, u in rows))
    print("short by at most %d << %d: %d right" % (best, shift, sum((s <= (best << shift)) == u for o, s, fl, u in rows)))
for k in range(8, 16):
    ok = sum((s <= (k << 20)) == u for o, s, fl, u in rows)
    print("  k = %d / 16 of 2^24: %d (%.2f%%); even %d odd %d" % (k, ok, 100 * ok / len(rows), sum((s <= (k << 20)) == u for o, s, fl, u in rows if not o), sum((s <= (k << 20)) == u for o, s, fl, u in rows if o)))
