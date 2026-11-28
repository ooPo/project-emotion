"""Candidate rules for how depth's step is put together, scored on what the console drew
(depth-halves.py's and depth-two-edges.py's ramps): which number is split at 16 bits, the Z
differences or their combination with the edges, and how each piece is rounded. The lower piece
goes through the tangent-line reciprocal of the area, the upper through one of 32 significant
bits, rounded."""
import sys, pickle, importlib
from fractions import Fraction
from math import floor
sys.path.insert(0, "experiments/models")
def trunc(x): return floor(x) if x >= 0 else -floor(-x)
def centre_of(w):
    if w & (w - 1) == 0: return Fraction(w)
    low = w.bit_length() - 9
    return Fraction((w >> low << low) + (1 << low - 1)) if low > 0 else w + Fraction(1, 1 << (1 - low))
def tangent(d):
    c = centre_of(d); return (2 * c - d) / (c * c)
def rounded(d, bits=32):
    shift = bits - 1 + d.bit_length(); return Fraction(floor(Fraction(1 << shift, d) + Fraction(1, 2)), 1 << shift)
def cases():
    """(doubled area, [(dz, edge)], the measured shortfall's range) for every ramp kept."""
    out = []
    dh = importlib.import_module("depth-halves")
    for kind, rows in dh.sweep().items():
        for (w, h, z0, dz), s in rows:
            if s: out.append(("halves: " + kind, w * h, [(dz, h)], s))
    for kind, rows in pickle.load(open("build/gs-ask/depth-two-edges.pkl", "rb")).items():
        for (w, a, z0, dz1, dz2), s in rows:
            if s: out.append(("edges: " + kind, w * 128, [(dz1, 128), (-dz2, a)], s))
    return out
def split_differences(d, terms, cut):
    """Each Z difference in halves, each half times its edge through its own reciprocal, cut."""
    k = 0
    for dz, edge in terms:
        low = dz % 65536; high = dz - low
        k += cut(high * edge * rounded(d) * 16384) + cut(low * edge * tangent(d) * 16384)
    return k
def split_sum(d, terms, cut):
    """The differences times their edges summed first, and the sum split in halves."""
    n = sum(dz * edge for dz, edge in terms); low = n % 65536; high = n - low
    return cut(high * rounded(d) * 16384) + cut(low * tangent(d) * 16384)
def split_sum_at(bit):
    def model(d, terms, cut):
        n = sum(dz * edge for dz, edge in terms); low = n % (1 << bit); high = n - low
        return cut(high * rounded(d) * 16384) + cut(low * tangent(d) * 16384)
    return model
def score(model, cut, rows):
    by = {}
    for kind, d, terms, s in rows:
        exact = Fraction(sum(dz * edge for dz, edge in terms), d) * 16384
        short = (1 if exact > 0 else -1) * (trunc(exact) - model(d, terms, cut))
        r = by.setdefault(kind, [0, 0]); r[0] += s[0] <= short <= s[1]; r[1] += 1
    return by
if __name__ == "__main__":
    rows = cases()
    models = {"each difference split": split_differences, "the sum split at 16": split_sum}
    for b in (20, 22, 23, 24, 26, 28): models["the sum split at %d" % b] = split_sum_at(b)
    for name, m in models.items():
        for cname, cut in (("toward zero", trunc), ("down", floor)):
            by = score(m, cut, rows)
            print("%-24s cut %-11s: %d of %d; %s" % (name, cname, sum(v[0] for v in by.values()), sum(v[1] for v in by.values()), "  ".join("%d/%d" % tuple(v) for v in by.values())), flush=True)
    print("kinds:", list(score(split_sum, trunc, rows)))

def more_cases():
    """The ramps of several heights: 4 widths by 3 heights by 32 Z differences."""
    import random
    from depth_steps import shortfalls
    rng = random.Random("widths"); out = []
    for w in (4000, 3200, 3840, 4095):
        for h in (128, 224, 96):
            ramps = [(w, h, rng.randrange(1 << 20), rng.getrandbits(bits)) for bits in (12, 16, 20, 24, 26, 28, 30, 31) for _ in range(4)]
            out += [("heights: %d" % h, w * h, [(dz, h)], s) for (w_, h_, z0, dz), s in zip(ramps, shortfalls(ramps)) if s]
    return out
def magnitude_split(of_sum, bit=None, top=None):
    """Splits a magnitude, the sum's or each difference's, at a fixed bit or below its top
    `top` bits; the sign goes back on after the two cuts."""
    def pieces(n):
        m = abs(n); at = bit if top is None else max(0, m.bit_length() - top)
        low = m % (1 << at); return (1 if n >= 0 else -1), m - low, low
    def model(d, terms, cut):
        if of_sum:
            sign, high, low = pieces(sum(dz * edge for dz, edge in terms))
            return sign * (cut(high * rounded(d) * 16384) + cut(low * tangent(d) * 16384))
        k = 0
        for dz, edge in terms:
            sign, high, low = pieces(dz)
            k += sign * (cut(high * edge * rounded(d) * 16384) + cut(low * edge * tangent(d) * 16384))
        return k
    return model

def step_x(v, origin="lowest", cut=trunc):
    """The chain's step across, in 1/1024ths, for vertices (x, y, z) in sixteenths, as first
    fitted: differences in Z taken from the vertex with the least Z, which the probes' kinds
    couldn't tell from the third vertex; step_from() below, scored on gs-probe's kept ramps
    (depth-suite-fit.py), has the rule the renderers use. If both are under 2^16,
    one product of their combination with the edges through the tangent-line reciprocal of the
    area, cut toward zero. Otherwise the differences' upper halves combine with the edges, and
    their lower halves, and each combination goes through the 32-bit reciprocal and is cut."""
    o = min(range(3), key=lambda i: v[i][2]) if origin == "lowest" else origin
    p, q = [i for i in range(3) if i != o]
    d = (v[p][0] - v[o][0]) * (v[q][1] - v[o][1]) - (v[q][0] - v[o][0]) * (v[p][1] - v[o][1])
    s = 1 if d > 0 else -1; d = abs(d)
    dp_, dq = v[p][2] - v[o][2], v[q][2] - v[o][2]; ep, eq = v[q][1] - v[o][1], v[p][1] - v[o][1]
    if abs(dp_) < 65536 and abs(dq) < 65536:
        return s * trunc((dp_ * ep - dq * eq) * tangent(d) * 16384)
    def parts(x): m = abs(x); lo = m % 65536; sg = 1 if x >= 0 else -1; return sg * (m - lo), sg * lo
    (hp, lp), (hq, lq) = parts(dp_), parts(dq)
    c = rounded(d) * 16384
    return s * (cut((hp * ep - hq * eq) * c) + cut((lp * ep - lq * eq) * c))


ENTRIES_UNDER = [0x11312D8B, 0x401812BA, 0xD80175A1, 0x6CA50A50, 0x9B136498, 0xC410A8DB, 0x45191802, 0xE15D0FA0]
def through_tangent(n, d):
    """n times the tangent-line reciprocal of d, cut toward zero, with the table's entry for the
    centre under its reciprocal where the console said so (depth-ten-bit.py), as the emulator's
    through_reciprocal() has it."""
    c = centre_of(d); r = (2 * c - d) / (c * c)
    if c.denominator == 1 and c.numerator.bit_length() >= 10 and d & (d - 1):
        ci = c.numerator; entry = ((ci >> (ci.bit_length() - 10)) - 513) // 2
        if ENTRIES_UNDER[entry // 32] >> (entry % 32) & 1:
            places = 31 + ci.bit_length()
            r -= Fraction((1 << places) % ci, ci << places)
    return trunc(n * r)
def step_from(v, origin, cut=trunc, across=True):
    """step_x() with the origin vertex chosen by `origin`, a function of the vertices, and for
    the step down with `across` false. Differences can be negative; halves are of magnitudes."""
    o = origin(v); p, q = [i for i in range(3) if i != o]
    ax, ay = (lambda i: v[i][0] - v[o][0]), (lambda i: v[i][1] - v[o][1])
    turn = ax(p) * ay(q) - ax(q) * ay(p); s = 1 if turn > 0 else -1; d = abs(turn)
    dp_, dq = v[p][2] - v[o][2], v[q][2] - v[o][2]
    ep, eq = (ay(q), ay(p)) if across else (-ax(q), -ax(p))
    if abs(dp_) < 65536 and abs(dq) < 65536:
        return s * through_tangent((dp_ * ep - dq * eq) * 16384, d)
    def parts(x): m = abs(x); lo = m % 65536; sg = 1 if x >= 0 else -1; return sg * (m - lo), sg * lo
    (hp, lp), (hq, lq) = parts(dp_), parts(dq)
    c = rounded(d) * 16384
    return s * (cut((hp * ep - hq * eq) * c) + cut((lp * ep - lq * eq) * c))
