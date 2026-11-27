#!/usr/bin/env python3
"""Fits a cycle model of DMA -> VIF FIFO -> VIF -> VU memory to the vif-timing suites' answers.

Observations: for each test, each vector the program loaded, when (cycles after the MSCAL was
taken, before the VU's start latency), and whether it saw B. The model simulates the packet and
says when each of B's vectors lands; a vector is predicted B if it landed by its load.
"""

import gzip
import importlib.machinery
import importlib.util
import itertools
import os
import pathlib
import sys
from collections import deque

ROOT = pathlib.Path(__file__).resolve().parents[2]
os.environ.setdefault("PS2EMU_BUILD", "dev")
loader = importlib.machinery.SourceFileLoader("vup", str(ROOT / "scripts/vif-unpack-probe"))
spec = importlib.util.spec_from_loader("vup", loader)
m = importlib.util.module_from_spec(spec)
loader.exec_module(m)


def observations(name, make):
    tests = make()
    answers = m.parse(gzip.decompress((m.RESULTS / f"vif-{name}.out.gz").read_bytes()), len(tests))
    out = []
    for t, answer in zip(tests, answers):
        words = t.words
        # The program's loads: its pairs, from MPG's data (the first LQ is its load of vector 0).
        mpg = next(i for i, w in enumerate(words) if (w >> 24) & 0x7F == 0x4A)
        pairs = (words[mpg] >> 16) & 0xFF or 256
        code = words[mpg + 1: mpg + 1 + 2 * pairs]
        loads = [k for k in range(pairs) if code[2 * k] >> 25 == 0x00 and code[2 * k] != 0]
        mscal = max(i for i, w in enumerate(words) if (w >> 24) & 0x7F == 0x14 and i > mpg + 2 * pairs)
        start = words[mscal] & 0xFFFF
        # B: the last UNPACK V3-32 to SUMS_AT.
        b = max(i for i, w in enumerate(words) if (w >> 24) & 0x7F == 0x68 and i > mscal)
        count = (words[b] >> 16) & 0xFF
        mem = answer[-1]
        seen = []
        for v in range(count):
            word = mem[(m.RESULTS_AT + v) * 4]
            seen.append({0xA1: True, 0xA0: False}.get(word >> 24))
        load_times = [k - start for k in loads[:count]]
        out.append((t.label, t.vif0, words, mscal, b, load_times, seen))
    return out


def simulate(words, vif0, p):
    """Returns the cycle the MSCAL was taken and the cycles B's vectors (the last UNPACK) land."""
    capacity = 8 if vif0 else 16
    quadwords = [words[i:i + 4] for i in range(0, len(words), 4)]
    fifo = deque()
    sent = 0
    dma_state, dma_timer, burst = "wait", p["first"], 0
    t = 0
    pending = 0       # words still to come of the current code
    kind = None
    vector_words = 0
    lands, mscal_at = [], None
    last_unpack_index = max(i for i, w in enumerate(words) if (w >> 24) & 0x7F == 0x68)
    index = 0         # word index being processed
    in_b = False
    busy = 0
    while index < len(words) and t < 100000:
        # DMA
        if sent < len(quadwords):
            if dma_state == "idle":
                if capacity * 4 - len(fifo) >= p["threshold"] * 4:
                    dma_state, dma_timer = "wait", p["latency"]
            if dma_state == "wait":
                dma_timer -= 1
                if dma_timer <= 0:
                    dma_state, dma_timer, burst = "send", 0, 0
            if dma_state == "send":
                dma_timer -= 1
                if dma_timer <= 0:
                    if capacity * 4 - len(fifo) >= 4:
                        fifo.extend(range(sent * 4, sent * 4 + 4))
                        sent += 1
                        burst += 1
                        dma_timer = p["rate"]
                        if burst >= p["burst"] or capacity * 4 - len(fifo) < 4:
                            dma_state = "idle"
                    else:
                        dma_state = "idle"
        # VIF: a word a cycle
        if busy > 0:
            busy -= 1
        elif fifo:
            i = fifo.popleft()
            index = i + 1
            w = words[i]
            if pending == 0:
                command = (w >> 24) & 0x7F
                number = (w >> 16) & 0xFF
                if command == 0x4A:
                    pending, kind = 2 * (number or 256), "mpg"
                elif command in (0x20,):
                    pending, kind = 1, "data"
                elif command in (0x30, 0x31):
                    pending, kind = 4, "data"
                elif command == 0x68:
                    pending, kind = 3 * number, "unpack"
                    vector_words = 0
                    in_b = i == last_unpack_index
                elif command == 0x14:
                    mscal_at = t
                    busy = p["mscal"]
                elif command in (0x10, 0x11):
                    break
            else:
                pending -= 1
                if kind == "unpack":
                    vector_words += 1
                    if vector_words % 3 == 0 and in_b:
                        lands.append(t)
                if kind == "mpg":
                    busy = p["mpg"]
        t += 1
    return mscal_at, lands


def score(obs, p):
    wrong = total = 0
    for label, vif0, words, mscal, b, load_times, seen in obs:
        mscal_at, lands = simulate(words, vif0, p)
        for v, (lt, s) in enumerate(zip(load_times, seen)):
            if s is None or v >= len(lands):
                continue
            predicted = lands[v] <= mscal_at + p["start"] + lt
            total += 1
            wrong += predicted != s
    return wrong, total


def main():
    obs = (observations("vif-timing", m.vif_timing_suite) +
           observations("vif-timing-2", m.vif_timing_2_suite) +
           observations("vif-timing-3", m.vif_timing_3_suite))
    starts = range(-6, 10)
    for vif0 in (True, False):
        subset = [o for o in obs if o[1] == vif0]
        best = []
        grid = itertools.product((1, 2), (8,) if vif0 else (2, 4, 6, 8, 10, 12, 14, 16),
                                 range(26, 39, 1) if vif0 else range(10, 52, 2), (8, 16) if not vif0 else (8,),
                                 (0, 1, 2) if vif0 else (0,))
        for rate, threshold, latency, burst, mscal in grid:
            p = dict(rate=rate, threshold=threshold, latency=latency, burst=burst, mscal=mscal, mpg=0,
                     first=latency)
            sims = [simulate(o[2], vif0, p) for o in subset]
            for start in starts:
                wrong = total = 0
                for (label, _, words, mscal, b, load_times, seen), (mscal_at, lands) in zip(subset, sims):
                    for v, (lt, sn) in enumerate(zip(load_times, seen)):
                        if sn is None or v >= len(lands):
                            continue
                        total += 1
                        wrong += (lands[v] <= mscal_at + start + lt) != sn
                best.append((wrong, total, dict(p, start=start)))
        best.sort(key=lambda b: b[0])
        print("VIF0" if vif0 else "VIF1")
        for wrong, total, p in best[:10]:
            print(f"  {wrong} of {total} wrong  {p}")
        sys.stdout.flush()


if __name__ == "__main__":
    main()
