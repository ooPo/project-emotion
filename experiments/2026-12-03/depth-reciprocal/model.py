"""Depth's 32-bit reciprocal as the emulator works it out, in whole numbers, from the table
table.py reads off the console (build/gs-ask/depth-buckets.csv, kept as
docs/hardware/tables/gs-depth-reciprocal.csv) and the setup table's entries at the centres:
reciprocal(d) -> the reciprocal with 32 significant bits. Run, it scores itself against every
area asked (areas.py) and against plain rounding.
usage: model.py"""
import csv, pickle, pathlib
ROOT = pathlib.Path("docs/hardware/tables")
def rows(name): return list(csv.DictReader(l for l in open(name) if not l.startswith("#")))
kept = ROOT / "gs-depth-reciprocal.csv"
BUCKETS = {int(r["bucket"]): (int(r["up"]), round(float(r["t"]) * 1000)) for r in rows(kept if kept.exists() else "build/gs-ask/depth-buckets.csv")}
UNDER = {int(r["centre_top_10_bits"]): int(r["under"]) for r in rows(ROOT / "gs-setup-reciprocal.csv")}
def reciprocal(d):
    n = d.bit_length(); shift = 31 + n
    under, left = divmod(1 << shift, d)
    if left == 0: return under
    wide = d << max(0, 10 - n); bits = max(n, 10) - 9  # The bits below the bucket's nine
    top = wide >> bits; low = wide & ((1 << bits) - 1)
    if low == 1 << (bits - 1): return under + (0 if UNDER[2 * top + 1] else 1)
    up, t = BUCKETS[top]; c = 2 * top + 1
    place = ((low << 32) >> bits) - (1 << 31)             # From the centre, in 2^-32 of a bucket
    slope = (up << 32) - (((1 << 74) // (c * c)) & 0xFFFFFFFF)  # The whole slope less the true one
    fourth = (((place * place) >> 32) ** 2) >> 32
    threshold = (t << 32) // 1000 + ((slope * place) >> 32) + (fourth << 45) // c ** 5
    return under + (((left << 32) // d) >= threshold)
if __name__ == "__main__":
    asked = pickle.load(open("build/gs-ask/depth-areas.pkl", "rb"))
    areas = {w * h: over for (w, h), over in asked.items() if over is not None}
    def want(d, over): return (1 << (31 + d.bit_length())) // d + over
    print(len(areas), "areas: the model gets", sum(reciprocal(d) == want(d, o) for d, o in areas.items()),
          "and rounding", sum(((1 << (31 + d.bit_length())) + d // 2) // d == want(d, o) for d, o in areas.items()))
