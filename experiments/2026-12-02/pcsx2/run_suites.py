#!/usr/bin/env python3
"""Runs this project's console probes in PCSX2, and scores it against the console's kept answers.

usage: run_suites.py <gs|vu|ipu> <software|vulkan|vulkan-max> [--only <suite>]

Each probe script (scripts/gs-probe, vu-probe, ipu-probe) compares the console's kept answers
with a replay in this emulator. Here the replay is PCSX2 instead: the same probe program the
console ran, started with -elf on a virtual display, its host: files served from a folder by
PCSX2's own host filesystem. The script's own comparison and report are used unchanged, so a
suite's score here means what it means in docs/accuracy-status.md.

PCSX2 is the AppImage unpacked in build/yardstick (experiments/2026-12-01/yardstick), started
once for each suite and stopped when the answer file has its full length. Results go to
build/yardstick/suites/<family>-<renderer>.jsonl, a line a suite.
"""

import gzip
import hashlib
import importlib.machinery
import importlib.util
import os
import pathlib
import re
import subprocess
import sys
import threading
import time

ROOT = pathlib.Path(__file__).resolve().parents[3]
YARD = ROOT / "build/yardstick"
RESULTS = ROOT / "tests/hardware/results"
FAMILIES = {
    "gs": ("gs-probe", "build/probe/gs_probe.elf", "probe.cmd"),
    "vu": ("vu-probe", "build/vuprobe/vu_probe.elf", "probe.cmd"),
    "ipu": ("ipu-probe", "build/ipuprobe/ipu_probe.elf", "probe.in"),
}
RENDERERS = {"software": 13, "vulkan": 14, "vulkan-max": 14}
# What "vulkan-max" sets beside the renderer: blending at its most accurate, where the default
# is "basic".
EXTRA = {"vulkan-max": [("accurate_blending_unit", "5")]}


def expected_lengths():
    """The length of the console's answer for each kept set of commands, by the commands' hash."""
    lengths = {}
    for commands in list(RESULTS.glob("*.cmd.gz")) + list(RESULTS.glob("*.in.gz")):
        answer = commands.with_name(re.sub(r"\.(cmd|in)\.gz$", ".out.gz", commands.name))
        if answer.exists():
            key = hashlib.sha1(gzip.decompress(commands.read_bytes())).hexdigest()
            lengths[key] = len(gzip.decompress(answer.read_bytes()))
    return lengths


def settings(renderer):
    text = (YARD / "base.ini").read_text()
    for key, value in [("HostFs", "true"), ("Renderer", str(RENDERERS[renderer])),
                       *EXTRA.get(renderer, [])]:
        text, count = re.subn(rf"(?m)^{key} = .*$", f"{key} = {value}", text, count=1)
        assert count == 1, key
    (YARD / "config/PCSX2/inis/PCSX2.ini").write_text(text)


def run(folder, elf, commands_name, commands, expected, timeout=90):
    """PCSX2's probe.out for the commands, or what there is of it when the time runs out."""
    assert subprocess.run(["pgrep", "-x", "AppRun"], capture_output=True).returncode != 0, \
        "PCSX2 is already running"
    folder.mkdir(parents=True, exist_ok=True)
    (folder / elf.name).write_bytes(elf.read_bytes())
    (folder / commands_name).write_bytes(commands)
    out = folder / "probe.out"
    out.unlink(missing_ok=True)
    env = dict(os.environ, DISPLAY=":99", XDG_CONFIG_HOME=str(YARD / "config"))
    process = subprocess.Popen([YARD / "squashfs-root/AppRun", "-batch", "-elf", folder / elf.name],
                               env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                               start_new_session=True)
    started = time.time()
    last, since = -1, started
    while time.time() - started < timeout:
        time.sleep(0.2)
        size = out.stat().st_size if out.exists() else -1
        if size != last:
            last, since = size, time.time()
        # Done when it's as long as the console's and has stopped growing; without a length to
        # go by, when it has stood still for three seconds.
        if size >= 0 and (size >= expected if expected else False) and time.time() - since > 0.4:
            break
        if size > 0 and not expected and time.time() - since > 3:
            break
    process.terminate()
    try:
        process.wait(5)
    except subprocess.TimeoutExpired:
        process.kill()
        process.wait()
    time.sleep(0.3)
    return out.read_bytes() if out.exists() else b""


def main():
    family, renderer = sys.argv[1], sys.argv[2]
    script, elf, commands_name = FAMILIES[family]
    loader = importlib.machinery.SourceFileLoader(family, str(ROOT / "scripts" / script))
    module = importlib.util.module_from_spec(importlib.util.spec_from_loader(family, loader))
    loader.exec_module(module)

    settings(renderer)
    lengths = expected_lengths()
    folder = YARD / "suites" / f"{family}-{renderer}"
    report = YARD / "suites" / f"{family}-{renderer}.jsonl"
    report.parent.mkdir(parents=True, exist_ok=True)
    report.unlink(missing_ok=True)
    took = []

    one_at_a_time = threading.Lock()  # A script may replay several suites at once

    def in_pcsx2(commands, *rest, **named):
        started = time.time()
        expected = lengths.get(hashlib.sha1(commands).hexdigest())
        with one_at_a_time:
            answer = run(folder, ROOT / elf, commands_name, commands, expected)
        took.append(time.time() - started)
        # A short answer is padded, so the script's comparison counts what's missing as wrong
        # and doesn't stop.
        if expected and len(answer) < expected:
            print(f"   (PCSX2 gave {len(answer)} of {expected} bytes)", flush=True)
            answer += b"\0" * (expected - len(answer))
        return answer

    module.run_in_emulator = in_pcsx2
    if hasattr(module, "WORK"):
        module.WORK = folder / "work"
        module.WORK.mkdir(parents=True, exist_ok=True)
    sys.argv = [script, "--offline", "--report", str(report), *sys.argv[3:]]
    if family == "gs":
        sys.argv += ["--jobs", "1"]
    try:
        code = module.main()
    except SystemExit as stop:
        code = stop.code
    print(f"{len(took)} suites, {sum(took):.0f} s in PCSX2", flush=True)
    return code


if __name__ == "__main__":
    sys.exit(main())
