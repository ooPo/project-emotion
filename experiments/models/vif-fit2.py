#!/usr/bin/env python3
"""Fits one cycle model of DMA -> VIF FIFO -> VIF -> VU memory to two kinds of answers from a PS2:
the vif-timing suites' loads (when an UNPACK's vectors land against a program's loads) and
vpu-stat-probe's transfers (when VIF0 goes idle after UNPACKs of each format and length, and NOPs).

The DMA asks for a burst of `burst` quadwords when the FIFO has room for `threshold`, the first
arriving `latency` cycles after (`first` for the transfer's first burst), the rest `rate` apart.
The VIF takes a word a cycle, and writes a vector to VU memory no sooner than `vector` cycles after
the last. VIF0's FIFO holds `capacity` quadwords.
"""

import gzip
import importlib.machinery
import itertools
import pathlib
import sys
from collections import deque

ROOT = pathlib.Path(__file__).resolve().parents[2]
fit1 = importlib.machinery.SourceFileLoader("fit1", str(ROOT / "experiments/models/vif-fit.py")).load_module()

# Words a vector takes, by UNPACK's low four bits (vn << 2 | vl); 0 for formats not used here.
VECTOR_WORDS = {0xC: 4, 0x8: 3, 0x4: 2, 0x0: 1, 0xD: 2, 0xE: 1}


def simulate(words, p, capacity, stop_at_mscal=False):
    """Cycles from the channel's start: when the MSCAL was taken, when each vector of the last
    UNPACK landed, and when the VIF took its last word."""
    quadwords = [words[i:i + 4] for i in range(0, len(words), 4)]
    fifo = deque()
    sent = 0
    state, timer, burst = "wait", p["first"], 0
    t = 0
    pending = 0
    kind = None
    vector_left = 0
    per_vector = 0
    next_write = 0
    lands, mscal_at, last_taken = [], None, 0
    last_unpack = max((i for i, w in enumerate(words) if (w >> 24) & 0x60 == 0x60), default=-1)
    in_last = False
    busy = 0
    while (sent < len(quadwords) or fifo or busy) and t < 200000:
        if sent < len(quadwords):
            if state == "idle" and capacity * 4 - len(fifo) >= p["threshold"] * 4:
                state, timer = "wait", p["latency"]
            if state == "wait":
                timer -= 1
                if timer <= 0:
                    state, timer, burst = "send", 0, 0
            if state == "send":
                timer -= 1
                if timer <= 0:
                    if capacity * 4 - len(fifo) >= 4:
                        fifo.extend(range(sent * 4, sent * 4 + 4))
                        sent += 1
                        burst += 1
                        timer = p["rate"]
                        if burst >= p["burst"] or capacity * 4 - len(fifo) < 4:
                            state = "idle"
                    else:
                        state = "idle"
        if busy > 0:
            busy -= 1
        elif fifo and not (kind == "unpack" and vector_left == per_vector and t < next_write):
            i = fifo.popleft()
            last_taken = t
            w = words[i]
            if pending == 0:
                command = (w >> 24) & 0x7F
                number = (w >> 16) & 0xFF
                if command == 0x4A:
                    pending, kind = 2 * (number or 256), "mpg"
                elif command == 0x20:
                    pending, kind = 1, "data"
                elif command in (0x30, 0x31):
                    pending, kind = 4, "data"
                elif command & 0x60 == 0x60:
                    per_vector = VECTOR_WORDS[command & 0xF]
                    total = per_vector * (number or 256)
                    pending, kind = (total + 3) // 4 * 4 if False else total, "unpack"
                    vector_left = per_vector
                    in_last = i == last_unpack
                    busy = p.get("setup", 0)
                elif command == 0x14:
                    mscal_at = t
                    busy = p.get("mscal", 0)
                    if stop_at_mscal:
                        pass
            else:
                pending -= 1
                if kind == "unpack":
                    vector_left -= 1
                    if vector_left == 0:
                        next_write = max(t, next_write) + p["vector"]
                        if in_last:
                            lands.append(t)
                        vector_left = per_vector
                if kind == "mpg":
                    busy = p.get("mpg", 0)
        t += 1
    return mscal_at, lands, last_taken


# vpu-stat-probe's transfers: the packet, rebuilt as the probe makes it.
def packet(fmt, vectors, call=False):
    data_bytes = vectors * {0xC: 16, 0x8: 12, 0x4: 8, 0x0: 4, 0xD: 8, 0xE: 4}[fmt]
    data = (data_bytes + 15) // 16
    words = [0, 0, 0x01000101, (0x60 | fmt) << 24 | (vectors & 0xFF) << 16]
    words += [0x3F800000 + i for i in range(data * 4)]
    words += [0x14000000 if call else 0, 0, 0, 0]
    return words


VPU_TESTS = {"unpack": packet(0xC, 256), "v4-32-64": packet(0xC, 64), "v3-32-64": packet(0x8, 64),
             "v2-32-64": packet(0x4, 64), "s-32-64": packet(0x0, 64), "v4-16-64": packet(0xD, 64),
             "v4-8-64": packet(0xE, 64), "v4-32-16": packet(0xC, 16), "v4-32-128": packet(0xC, 128),
             "nops-16": [0] * 64}


def vpu_observations():
    """When each test's VIF0 was first seen idle, polling VIF0's side only, with the reading before
    it: the VIF went idle between the two."""
    text = gzip.decompress((ROOT / "tests/hardware/results/vpu-stat.out.gz").read_bytes()).decode()
    readings = {}
    for line in text.splitlines():
        if "vpu_stat: " not in line:
            continue
        w = line.split("vpu_stat: ", 1)[1].split()
        if len(w) == 5 and w[1].isdigit():
            readings.setdefault(w[0], []).append((int(w[1]), int(w[3], 16)))
    out = {}
    for name in VPU_TESTS:
        r = readings[name + "-vif"]
        for k, (t, stat) in enumerate(r):
            if stat & 0x1F000003 == 0:
                # The loop samples every 34 to 48 cycles, so the VIF went idle within 50 before.
                out[name] = (max(r[k - 1][0] if k else 0, t - 50), t)
                break
    return out


def vpu_score(p, obs, capacity):
    """How far each test's predicted end falls outside the window the PS2 shows, summed."""
    miss = 0
    worst = []
    for name, (low, high) in obs.items():
        _, _, end = simulate(VPU_TESTS[name], p, capacity)
        at = end + p["offset"]
        off = 0 if low <= at <= high else min(abs(at - low), abs(at - high))
        miss += off
        worst.append((name, at, low, high))
    return miss, worst


def main():
    obs = vpu_observations()
    for name, window in obs.items():
        print(f"{name:10} idle between {window}")
    results = []
    grid = itertools.product((1,), (4, 8), (4, 8), range(2, 14, 2), (2, 3, 4), (8,),
                             range(0, 64, 4), range(0, 64, 8))
    for rate, threshold, burst, latency, vector, capacity, first, setup in grid:
        if threshold > capacity or burst > capacity:
            continue
        p = dict(rate=rate, threshold=threshold, burst=burst, latency=latency, vector=vector,
                 first=first, offset=64, setup=setup)
        miss, _ = vpu_score(p, obs, capacity)
        results.append((miss, capacity, p))
    results.sort(key=lambda r: r[0])
    for miss, capacity, p in results[:15]:
        print(miss, capacity, p)
    sys.stdout.flush()


if __name__ == "__main__":
    main()
