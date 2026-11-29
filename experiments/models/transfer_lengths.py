#!/usr/bin/env python3
"""How much a frame's transfer to VIF1 varies from the frame before's, from the probe's lines
(experiments/2026-11-28/transfer-times-probe.diff) in a run's log.

usage: transfer_lengths.py <run.log>

For each transfer on channel 1: its length, how long after its end the GS's FINISH came, and,
where VIF1 interrupts within it (Gran Turismo 4), each interrupt's time after the start. Then
how far each is from the same thing a frame before, which is what a guess made from the last
frame would be wrong by. In EE cycles; a field is 4,915,200.
"""
import statistics
import sys

FIELD = 294912000 / 60


def summary(name, values):
    if not values:
        return
    values = sorted(abs(v) for v in values)
    at = lambda q: values[min(len(values) - 1, int(q * len(values)))]
    print(f"  {name:44} median {at(0.5):>9,.0f}  90% {at(0.9):>9,.0f}  99% {at(0.99):>9,.0f}"
          f"  worst {values[-1]:>10,.0f}")


def main():
    events = []
    for line in open(sys.argv[1], errors="replace"):
        if line.startswith("probe: "):
            _, what, time = line.split()
            events.append((int(time), what))
    events.sort()

    frames = []  # (start, end, [interrupt offsets], finish offset)
    current = None
    for time, what in events:
        if what == "start1":
            current = {"start": time, "end": None, "marks": [], "finish": None}
            frames.append(current)
        elif current is None:
            continue
        elif what == "finish1":
            current["end"] = time
        elif what == "vif1" and current["end"] is None:
            current["marks"].append(time - current["start"])
        elif what == "gs" and current["finish"] is None:
            current["finish"] = time - current["start"]
    frames = [f for f in frames if f["end"] is not None][1:]

    lengths = [f["end"] - f["start"] for f in frames]
    periods = [b["start"] - a["start"] for a, b in zip(frames, frames[1:])]
    print(f"{len(frames)} transfers")
    print(f"  length: mean {statistics.mean(lengths):,.0f} cycles "
          f"({statistics.mean(lengths) / FIELD:.2f} fields), from {min(lengths):,} to {max(lengths):,}")
    print(f"  from one start to the next: mean {statistics.mean(periods):,.0f} "
          f"({statistics.mean(periods) / FIELD:.2f} fields)")
    summary("a length against the one before", [b - a for a, b in zip(lengths, lengths[1:])])
    relative = [abs(b - a) / a for a, b in zip(lengths, lengths[1:])]
    relative.sort()
    print(f"  as a part of the length: median {relative[len(relative) // 2]:.2%}, "
          f"90% {relative[int(0.9 * len(relative))]:.2%}, worst {relative[-1]:.1%}")

    finishes = [f["finish"] for f in frames if f["finish"] is not None]
    if len(finishes) > len(frames) // 2:
        after = [f["finish"] - (f["end"] - f["start"]) for f in frames if f["finish"] is not None]
        print(f"  FINISH after the transfer's end: mean {statistics.mean(after):,.0f}, "
              f"from {min(after):,} to {max(after):,}")
        summary("FINISH's time against the one before",
                [b - a for a, b in zip(finishes, finishes[1:])])

    counts = [len(f["marks"]) for f in frames]
    if max(counts) > 0:
        same = sum(1 for a, b in zip(counts, counts[1:]) if a == b)
        print(f"  VIF1's interrupts in a transfer: from {min(counts)} to {max(counts)}; "
              f"{same} of {len(counts) - 1} frames have as many as the one before")
        errors = [y - x for a, b in zip(frames, frames[1:]) if len(a["marks"]) == len(b["marks"])
                  for x, y in zip(a["marks"], b["marks"])]
        summary("an interrupt's time against the one before", errors)
        gaps = [y - x for a, b in zip(frames, frames[1:]) if len(a["marks"]) == len(b["marks"])
                for x, y in zip([m2 - m1 for m1, m2 in zip([0] + a["marks"], a["marks"])],
                                [m2 - m1 for m1, m2 in zip([0] + b["marks"], b["marks"])])]
        summary("the gap before it against the one before", gaps)


main()
