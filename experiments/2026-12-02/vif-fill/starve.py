"""When the look-ahead at a quadword's start found the FIFO empty, from edge.py --all's
listing (build/vif-fill/all.txt): each such look-ahead with the NOPs before the UNPACK, the
vectors read by then, the quadword, and whether it starved; then the costs per code word,
data word, read vector and filled vector, in cycles, for which one arrival time for quadword
8 parts those that starved from those that didn't.
usage: starve.py [--list]"""
import itertools, re, sys
rows = []
for line in open("build/vif-fill/all.txt"):
    m = re.match(r"(\S+) behind (\d+) NOPs\s+after read (\d+): next vector at quadword (\d+) byte\s+0: x (\S+)", line)
    if m:
        name, nops, read, quadword, x = m[1], int(m[2]), int(m[3]), int(m[4]), m[5]
        rows.append((name, nops, read + 1, quadword, x != "+0"))
if "--list" in sys.argv:
    for row in rows:
        if row[3] >= 8:
            print(*row)
at8 = [r for r in rows if r[3] == 8]
print(len(at8), "look-aheads at quadword 8,", sum(r[4] for r in at8), "starved")
best = []
steps = [x / 2 for x in range(0, 9)]
for c, d, v, f in itertools.product(steps, [1.0], steps, steps):
    times = [((nops + 3) * c + (32 - nops - 3) * d + reads * v + reads * f, starved) for _, nops, reads, _, starved in at8]
    starved = [t for t, s in times if s]; fed = [t for t, s in times if not s]
    if max(starved) < min(fed):
        best.append((min(fed) - max(starved), c, d, v, f, max(starved), min(fed)))
best.sort(reverse=True)
print(len(best), "of", len(steps) ** 3, "cost sets part them; widest gaps (gap, code, data, read, fill, last starved, first fed):")
for b in best[:8]:
    print("  ", b)
