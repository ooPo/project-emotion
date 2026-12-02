"""The pictures behind recorded frame hashes, kept so that a change to one can be looked at.

scripts/benchmark and scripts/check-system hold frames to hashes in tests/system. A hash says a
picture changed, and nothing of how. So each run keeps every frame it hashes in build/frames,
named for its hash, and notes what each check last gave; scripts/re-record sets the picture a
recorded hash stood for beside the one a check gives now, and records the new hashes.
"""

import json
import os
import pathlib
import re
import shutil
import struct
import threading
import time
import zlib

STORE = pathlib.Path("build/frames")
_lock = threading.Lock()


def keep(picture, value):
    """Keeps a PPM under its frame's hash."""
    picture = pathlib.Path(picture)
    if value and picture.exists():
        STORE.mkdir(parents=True, exist_ok=True)
        kept = STORE / f"{value}.ppm"
        if not kept.exists():
            shutil.copy(picture, kept)


def emulator(build=None):
    """The emulator of a build tree: PS2EMU_BUILD's, or the release one."""
    return pathlib.Path("build") / (build or os.environ.get("PS2EMU_BUILD", "release")) / "src/ps2emu"


def _entries(found):
    """A check's noted results by build tree. Before 2026-12-02 a check had one, whichever
    tree ran it last."""
    return {found.get("build", "release"): found} if "value" in found else found


def note(family, name, value):
    """Notes what a check gave just now, and which build of the emulator gave it: `family` is
    "scenes" or "system". A result is kept for each build tree, so that a run from the release
    tree, as one to measure speed, leaves standing what scripts/check's own tree gave."""
    with _lock:
        STORE.mkdir(parents=True, exist_ok=True)
        path = STORE / f"latest-{family}.json"
        latest = json.loads(path.read_text()) if path.exists() else {}
        build = os.environ.get("PS2EMU_BUILD", "release")
        built = emulator(build).stat().st_mtime_ns if emulator(build).exists() else 0
        latest[name] = {**_entries(latest.get(name, {})),
                        build: {"value": value, "when": time.time(), "built": built}}
        path.write_text(json.dumps(latest, indent=1, sort_keys=True) + "\n")


def latest(family):
    """name -> (value, whether a build tree still holds the build that gave it) for every
    check of a family that has run: the newest result from a tree that hasn't been rebuilt
    since, or failing one the newest of all."""
    path = STORE / f"latest-{family}.json"
    if not path.exists():
        return {}
    found = {}
    for name, noted in json.loads(path.read_text()).items():
        results = []
        for build, entry in _entries(noted).items():
            program = emulator(build)
            current = program.exists() and program.stat().st_mtime_ns == entry.get("built")
            results.append((current, entry.get("when", 0), entry["value"]))
        current, _, value = max(results)
        found[name] = (value, current)
    return found


def read_ppm(path):
    """(width, height, RGB bytes), or None if the picture isn't kept."""
    path = pathlib.Path(path)
    if not path.exists():
        return None
    data = path.read_bytes()
    header = re.match(rb"P6\s+(\d+)\s+(\d+)\s+\d+\s", data)
    return int(header[1]), int(header[2]), data[header.end():]


def kept(value):
    return read_ppm(STORE / f"{value}.ppm")


def write_png(path, width, height, rgb):
    def chunk(kind, data):
        body = kind + data
        return struct.pack(">I", len(data)) + body + struct.pack(">I", zlib.crc32(body))

    rows = b"".join(b"\0" + rgb[y * width * 3:(y + 1) * width * 3] for y in range(height))
    pathlib.Path(path).write_bytes(
        b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)) +
        chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))


def differences(before, after):
    """How two pictures of one size differ: (pixels differing, the worst difference in a channel,
    the count of pixels by size of difference: 1, 2 to 4, 5 to 16, more), and a picture of where,
    brightened; or None if their sizes differ."""
    width, height, old = before
    if (width, height) != after[:2]:
        return None
    new = after[2]
    sizes = [0, 0, 0, 0]
    worst = 0
    where = bytearray(len(new))
    for at in range(0, len(new), 3):
        if old[at:at + 3] != new[at:at + 3]:
            channels = [abs(old[at + c] - new[at + c]) for c in range(3)]
            most = max(channels)
            worst = max(worst, most)
            sizes[0 if most <= 1 else 1 if most <= 4 else 2 if most <= 16 else 3] += 1
            for c in range(3):
                where[at + c] = min(255, 64 + channels[c] * 24)
    return sum(sizes), worst, sizes, bytes(where)


def side_by_side(path, pictures):
    """Writes pictures of one size as one PNG, left to right."""
    width, height = pictures[0][:2]
    rows = bytearray()
    for y in range(height):
        for _, _, rgb in pictures:
            rows += rgb[y * width * 3:(y + 1) * width * 3]
    write_png(path, width * len(pictures), height, bytes(rows))
