"""The learnt digit table (learnt-table.txt, from table.cpp at cuts of 3 bits) as the list the
emulator keeps: each entry where it differs from the plain rule (+1 from 3/4, -1 below -3/4 on
the cuts' sum), as index * 4 + digit + 1.  usage: emit.py > the lines for ps2_float.cpp"""
L = open("experiments/2026-12-02/divider/learnt-table.txt").read().split()
C, CB, MIX = map(int, L[:3]); T = list(map(int, L[3:])); assert (C, CB, MIX) == (3, 3, 1)
out = []
for i, t in enumerate(T):
    e = ((i >> 6) + (i & 63)) & 63; e -= 64 if e >> 5 else 0
    if t != (1 if e >= 6 else -1 if e < -6 else 0): out.append(i * 4 + t + 1)
print("// %d entries" % len(out))
for at in range(0, len(out), 12): print("    " + " ".join("%d," % v for v in out[at:at + 12]))
