"""The model of model.py with what scan.py measured: a written or filled vector costs cycles
whatever its words, the words themselves cost none, and a write waits for a cycle the VU's
program isn't loading or storing. Scored on the same console answers.

    python3 experiments/2026-12-04/vif-joint/model2.py
"""
import importlib.machinery, math, pathlib, sys

sys.dont_write_bytecode = True
HERE = pathlib.Path(__file__).resolve().parent
M = importlib.machinery.SourceFileLoader("model", str(HERE / "model.py")).load_module()
vp, f2 = M.vp, M.f2

# first, rate, burst: the first burst's arrival and pace. Then the next burst's first quadword
# comes `period` after the last burst's first, and no sooner than `after_room` after the pop
# that makes room for `need`.
NEW = dict(first=32, rate=2, burst=8, period=40, need=8, after_room=34,
           code=1, nop=1, mpg=1, data=1, setup=1, write=2, fill=2, start=3.0, blocks=True, tie=True)


def accesses_of(words, mscal):
    """The cycles, from its first, on which the program an MSCAL starts loads or stores."""
    mpg = next((i for i, w in enumerate(words) if (w >> 24) & 0x7F == 0x4A), None)
    if mpg is None:
        return set()
    pairs = (words[mpg] >> 16) & 0xFF or 256
    code = words[mpg + 1: mpg + 1 + 2 * pairs]
    base = (words[mpg] & 0xFFFF)
    start = words[mscal] & 0xFFFF
    out = set()
    for k in range(pairs):
        lower, upper = code[2 * k], code[2 * k + 1]
        if lower >> 25 in (0x00, 0x01) and lower != 0 and not upper >> 31 & 1:
            out.add(base + k - start)
        if upper >> 30 & 1 and base + k >= start:  # The E bit: one more pair and it's over
            break
    return {c for c in out if c >= 0}


def simulate(words, p, capacity, last_unpack=None, blocks=True):
    n_qw = (len(words) + 3) // 4
    burst, rate = p["burst"], p["rate"]
    arrive, pop = [], []

    def arrival(q):
        while len(arrive) <= q:
            k = len(arrive)
            if k == 0:
                at = p["first"]
            elif k % burst == 0:
                at = arrive[k - burst] + p["period"]
                freed = k - (capacity - p["need"]) - 1
                if freed >= 0:
                    at = max(at, pop[freed] + p["after_room"])
            else:
                at = arrive[-1] + rate
            full = k - capacity
            if full >= 0:
                at = max(at, pop[full])
            arrive.append(at)
        return arrive[q]

    if last_unpack is None:
        last_unpack = M.last_unpack_of(words)
    t = 0.0
    pending, kind = 0, None
    vbits = bits_left = 0
    wl = cl = 1
    cycle_pos = reads_left = 0
    lands, looks, mscal_at, last_taken = [], [], None, 0
    in_last = False
    program = None  # (its first cycle's time, the cycles it loads or stores on)

    def write(t, cost):
        t += cost
        if program is not None and p["blocks"] and blocks:
            origin, busy = program
            cycle = math.ceil(t - origin) - 1
            while cycle in busy:
                cycle += 1
                t += 1
        return t

    for q in range(n_qw):
        t = max(t, arrival(q))
        pop.append(t)
        for i in range(q * 4, min(q * 4 + 4, len(words))):
            w = words[i]
            last_taken = t
            if pending == 0:
                command = (w >> 24) & 0x7F
                number = (w >> 16) & 0xFF
                t += p["nop"] if command == 0 else p["code"]
                if command == 0x4A:
                    pending, kind = 2 * (number or 256), "mpg"
                elif command == 0x20:
                    pending, kind = 1, "data"
                elif command in (0x30, 0x31):
                    pending, kind = 4, "data"
                elif command == 0x01:
                    cl, wl = w & 0xFF, w >> 8 & 0xFF
                elif command & 0x60 == 0x60:
                    vbits = M.vector_bits(command & 0xF)
                    number = number or 256
                    reads_left = number if wl <= cl else (number // wl) * cl + min(number % wl, cl)
                    kind = "unpack"
                    pending = (reads_left * vbits + 31) // 32
                    bits_left = vbits
                    in_last = i == last_unpack
                    cycle_pos = 0
                    t += p["setup"]
                elif command == 0x14:
                    mscal_at = last_taken
                    program = (last_taken + p["start"], accesses_of(words, i))
            elif kind == "unpack":
                pending -= 1
                bits = 32
                while bits and reads_left:
                    take = min(bits, bits_left)
                    bits -= take
                    bits_left -= take
                    if bits_left == 0:
                        reads_left -= 1
                        bits_left = vbits
                        t = write(t, p["write"])
                        if in_last:
                            lands.append(t)
                            looks.append("")
                        if wl > cl:
                            cycle_pos += 1
                            if cycle_pos == cl:
                                cycle_pos = 0
                                for _ in range(wl - cl):
                                    if bits == 0 and i % 4 == 3 and in_last and q + 1 < n_qw:
                                        there = arrival(q + 1)
                                        looks[-1] += "." if (there <= t if p["tie"] else there < t) else "S"
                                    t = write(t, p["fill"])
                                    if in_last:
                                        lands.append(t)
                if reads_left == 0:
                    pending, kind = 0, None
            else:
                pending -= 1
                t += p["mpg"] if kind == "mpg" else p["data"]
    return mscal_at, lands, last_taken, looks


def score_loads(data, p, vif0, detail=False):
    capacity = 8 if vif0 else 16
    wrong = total = 0
    rows = []
    for o in data.loads:
        label, is0, words, mscal, b, load_times, seen = o
        if is0 != vif0:
            continue
        mscal_at, lands, _, _ = simulate(words, p, capacity, b)
        origin = mscal_at + p["start"]
        row = ""
        for v, (lt, sn) in enumerate(zip(load_times, seen)):
            if sn is None or v >= len(lands):
                row += " "
                continue
            mine = lands[v] <= origin + lt
            total += 1
            wrong += mine != sn
            row += ("#" if sn else ".") if mine == sn else ("+" if mine else "-")
        rows.append((label, row))
    return (wrong, total, rows) if detail else (wrong, total)


def score_pace(data, p, detail=False):
    wrong = total = 0
    rows = []
    for label, words, marks in data.pace:
        _, _, _, looks = simulate(words, p, 16)
        row = []
        for read, mark in marks.items():
            got = looks[read] if read < len(looks) else ""
            mine = "?" if not got else "S" if set(got) == {"S"} else "." if set(got) == {"."} else "m"
            total += 1
            wrong += mine != mark
            row.append(mine if mine == mark else mine.lower() if mine != "." else ",")
        rows.append((label, "".join(row)))
    return (wrong, total, rows) if detail else (wrong, total)


def score_vpu(data, p, detail=False):
    ends = {name: simulate(f2.VPU_TESTS[name], p, 8)[2] for name in data.vpu}
    best = None
    for offset in range(0, 400):
        miss = 0
        for name, (low, high) in data.vpu.items():
            at = ends[name] + offset
            miss += 0 if low <= at <= high else min(abs(at - low), abs(at - high))
        if best is None or miss < best[0]:
            best = (miss, offset)
    return (*best, ends) if detail else best


def report(data, name, p):
    l0 = score_loads(data, dict(p, period=p.get("period0", p["period"])), True)
    l1 = score_loads(data, p, False)
    pc = score_pace(data, p)
    v = score_vpu(data, dict(p, period=p.get("period0", p["period"])))
    print(f"{name:34} VIF0 loads {l0[0]:4}/{l0[1]}  VIF1 loads {l1[0]:4}/{l1[1]}"
          f"  pace {pc[0]:3}/{pc[1]}  vpu-stat {v[0]:4} out (offset {v[1]})")
    sys.stdout.flush()


if __name__ == "__main__":
    import itertools, time
    data = M.Data()
    began = time.time()
    report(data, "new", NEW)
    print(f"({time.time() - began:.1f} s a report)")
    report(data, "new, nothing blocks", dict(NEW, blocks=False))
    if "--grid" in sys.argv:
        for period, after, start in itertools.product((36, 38, 40, 42), (26, 28, 30, 32, 34, 36), (3.0, 4.0)):
            report(data, f"period {period} after {after} start {start}",
                   dict(NEW, period=period, after_room=after, start=start))
