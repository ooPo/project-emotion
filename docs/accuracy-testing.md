# Accuracy testing

How the emulator is held to a real PlayStation 2: how we find what to measure, how the console's
answers are taken and kept, and how the emulator is compared with them. Where things stand is in
[accuracy-status.md](accuracy-status.md), which `scripts/accuracy-status` writes. The probes
themselves, their programs and file formats, are described in
[tests/hardware/README.md](../tests/hardware/README.md), and the other kinds of test in
[testing.md](testing.md).

## The loop

```
  1. census            2. probe                 3. model                4. compare
  games run, and       a suite made to          the answers fitted      every saved suite
  what hardware they   exercise it, run on      to a rule, which goes   replayed through the
  use is counted  -->  the PS2, the answers --> into the renderers  --> emulator, value by
  against what's       kept in git              and the docs            value, no console
  been probed                                                           needed
        ^                                                                     |
        +---------------- what's still unprobed, or still differs ------------+
```

### 1. Census: what do games use?

`scripts/usage games` runs each game through its scripted checkpoints with the emulator's
`--usage` switch on. That records which features each stretch of play uses: GS drawing modes,
texture formats, blend settings, DMA tags, VIF codes, IPU commands, SPU2 settings, CDVD and SIO2
commands, and the combinations they come in. It records features, not pixels or data.

`scripts/usage probes` takes the same census of every probe already run on the console, and
`scripts/usage report` lists what games use that no probe has: for example, "Katamari Damacy
starts VU0 with VIF0's MSCAL, and nothing checked on hardware does." That is the to-do list. The census takes about 25
minutes, so it's run at the end of a batch of changes rather than after each one.

### 2. Probe: what does the hardware actually do?

For each gap, or for a question about a rule (how antialiasing works out its coverage, where a
level of detail changes), a suite is written in one of the probe scripts (`scripts/gs-probe`,
`scripts/vif-unpack-probe`, `scripts/ipu-probe` and so on). A suite is a synthetic test, built
deterministically from a seed: random or carefully designed primitives, packets or commands, laid
out so the answer is easy to read back. Each primitive gets a 32x32 cell of its own, ramps and
sweeps change one thing at a time, and textures say in their texels which level and texel a pixel
read.

The script sends the suite to a networked PS2 running a small probe program, reads back what the
hardware did (VRAM, registers, memory), and saves the input and the answer in
`tests/hardware/results/`: `<suite>.cmd.gz` or `.in.gz`, and `<suite>.out.gz`. Those answers are
the reference. They never change unless a suite is run on the console again.

### 3. Model: work out the rule

The console's answers are rarely just "pass" or "fail"; they're data to fit a rule to. The
analysis scripts (`scripts/gs-interpolation`, `scripts/gs-depth`) score candidate rules against
every suite's answers, so a guess is held to all of them at once. That's how, for example, AA1's
coverage turned out to be a distance across the edge's minor axis rather than an area, and the
level of detail to be chosen once per block of 4 pixels by 2. The rule then goes into both renderers and is
written up in the hardware docs ([gs-hardware.md](hardware/gs-hardware.md) and the others), with
what measured it and what it doesn't explain yet. Findings that surprised us go in
[discoveries.md](discoveries.md).

### 4. Compare: hold the emulator to the console, offline

Every probe script takes `--offline`, which replays each saved suite through the emulator and
compares with the saved answer, value by value, with no console needed. The GS suites run through
`gs-replay` and VU1's through `vu-replay`, which drive just that unit; the GIF, IPU, VIF and IOP
suites run the probe program itself in the whole emulator, after its BIOS. This is how a change is
measured: `antialiased` went from 6,344 pixels differing to 383 when AA1 was modelled.

`scripts/accuracy-status` runs every probe offline through the emulator's reference
implementation (the EE and VUs interpreted, the GS drawing on the CPU) and writes
[accuracy-status.md](accuracy-status.md), from the line of JSON each script's `--report <file>`
adds per suite (how many values matched, of how many, in what unit). The page describes the
reference alone, `--reference` ([layers.md](layers.md)), which the probes run by default: one
domain, interpreted, with the EE's measured timing, exact floats and the CPU's drawing.
`--only <family> --diff` writes nothing and prints the suites that aren't as on the committed
page: what a change moved, in either direction, a second after a build for the VUs' suites.
`--fast-paths` runs every suite again in the playable emulator, through the JIT and the Vulkan
renderer; the page then says when that was checked. A suite of work must give the reference's
result, and one that doesn't is a fault in a fast path. The playable emulator keeps its own time,
so the suites that measure time (`ee-timing`, `sif-latency`, `vif-timing` and its three
sequels, `vpu-stat` and two more) are held instead to the counts recorded for them in the script, which a
change that moves them must change too. `scripts/check --full` runs it, as `probes`. Day to day
the unit tests and `check-system`'s `=interp` checks hold the JIT's work to the interpreter's
exactly. The EE's timing is held to the console by `scripts/ee-timing`, and the IOP's by
`scripts/iop-timing`.

## Alongside the loop

**Whole-frame recordings.** `ps2emu --record-gs` records every GS register write a real program
makes; `scripts/gs-frame` plays the recording on the console and in `gs-replay`, after clearing
all of VRAM, and compares all of VRAM. This is closer to real use than a synthetic suite: the
PS2SDK cube caught the rule that AA1's fringe is tested against Z but doesn't write it, which the
`antialiased` suite, drawing no Z, couldn't. Only free programs' recordings are kept, since a
game's recording holds its VRAM.

**Regression checks.** Unit tests, `scripts/check-system` (the BIOS menu, disc boots, saved
states) and `scripts/benchmark` (scenes deep in games) each keep frame hashes. These are not
hardware truth: they say only that something changed. When a hash changes on purpose, the frame
is checked by eye and the new hash recorded with the change.

## What the numbers mean, and don't

- A suite measures a feature alone, or in the combinations the census found games using, not a
  game's exact state. A game can still differ in ways no suite has shown.
- Many suites still differ in known ways, written up as open in the hardware docs: the depth
  reciprocal, AA1's corners, levels of detail on steep triangles. "Matches the console" is a
  count, not a yes or no, and the status page gives it in each suite's own unit: pixels, Z
  values, commands, tests.
- The census sees only what the emulator runs. A path no game reaches in our recipes, or a
  feature the emulator handles badly enough that a game avoids it, won't show up.
- A few probes (`scripts/ee-probe`, `gif-probe`, `vif-probe`) print what they find and keep no
  answers, so they're compared by hand.

## Sharing the results

The console's answers are meant to be useful to other emulator developers too, not just to this
project. Several things already make that possible:

- **Free to share.** Every suite is made only from data its script generates, from a fixed seed,
  so the inputs and answers hold nothing from a game or a BIOS. Recordings of games are never
  kept.
- **Reproducible.** The same script always builds the same bytes, and `--offline` checks that a
  suite hasn't changed since its answer was saved.
- **Documented.** Each format is described in [tests/hardware/README.md](../tests/hardware/README.md)
  and at the top of each probe program's source, and the rules the answers show are written up in
  the hardware docs.

Still to decide before offering them as a data set: a licence for the results and the probe
programs; a description that stands apart from this emulator (what each suite draws, in terms of
GS registers rather than our scripts); and, for each family, a small reference reader that turns
a suite's files into its tests and the console's answers, so another project can replay them
through its own GS or VU without our tools.
