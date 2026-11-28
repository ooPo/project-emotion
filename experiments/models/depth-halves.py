"""Whether depth's step is worked out from the Z difference in parts: ramps of one shape
(250 pixels wide, 8 tall) whose dz is under 2^16, a multiple of 2^16, or anything, and how far
each step falls short of the exact gradient cut to 10 bits."""
import sys, random, collections, pickle
sys.path.insert(0, "experiments/models")
from depth_steps import *
def sweep(w=4000, h=128):
    rng = random.Random("halves %d %d" % (w, h))
    kinds = {"under 2^16": [rng.getrandbits(rng.randrange(6, 17)) | 1 for _ in range(256)],
             "multiples of 2^16": [rng.getrandbits(rng.randrange(1, 13)) + 1 << 16 for _ in range(128)],
             "17 to 26 bits": [rng.getrandbits(rng.randrange(17, 27)) | 1 << 16 for _ in range(256)]}
    out = {}
    for kind, dzs in kinds.items():
        ramps = [(w, h, rng.randrange(1 << 16), dz) for dz in dzs]
        out[kind] = list(zip(ramps, shortfalls(ramps)))
    return out
if __name__ == "__main__":
    w, h = (int(a) for a in sys.argv[1:3]) if len(sys.argv) > 2 else (4000, 128)
    for kind, rows in sweep(w, h).items():
        print(kind, collections.Counter(s if s is None or s[0] != s[1] else s[0] for r, s in rows).most_common(6))
        if kind == "under 2^16":
            by = collections.defaultdict(collections.Counter)
            for r, s in rows:
                if s and s[0] == s[1]: by[r[3].bit_length()][s[0]] += 1
            print("   by dz's bits:", {b: dict(c) for b, c in sorted(by.items())})
