"""Asks a PS2 whether depth's 32-bit reciprocal of an area is the one just under 1/d or the one
just over, for any areas: each as six ramps (experiments/models/depth_steps.py) `w` sixteenths
wide and `h` tall, d = w * h, with Z differences that are multiples of 2^16 so that only their
upper halves are at work. Answers are kept in build/gs-ask/depth-areas.pkl as {(w, h): over},
None where the ramps don't agree on one of the two. measure(pairs) -> {(w, h): over}.
usage: areas.py random <count> <seed> | areas.py within <least d> <most d> <count> <seed> |
       areas.py scales <count> <seed>   (each area at once, twice and four times its height)"""
import sys, random, pickle, pathlib
sys.path.insert(0, "experiments/models")
from depth_steps import *
KEPT = pathlib.Path("build/gs-ask/depth-areas.pkl")
PER = 6
def kept(): return pickle.load(open(KEPT, "rb")) if KEPT.exists() else {}
def measure(pairs):
    known = kept()
    todo = [p for p in dict.fromkeys(pairs) if p not in known]
    rng = random.Random("areas"); ramps = []
    for w, h in todo:
        ramps += [(w, h, rng.randrange(1 << 12), rng.randrange(1 << 14, 1 << 15) << 16) for _ in range(PER)]
    for at in range(0, len(todo), 21 * 6):  # Six frames a run, 21 areas a frame: kept as it goes
        some = todo[at:at + 21 * 6]; res = shortfalls(ramps[at * PER:(at + len(some)) * PER], tries=range(-12, 13))
        for i, (w, h) in enumerate(some):
            d = w * h; shift = 31 + d.bit_length(); under = (1 << shift) // d
            fits = [True, True]
            for (w_, h_, z0, dz), s in zip(ramps[(at + i) * PER:(at + i + 1) * PER], res[i * PER:(i + 1) * PER]):
                K = Fraction(16384 * dz, w)
                for j in (0, 1):  # The step the reciprocal under + j gives: K * R * d / 2^shift, cut
                    short = floor(K) - floor(K * (under + j) * d / (1 << shift))
                    fits[j] = fits[j] and s is not None and s[0] <= short <= s[1]
            known[(w, h)] = None if fits[0] == fits[1] else fits[1]
        pickle.dump(known, open(KEPT, "wb"))
    return {p: known[p] for p in pairs}
if __name__ == "__main__":
    if sys.argv[1] == "random":
        rng = random.Random(sys.argv[3])
        pairs = [(rng.randrange(2048, 4096), rng.randrange(16, 4096)) for _ in range(int(sys.argv[2]))]
    elif sys.argv[1] == "within":
        low, high = int(sys.argv[2], 0), int(sys.argv[3], 0); rng = random.Random(sys.argv[5]); pairs = []
        while len(pairs) < int(sys.argv[4]):
            w = rng.randrange(2048, 4096); h = rng.randrange(low, high) // w
            if low <= w * h < high and 16 <= h < 4096: pairs.append((w, h))
    else:
        rng = random.Random(sys.argv[3]); pairs = []
        for _ in range(int(sys.argv[2])):
            w = rng.randrange(2048, 4096); h = rng.randrange(32, 1024)
            pairs += [(w, h), (w, 2 * h), (w, 4 * h)]
    got = measure(pairs)
    print(len(got), "areas:", sum(1 for v in got.values() if v), "over,", sum(1 for v in got.values() if v is False), "under,", sum(1 for v in got.values() if v is None), "unsettled")
