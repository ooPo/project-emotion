"""Sets each domain's work in a clock trace beside the others': how much of a run the EE and the
graphics side work at once, each alone, or neither, and what the EE waits on meanwhile.

usage: overlap_trace.py build/profile-phases/<scene>.trace.json  (from scripts/profile-phases)
"""
import re, collections, sys
ev = collections.defaultdict(list)
for line in open(sys.argv[1]):
    m = re.search(r'"tid":(\d+),"name":"(\w+) ([^"]+)","ts":([\d.]+),"dur":(-?[\d.]+)', line)
    if m:
        a = float(m.group(4)) / 1000
        ev[int(m.group(1))].append((a, a + float(m.group(5)) / 1000, m.group(2), m.group(3)))
def union(iv):
    out = []
    for a, b in sorted(iv):
        if out and a <= out[-1][1]: out[-1][1] = max(out[-1][1], b)
        else: out.append([a, b])
    return out
def minus(A, B):
    out = []; j = 0
    for a, b in A:
        cur = a
        while j < len(B) and B[j][1] <= cur: j += 1
        k = j
        while k < len(B) and B[k][0] < b:
            if B[k][0] > cur: out.append([cur, B[k][0]])
            cur = max(cur, B[k][1]); k += 1
        if cur < b: out.append([cur, b])
    return out
def inter(A, B):
    out = []; i = j = 0
    while i < len(A) and j < len(B):
        a = max(A[i][0], B[j][0]); b = min(A[i][1], B[j][1])
        if a < b: out.append([a, b])
        if A[i][1] < B[j][1]: i += 1
        else: j += 1
    return out
tot = lambda X: sum(b - a for a, b in X)
steps = lambda t: union([(a, b) for a, b, k, o in ev[t] if k == 'step'])
G, S, I = steps(2), steps(3), steps(1)
Est = steps(0)
waits = collections.defaultdict(list)
for a, b, k, o in ev[0]:
    if k in ('read', 'held'): waits[k + ' ' + o].append((a, b))
Ew = union([x for v in waits.values() for x in v])
E = minus(Est, Ew)
t0 = min(a for a, b in Est); t1 = max(b for a, b in Est); span = t1 - t0
pc = lambda x: "%5.1f%%" % (100 * x / span)
print("run %.0f ms" % span)
print("EE working", pc(tot(E)), " graphics side working", pc(tot(G)), " GS working", pc(tot(S)), " IOP working", pc(tot(I)))
print("both EE and graphics", pc(tot(inter(E, G))), " EE alone", pc(tot(minus(E, G))), " graphics alone", pc(tot(minus(G, E))), " neither", pc(span - tot(union(E + G))))
for name, iv in sorted(waits.items()):
    u = union(iv)
    print("EE %-14s %s  of it graphics working %s, GS working %s, neither %s" % (name, pc(tot(u)), pc(tot(inter(u, G))), pc(tot(inter(u, S))), pc(tot(minus(minus(u, G), S)))))
N = minus([[t0, t1]], union(E + G))
print("neither: GS working", pc(tot(inter(N, S))), " IOP working", pc(tot(inter(N, I))))
