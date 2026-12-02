"""The digit table learnt with the digit before in its index (learnt-table-prev.txt, from
table-prev.cpp with PREV 1 at cuts of 3 bits) as the list the emulator keeps: each entry where
it differs from the plain rule (+1 from 3/4, -1 below -3/4 on the cuts' sum), as
index * 4 + digit + 1, the index being (the digit before + 1) * 4096 + the sum word's cut * 64
+ the carry word's.  usage: emit-prev.py > the lines for ps2_float.cpp"""
L = open("experiments/2026-12-02/divider/learnt-table-prev.txt").read().split()
C, CB, MIX = map(int, L[:3]); T = list(map(int, L[3:])); assert (C, CB, MIX) == (3, 3, 1) and len(T) == 3 * 4096 + 4096
out = []
for i, t in enumerate(T[:3 * 4096]):
    e = (((i >> 6) & 63) + (i & 63)) & 63; e -= 64 if e >> 5 else 0
    if t != (1 if e >= 6 else -1 if e < -6 else 0): out.append(i * 4 + t + 1)
print("// %d entries" % len(out))
for at in range(0, len(out), 12): print("    " + " ".join("%d," % v for v in out[at:at + 12]))
