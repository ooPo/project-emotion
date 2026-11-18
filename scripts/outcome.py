"""Compares what two runs did, for holding the playable emulator to the reference by outcomes
(docs/layers.md), shared by scripts/check-system and scripts/outcomes.

A run's milestones are the lines the emulator prints with --stats as the guest reaches them: the
EE's and IOP's console lines, and the first read of each file on the disc. A recipe's steps
(src/app/input_script.h) count too, as each goes in when the game does what it waits for. Two runs agree when
they reach the same milestones in the same order, each at about the same guest time, and a picture
taken a while after one of them shows the same scene.
"""

import pathlib
import re

CYCLES_PER_SECOND = 294_912_000
# A picture whose unlikeness is above this shows another scene; see unlikeness(). The same scene
# a moment apart has scored up to 0.19 (the BIOS menu's orbiting lights), and two different
# scenes as little as 0.54.
UNLIKENESS = 0.35
LIKENESS_BLOCK = 8
# Differences up to this, in each colour of a block, are shading, not content: a pale picture
# fading in, or a texture's grain.
SHADING = 8

MILESTONE = re.compile(r"^(?:stats: )?(console|iop console|disc|step \d+) at (\d+) cycles: (.*)$",
                       re.MULTILINE)


class Disagreement(Exception):
    pass


def milestones(log):
    """A run's milestones from its log, each as (cycle, what), where what includes its kind."""
    text = pathlib.Path(log).read_text(errors="replace")
    return [(int(found[2]), f"{found[1]}: {found[3]}") for found in MILESTONE.finditer(text)]


def read_ppm(path):
    data = pathlib.Path(path).read_bytes()
    header = re.match(rb"P6\s+(\d+)\s+(\d+)\s+\d+\s", data)
    return int(header[1]), int(header[2]), data[header.end():]


def blocks_of(path):
    """A picture's average colour in each square of LIKENESS_BLOCK pixels."""
    width, height, data = read_ppm(path)
    size = LIKENESS_BLOCK
    across = width // size
    sums = [0] * (across * (height // size) * 3)
    for y in range(height // size * size):
        row = (y // size) * across
        for x in range(across * size):
            at = (y * width + x) * 3
            block = (row + x // size) * 3
            sums[block] += data[at]
            sums[block + 1] += data[at + 1]
            sums[block + 2] += data[at + 2]
    return [value / (size * size) for value in sums]


def unlikeness(path, reference_path):
    """How differently two pictures show a scene: their blurred difference, over how far each
    strays from its own background, the colour most of it has, each less SHADING. 0 is the same
    picture, and a black screen against any other scores 1. A small change in timing moves an
    animation and can show the other field, which blurring forgives."""
    def background(blocks):
        colours = [tuple(round(value) for value in blocks[i:i + 3])
                   for i in range(0, len(blocks), 3)]
        return max(set(colours), key=colours.count)

    blocks, reference = blocks_of(path), blocks_of(reference_path)
    if len(blocks) != len(reference):
        return float("inf")
    back, reference_back = background(blocks), background(reference)
    def beyond_shading(amount):
        return max(0.0, abs(amount) - SHADING)

    difference = sum(beyond_shading(a - b) for a, b in zip(blocks, reference))
    content = sum(beyond_shading(value - back[i % 3])
                  + beyond_shading(other - reference_back[i % 3])
                  for i, (value, other) in enumerate(zip(blocks, reference)))
    return difference / max(content, 1)


def compare(log, reference_log, picture, reference_picture, tolerance):
    """Raises Disagreement unless a run reached the reference's milestones in the same order, each
    within `tolerance` seconds, and its picture shows the same scene. Returns what it found."""
    for needed in (picture, reference_picture):
        if not pathlib.Path(needed).exists():
            raise Disagreement(f"no picture at the milestone in {pathlib.Path(needed).parent}")
    reached, wanted = milestones(log), milestones(reference_log)
    for i, ((_, what), (_, wanted_what)) in enumerate(zip(reached, wanted)):
        if what != wanted_what:
            raise Disagreement(f"milestone {i} is \"{what}\", where the reference's is "
                               f"\"{wanted_what}\"")
    if len(reached) != len(wanted):
        raise Disagreement(f"{len(reached)} milestones, where the reference has {len(wanted)}")
    worst, what = max(((time - wanted_time, what) for (time, what), (wanted_time, _)
                       in zip(reached, wanted)), key=lambda item: abs(item[0]), default=(0, ""))
    seconds = worst / CYCLES_PER_SECOND
    if abs(seconds) > tolerance:
        raise Disagreement(f"\"{what}\" {seconds:+.2f} s from the reference's")
    score = unlikeness(picture, reference_picture)
    if score > UNLIKENESS:
        raise Disagreement(f"its picture after the milestone scores {score:.2f} against the "
                           "reference's")
    return f"{len(reached)} milestones, at worst {seconds:+.3f} s; picture {score:.3f}"
