# Testing and tooling

How the emulator is held to its references, and the tools for finding out why it isn't. Every
run is exactly repeatable, so most checks below compare exact results, and a difference always
means something. The exception is the playable emulator against the reference
([layers.md](layers.md)): they take different paths in time, so they're held to the same
outcomes within a tolerance.

## What holds what

| Reference | Held against it | By |
|---|---|---|
| The interpreter | The EE's and the VUs' JITs, the EE's charging one cycle an instruction (`--unit-costs`) | Unit tests of random programs; `=interp` checks in `check-system` |
| The CPU's drawing | The GPU's drawing | `[vulkan]` unit tests; `check-system --software-gs`; `benchmark --software-gs` |
| One thread | Any number of threads | `=1` checks in `check-system`; `benchmark --layout both` |
| Steps of the clock's choosing | Steps cut short at random (`--cut-steps`) | `=cut` checks in `check-system`; `benchmark --layout cut` |
| An unbroken run | A run resumed from a saved state | `check-system`'s snapshot checks |
| A program's run | The same program run again through the ps2mcp target, from the same saved state, and once more held at its entry, stepped and sent on | `check-system`'s `target` check |
| A state from the playable emulator | The reference carrying on from it | `check-system`'s `snapshot-play>ref`; `play --reference` |
| Recorded frame hashes | Every change | `tests/system/hashes.txt` (the reference's), `tests/system/scenes.txt` (the benchmark's) |
| The reference (`--reference`) | The playable emulator, by outcomes | `~ref` checks in `check-system`; `scripts/outcomes` |
| The playable emulator | The realtime machine (`--realtime`, [realtime-mode.md](realtime-mode.md)), by outcomes, as its licences change the run | `~realtime` checks in `check-system`; `benchmark --realtime`, which reports frames that differ |
| A real PS2 | The GS, VU1, the IPU, the EE's interrupts and registers, the GIF | `scripts/*-probe`, `scripts/gs-frame` |

The console is the reference that matters most: the others only keep the emulator consistent
with itself. [accuracy-testing.md](accuracy-testing.md) describes how the console's answers are
chosen, taken and used, and [accuracy-status.md](accuracy-status.md) how closely the emulator
matches each of them.

## Everyday checks

**Between commits, on the GS:** `scripts/check format gs` takes a minute. Its `gs` stage is
`scripts/gs-check`: the unit tests in `tests/gs`, then every GS suite of a PS2's kept answers
through the software renderer and the Vulkan one, each set beside what
[accuracy-status.md](accuracy-status.md) last recorded. It prints the suites that got better,
got worse or are new, and fails if one got worse or the renderers disagree. It leaves out the
system checks and the scenes, which only say that pictures moved, so a commit still wants the
whole of `scripts/check`, and the status page written again if suites moved.

**The status page:** `scripts/accuracy-status --fast-paths` takes four minutes from nothing,
half of it the IPU's suites. It keeps each script's results in `build/accuracy-status` under a
digest of the program the script runs and of the scripts and kept answers, so writing the page
again on the same build takes a second, a change outside the GS leaves the GS's suites kept,
and `scripts/gs-check` and the page share what either has run.

**A batch of commits in one part:** each commit of the batch passes the quick check for its
part (`scripts/check format gs` for the GS, `scripts/check format tests` otherwise) and says so,
and the whole of `scripts/check` runs once, on the last, with any moved pictures looked at and
recorded there. A batch is a run of commits on one rule or one part, made in one sitting. What
that gives up: between the first and the last, the recorded hashes may be those of an earlier
commit, so a commit in the middle can fail the scenes on pictures alone, and a fault the whole
check finds has to be looked for across the batch. A commit that stands alone, or touches more
than one part, takes the whole check as before.

**Before a commit:** `scripts/check` checks the formatting, builds the release preset again in a tree of its own (`build/gate`) and runs the
unit tests, the system checks and the benchmark scenes below, and holds three scenes to their recorded speeds, one after another, in about 7 minutes, and says which
passed. `scripts/check --full` adds the slow ones, in about 34 minutes: the unit tests under both
sanitizers and built for AArch64 under qemu, those three side by side as each ends on one long
test, then the game outcomes, the probes' suites through the fast paths and the VU1 captures. Naming stages runs just those, as in
`scripts/check tests asan`. A stage skips when the BIOS, the discs or the AArch64 tools aren't
there. The checks run from their own tree so that work can go on meanwhile: once the `build`
stage has passed, the sources and `build/release` are free to change, and what's checked is the
tree as it was then. Each stage's output is in `build/check/<stage>.log`, and the end of a failing stage's is
printed. The `format` stage holds every C++ file under `src/` and `tests/` to `.clang-format`, as
clang-format 19 reads it, and skips with another version, as versions disagree; `clang-format -i`
on the files it names puts them right. Tables that read better by hand are marked
`// clang-format off`. The commit that formatted the tree is listed in `.git-blame-ignore-revs`,
which `git config blame.ignoreRevsFile .git-blame-ignore-revs` makes `git blame` skip. The everyday run is for any change to `src/`; the full one for changes to threads, fibers,
the clock, the JITs or their back ends, and before pushing.

**Builds.** After a change to one file, `release` takes 21 seconds, 16 of them linking
`ps2_tests`, every test with the whole emulator, optimised together. A program alone is much
less: `cmake --build --preset release --target gs-replay ps2_gs_tests` takes under 3 seconds
after a change to the GS, whose tests are a program of their own for that reason, and
`--target ps2emu` takes 5. `scripts/check` builds only the programs its stages run. Every preset compiles through ccache, whose limit is best raised from its 5 GiB (`ccache -M 30G`):
the trees here fill that, and it then forgets what the next build wants. `cmake --build --preset dev` is the release code
without link-time optimisation, for working: a clean build takes under a minute, and a few seconds
with ccache warm. `release` adds link-time optimisation and is what `scripts/benchmark` times.
The scripts run `build/release`'s binaries unless `PS2EMU_BUILD` names another preset, as in
`PS2EMU_BUILD=dev scripts/gs-probe --offline`; `scripts/check` sets it to `gate` for its stages. Shaders are
built into the executable from `glslc -mfmt=c`'s output; an earlier CMake script that converted
the binary itself had come to take about 44 minutes for the drawing shader.

**Unit tests:** `ctest --preset release`, about 940 Catch2 tests mirroring `src/`, in two programs (`ps2_gs_tests` for the GS, `ps2_tests` for the rest), in about two
minutes. They need no BIOS, discs or console. Guest programs they run are homebrew, committed as
ELFs in `tests/ee/programs` and rebuilt by `scripts/build-test-programs`; the EE decoder's test
vectors come from `scripts/gen-decoder-vectors`. Differential tests run random programs through
the interpreter and the JIT and compare everything, the VU's down to its cycle count; when one
passes too easily, a deliberate mistake in the code it covers should make it fail, and if it
doesn't, the generator needs widening.

**A plain model beside a clever one.** The JIT is held to the interpreter by random programs,
which finds where the two differ and not where both are wrong alike: the VU's flags history
lost an entry after a long wait in both, for as long as it had existed
([discoveries.md](discoveries.md)). So `tests/vu/vu_jit_test.cpp` also holds the interpreter
to the rule itself, worked out the plain way: every prefix of a random straight-line program
is run, which gives each pair's cycle and flags, and each flag test's result is set beside
what a list that drops nothing gives. With the fix taken out it fails 9 of its checks;
it found nothing else. The random programs of both tests are weighted towards what makes long
waits (divisions, the EFU, WAITQ and WAITP) and flag tests just after them. The same can be
done for any part that keeps a ring or a window where the rule has neither.

**When pictures are meant to change:** `scripts/re-record`. The system checks and the scenes
hold frames to hashes, which say that a picture changed and nothing of how. Both scripts keep
every frame they hash in `build/frames`, under its hash, so after a `scripts/check` that failed
on pictures, `scripts/re-record` says for each changed hash how many pixels differ from the
frame the recorded hash stood for, and by how much, and writes the two frames and where they
differ side by side to `build/re-record/<name>.png`. Look at those; `scripts/re-record --record`
then writes the new hashes, without running anything again. It uses the checks' last runs if
they were since the emulator was built, and `--run` runs them first. `--update` on either script
still records blind.

**System checks:** `scripts/check-system`, needing the BIOS in `bios/`. In the reference, it
boots the BIOS to its menu and checks its sound, boots CD and DVD images it makes on the fly
(`scripts/make_test_disc.py`), runs gsKit samples and a `libmpeg` stream it makes
(`scripts/make_test_mpeg.py`), and resumes a saved state to check it gives the same picture and
sound as an unbroken run. Those frames are compared with `tests/system/hashes.txt`, and a disc
boot also records the guest cycle its program loaded at, so a change to guest timing shows there.

The playable emulator (`-play`) boots the menu and the DVD too. It has no hashes: its runs are
held to the reference's by outcomes, in the `~ref` checks (`scripts/outcome.py`): the same
milestones, the EE's and IOP's console lines and the first read of each file on the disc, in the
same order, each within 0.1 s of the reference's for the menu and 1 s for the disc, and a picture
taken a while after a milestone (`ps2emu --milestone-frame`) that shows the same scene. A
picture's unlikeness is its blurred difference from the reference's over the content of both,
ignoring shading; 0 is the same, a black screen against anything scores 1, and over 0.35 fails.
And they're held to each other exactly: on one thread (`=1`), and the JIT charging a cycle an
instruction against the interpreter (`=interp`). Its own snapshot must resume exactly, and
`snapshot-play>ref` resumes that state, which four domains saved, in the reference.

| Flag | Does |
|---|---|
| `--only <text>` | Runs the checks with that text in their names |
| `--software-gs` | Draws the playable runs on the CPU |
| `--update` | Records the reference's current results, after a change meant to alter them |
| `--lookahead <cycles>` | Runs the playable runs with another lookahead, to see whether anything notices |

Don't rebuild while it runs: it starts the emulator again for each check.

**Benchmark scenes:** `scripts/benchmark`, a few minutes, in the playable emulator (`--interpreter` for the interpreters). `scripts/check` runs it with `--side-by-side`, all the scenes at once for their frames alone, in a minute and a half: the frames must be the same however loaded the host is, and the speeds it then prints mean nothing. Its `speed` stage is the same script with `--hold-speed`: Gran Turismo 4's race, Tekken Tag Tournament's fight and Katamari Damacy's level, each alone, must come within 8% of the speed in `tests/system/speeds.txt`, which is recorded for one host, named there by its processor, and held on no other. Since 2026-12-06: frames can't say that a change made the emulator slower, and for three days nothing did ([discoveries.md](discoveries.md)). A failure wants `scripts/check speed` run again with the host otherwise idle before it's believed, and `scripts/benchmark --only <scene> --record-speed` records a speed that's meant to have changed. Each scene is a moment in a game
from `roms/discs`, reached from a formatted memory card by its recipe in `scripts/games.toml` and
saved as a state in `build/bench`, then run for a fixed span. It reports the speed and where each
thread's host time went, and holds each scene's last frame to `tests/system/scenes.txt`. A change to
the saved-state format makes the states unloadable, `build/play`'s checkpoints included: move them
aside and the script makes new ones. `--update` records new frames, after looking at them. Results
go to `build/bench/results.csv`, with the commit they came from. Each scene also gives its process's
whole time and peak memory, with a warning when the process takes much longer than the time it
reports or holds over 2 GB: work the speed doesn't show, as drawing that fell behind once did, drawn
after the run ended.

**Someone else's tests:** `scripts/autotests` runs [ps2autotests](https://github.com/unknownbrackets/ps2autotests),
a public collection of small programs each kept with the text a real PS2 printed for it, and
sets what the emulator prints beside that, line by line. It's the one check here whose
questions and whose console aren't this project's. The collection is cloned into
`build/autotests` the first time and nothing of it is committed. The 55 tests for the EE and
the 23 for the IOP take a minute in the playable machine (`--playable`) and a few in the
reference. The IOP's are modules, which `tests/hardware/irx_loader.c` loads from `host:`
through the BIOS's loader, as ps2link does on a console. On 2026-12-02 the reference gives
the PS2's output for 72 of the 78 and the playable machine for 71, all 23 of the IOP's in
both, and one more in each but for the revision number
that console reads, `0x2E30` where ours reads `0x2E20`, which the script counts apart;
[plan.md](plan.md) lists what the rest found. The
tests print through ps2link's console driver, so they run with `--console-takes-writes`: the
BIOS's own driver reports nothing written, and its file service then drops the rest of any
write that doesn't start on a 16-byte boundary. It isn't part of `scripts/check`, since it
needs the network once and doesn't all pass.

**Game outcomes:** `scripts/outcomes`, about eight minutes (half an hour with `--fresh`), holds the
playable emulator to the reference in games: each game in `scripts/games.toml` with an outcome table
boots in both, with its recipe's steps if it has them, and they must reach the same milestones, the
steps among them, within the table's tolerance and show the same scene at its picture. A game whose
recipe still presses at fixed times is left out. When the runs disagree, a step still waiting at the
end is named with the failure: that's where the recipe broke. The reference runs at 8% to 17% of
real speed, so the games run side by side, six at a time, the longest first: Katamari Damacy's
reference alone takes 25 minutes. Each reference run is kept with what it depended on outside the
emulator (the BIOS, the console settings and card, the disc, the game's steps and outcome table),
and used again while none of those changes, even after a rebuild: a reference run's milestones
change only when the emulator changes the reference, which `check-system`'s hashes catch. So a pass
is mostly the playable runs, about eight minutes, and a pass after a recipe change reruns only that
game's reference. Each result says how old its reference run is. When a change is meant to move the
reference, `--fresh` runs the references again (with `--only`, just those games'), as `check-system
--update` records new hashes.

**The sanitizers.** `asan` builds unoptimised with the address and undefined-behaviour
sanitizers, and `tsan` with the thread sanitizer at `-O1`; `ctest --preset asan -j 6` takes about
13 minutes and `ctest --preset tsan -j 6` about 16, the last few of each on one long test. Both
are also debug builds as far as `assert` goes, which the release presets compile out. Under
`asan`, undefined behaviour stops a test rather than printing a line and passing. They're worth a
run after changes to threads, fibers, the clock, the JITs' buffers or how a device is torn down;
the first run in three weeks, on 2026-11-27, found five faults
([discoveries.md](discoveries.md#what-three-weeks-without-the-sanitizers-hid)).

The thread sanitizer needs three things here, which the preset and the tests see to:

- Its programs run through `setarch -R`, which turns off address randomization: with it on,
  GCC 14's sanitizer crashes on startup about half the time on this kernel, before `main`. The
  preset names `setarch -R` as CMake's emulator, so `ctest` and test discovery use it; by hand,
  it's `setarch -R build/tsan/src/ps2emu ...`.
- Vulkan on Mesa's software driver alone, with `VK_LOADER_DRIVERS_SELECT='*lvp*'`: Nvidia's
  driver starts threads the sanitizer never hears of, and the sanitizer falls over in them.
  `tests/sanitizers.cpp` sets it for the tests; set it by hand for `ps2emu`, or use
  `--software-gs`.
- `Fiber` tells it of each switch of stacks, as it tells the address sanitizer
  (`src/sim/fiber.cpp`).

The BIOS boots to its menu under it in about 17 minutes, at 1.3% of real speed:
`VK_LOADER_DRIVERS_SELECT='*lvp*' setarch -R build/tsan/src/ps2emu --stats --config
build/checks/console.cfg --bios bios/<the BIOS> 4000000000`.

## The console

A networked PS2 running ps2link, at 192.168.1.251 unless a script is told otherwise, runs probe
programs built with the pinned ps2dev Docker image (`scripts/ps2dev`). `scripts/ps2link` speaks
ps2link's protocol directly: it starts a program, serves its `host:` files from a folder, prints
its console output, and stops at a marker line. The same console can be asked through ps2mcp,
which is quicker for a question and isn't what the record is made with; which loader does
what, and how to get from one to the other, is in
[tests/hardware/README.md](../tests/hardware/README.md#ps2link-for-the-record-ps2mcp-for-questions).

| Tool | Program | Measures |
|---|---|---|
| `scripts/gs-probe` | `tests/hardware/gs_probe.c` | The GS: coverage, colour, depth, texturing, blending, fog, the tests; suites of primitives, one to a cell, read back |
| `scripts/gs-frame <name>` | the same | Whole frames that `ps2emu --record-gs` recorded, played on both and compared across all of VRAM |
| `scripts/vu-probe` | `tests/hardware/vu_probe.c` | VU1: when Q, P and flags become visible, WAITQ and WAITP, data hazards, the random numbers |
| `scripts/fpu-probe` | `tests/hardware/fpu_probe.c` | The FPU's ADD.S and SUB.S over operands whose exponents differ by 0 to 26, bit for bit: one guard bit |
| `scripts/fpu-probe --set branch` | `tests/hardware/fpu_branch_probe.c` | Branches after a compare, and two to four branches in each other's delay slots |
| `scripts/fpu-probe --set scratchpad` | `tests/hardware/spr_probe.c` | The scratchpad's DMA channels: the bits SADR and MADR keep, and where a transfer goes when written with more |
| `scripts/fpu-probe --set interleave` | `tests/hardware/spr_interleave_probe.c` | Those channels in interleave mode: the registers after, and which quadword lands where, for the skips and runs that end |
| `scripts/fpu-probe --set counters` | `tests/hardware/perf_probe.c` | The performance counters: PCCR's bits, which numbers reach which register, the modes, and what each event counts over a fixed loop |
| `scripts/fpu-probe --set control` | `tests/hardware/fcr_probe.c` | The FPU's control registers: what each of the 32 numbers reads by CFC1, which a write by CTC1 reaches, and FCR31 a bit at a time |
| `scripts/fpu-probe --set vu0-control` | `tests/hardware/vu0_control_probe.c` | VU0's control registers 16 to 31 through CTC2 and CFC2: the bits each keeps, the four that repeat, FBRST's resets and breaks, and which CMSAR starts VU1 |
| `scripts/fpu-probe --set arithmetic` | `tests/hardware/fpu_div_probe.c` | MADD.S and its relatives with their flags, sums at every alignment and where they underflow, and MUL.S's last bit: 59,250 cases from a fixed generator, asked through a file |
| `scripts/ee-probe` | `tests/hardware/ee_probe.c` | PRId, FCR0, INT0's and INT1's delays, polls of I_STAT and D_STAT, the registers no manual names, the scratchpad's transfers and how long a DMAC access waits for one |
| `scripts/gif-probe` | `tests/hardware/gif_probe.c` | The GIF's arbitration when PATH3 stops in the middle of an IMAGE packet |
| `scripts/gif-packet-probe` | `tests/hardware/gs_probe.c` | The GIF's packets: packed formats, REGLIST, IMAGE, tags, and all three paths, drawn one to a cell and read back, against the whole emulator |
| `scripts/vif-probe` | `tests/hardware/vif_probe.c` | What VIF1 takes of a DMA tag its channel transfers, in the middle of an UNPACK |
| `scripts/ipu-probe` | `tests/hardware/ipu_probe.c` | The IPU: every command's registers and output, for bitstreams coded to order |
| `scripts/iop-probe` | `tests/hardware/iop/` | The IOP's hardware, from an IOP module the EE loads: the pad and the memory card through SIO2, the CDVD's S commands and timed disc reads (`--disc`), and the SPU2's voices, mixing and reverb, with sound RAM read back |
| `scripts/vif-unpack-probe` | `tests/hardware/vif_unpack_probe.c` | VIF1's UNPACK: VU1's memory and VIF1's registers after packets of every format, cycle, mode and mask |

`gs-probe` and `vu-probe` compare against the emulator themselves, through `gs-replay` and
`vu-replay`, which run the same commands on the emulator's GS or VU1 alone, and keep the
console's answers in `tests/hardware/results`, so `--offline` compares without the console.
`ipu-probe`, `vif-unpack-probe` and `iop-probe` do the same by running their programs in the
whole emulator, whose `--host` serves the
same `host:` files, reading and writing, as ps2link does.
`ee-probe`, `gif-probe` and `vif-probe` print what the console says; the same programs run in the emulator
with `ps2emu --bios <bios> --host build/eeprobe --elf build/eeprobe/ee_probe.elf <cycles>`.
`scripts/ps2sdk-samples` builds PS2SDK's 3D samples for `gs-frame` to compare.
`scripts/gs-depth` does the same for depth, with the depth suites (`z-<suite>`), and holds the
rule the renderers use beside the exact plane.
`scripts/gs-interpolation` holds models of the GS's Gouraud interpolation to the console's
answers in `tests/hardware/results`, offline, and says how many values each gets right.
`scripts/readme-images` makes the README's pictures in `docs/images` from those samples, the
system checks' MPEG stream and `gs-probe`'s pictures, never from a game.

Only what's free to share goes in `tests/hardware/results`: never a game's VRAM, which a
recording from a game holds. `gs-frame` keeps its answers in `build/gsframe` unless told `--save`.

[tests/hardware/README.md](../tests/hardware/README.md) explains how the probes work, their files'
formats, and a table of what each has found. The findings are written up in
[gs-hardware.md](hardware/gs-hardware.md), [vu-hardware.md](hardware/vu-hardware.md),
[ipu-hardware.md](hardware/ipu-hardware.md), [vif-hardware.md](hardware/vif-hardware.md),
[iop-hardware.md](hardware/iop-hardware.md), [spu2-hardware.md](hardware/spu2-hardware.md) and
[discoveries.md](discoveries.md), with how each was measured.

## What games use that nothing has checked

Playing games to find faults is slow, and most of the time goes into getting somewhere. Every
fault games have turned up so far was a hardware behaviour that a probe of it would have found
without the game, so the faster way is to ask what games rely on and probe that.

`ps2emu --usage <path>` writes a census of what a program asks of the hardware, one feature to a
line with how often: IPU commands with their options and how they ended, VIF codes and UNPACK
formats with the cycle, mode and mask they run under, DMA channel starts and tags with D_CTRL's
settings, GIF tags and register descriptors, the modes each GS primitive draws in (primitive
flags, texture formats and functions, filtering, wrapping, blending, the tests, the buffers'
formats), GS transfers and privileged registers, SIO2 and CDVD commands, and the SPU2: each
voice's settings as it's keyed on (envelope modes, pitch, noise, modulation, reverb), the
attributes cores are given, AutoDMA, volume sweeps, the registers polled, voices' loops and ends,
and IRQs. With `--elf`, it
counts from when the program starts, so the BIOS's boot isn't counted with it. `gs-replay
--usage` does the same for a GS probe's commands. Counting costs nothing while it's off.

`scripts/usage` compares those:

| Command | Does |
|---|---|
| `scripts/usage games [<game> ...]` | Runs each recipe in `scripts/games.toml` from checkpoint to checkpoint, four stretches at once, with the census on, into `build/usage/games`; and keeps a picture every 10 seconds of game time in `screenshots/<game>/` |
| `scripts/usage probes` | The census of everything held to the console: `tests/hardware/results` through `gs-replay`, and the probe programs through the emulator |
| `scripts/usage report` | What the games use that no probe has, by family, with the games that use each feature and the stretch where each first does, in `build/usage/report.txt` |

A feature in the report has never been compared with a PS2, however well it seems to work, so
the report says which probe to write next, and its stretch says which checkpoint reproduces it.
**Seeing progress:** each census run leaves, in `screenshots/<game>/`, a contact sheet of the
game's pictures, labelled with game time and named by when the run was, beside every earlier
run's, and the latest run's pictures at full size in `latest/`. Sheets from different days, side
by side, show what has changed. `screenshots/<game>/old/` holds pictures from before this, from
runs by hand.

The census doesn't cover the CPUs' instructions, which the decoder and the differential tests
cover instead.

A whole census, games and probes, takes about 25 minutes, and nothing else can be measured
while it runs; adding a game makes its checkpoints first, which takes a few minutes more. It's run at the end of a batch of changes, not for each: the unit tests,
the system checks, the benchmark's frames and the probe suites that a change touches cover each
one.

## Looking into a fault

A game that stops, or draws wrongly, is reduced to the hardware behaviour it relies on, measured
on the console, fixed, and written up. These are the tools for each step.

**Getting there and back:** `scripts/play <game>` plays a game from `scripts/games.toml`, which
keeps each game's disc, the input that gets it somewhere, and checkpoint times, from boot or
`--from` a checkpoint, `--to` a time, with `--press` and `--stick` for more, and makes a contact
sheet of pictures labelled with their guest times, in `build/play/<game>/run`. Checkpoints are saved
states kept in `build/play/<game>`, each with the memory card and settings as they were then, made
when missing and made again when they stop loading. `--reference` carries the checkpoint at `--from`
on in the reference, at a tenth of real speed or less. `scripts/play --list` shows the games. A new
place in a game is worth a recipe and a checkpoint once it's been reached twice.

A checkpoint is only made again by itself when it stops loading, that is when the saved state's
format changes. A change in what the emulator does leaves the old ones loading, holding a game as
the old emulator left it, which the new one may not agree with: after a fix that changes what a game
sees, remove `build/play` so that they're all made again. Tekken Tag Tournament, resumed at 62 s
from a checkpoint made before SPR-to's TTE was fixed, filled the GIF with data read as registers and
drew garbage; made again, it plays on into a fight.

Every recipe is in steps (`ps2emu --step`, `src/app/input_script.h`), so that a run that loads
faster or slower still presses at the same point in what the game does: each step waits for
something the game does, counted from the step before. A step can wait for a time, a read of a
file on the disc, a console line, a word of RAM holding a value, the picture staying still,
changing sharply or settling on a new screen (`ps2emu --watch-picture` prints when it does), then
a delay; taps of one button are one held press (`right for 38`). Disc reads take as long as a
console's in both layers. A run saves how far its steps got beside its state
(`state.script`), so a checkpoint's run carries on from there, and ends by naming any step still
waiting (`script: step 8 still waiting: ...`), which `play` and `outcomes` show: that's where a
recipe broke. Booting has also grown slower, to about 35 s from 11 to 17, and the recipes in
`scripts/games.toml` were timed again for it on 2026-11-15. `scripts/benchmark` starts every scene
from one of these checkpoints, so one recipe per game reaches both; it used to keep recipes of its
own, which the slower boot left short of their scenes.

Underneath, `--save-state path@cycle` and `--load-state path` skip the minutes a game takes to
reach a scene; `--press button@cycle` and `--stick left:x,y@cycle+cycles` script the controller;
`--screenshots name@cycles` saves pictures to `screenshots/`, named by their guest time;
`--dump-frame` writes the last frame.

**Seeing where it is:** the end of every run prints the EE's registers and PC and the IOP's PC.
`--dump-ram <path>` writes EE RAM to `<path>.ee` and IOP RAM to `<path>.iop`, and prints the
IOP's registers and the GS's display registers, to disassemble with the ps2dev image's tools, as
`scripts/ps2dev mips64r5900el-ps2-elf-objdump -D -b binary -m mips:5900 -EL --adjust-vma=<address>`
(or `mipsel-none-elf-objdump` for the IOP, `dvp-objdump -m dvp:vu` for VU code).

**Seeing what it did:** `--trace-io` logs every device access and `--trace` every instruction,
both far too slow for more than a few seconds of guest time; past that, a temporary print in the
device concerned is quicker. `--record-gs path@frames` records the GS's register writes as a probe
recording, starting with what VRAM already holds. `--stats` reports the speed, each thread's time,
why the EE waited and for whom, the messages between domains, and why the JIT fell back to the
interpreter.

**Seeing what the processors say to each other:** `--watch-sif` logs every tag and quadword
of SIF's two DMA channels as `sif:` lines, as the IOP sends and takes them. Project Tabula's
`scripts/wire` runs a program with it and shows the commands.

**A BIOS that isn't Sony's:** `PS2EMU_BIOS=<image>` has the probe scripts, and
`scripts/accuracy-status` through them, run under another image than the one in `bios/`;
results under it are kept apart. A program given with `--elf` is swapped in where the
image's own `OSDSYS` starts, read from the image's directory. The IOP's console lines are caught at addresses in Sony's
ROM, which another BIOS hasn't got. `--iop-console-port` puts a port on the IOP's bus, at
`0x1F802023`, where a byte written is a character of the IOP's console. It's no hardware of
a PS2's and is off unless asked for; Project Tabula's image prints through it.

**When two runs differ:** a run on one thread and one with its steps cut short (`--cut-steps`)
must be the same, as must threaded runs, and when they aren't, `PS2EMU_DET_LOG=<prefix>` finds
where they part (`src/sim/det_log.h`). Each stream keeps a rolling hash of what it notes and writes
a line every 4,096 notes, and every note between `PS2EMU_DET_WIN_LO` and `PS2EMU_DET_WIN_HI`
(ticks): what each domain is handed (`.0` to `.3`), the EE's reads and writes of other domains
(`.8`, `.9`), each block the EE's JIT runs and each instruction it hands the interpreter (`.10`),
and each exception the EE takes (`.11`). Run both with the same prefix in different folders, find
the first line that differs in each stream, set the window around it and run again. The EE's
blocks differ wherever runs are cut, by design; its exceptions don't, so they say first when the
EE has drifted, and its blocks then say which block was cut, and so charged, differently. It
found SotC's runs parting on 2026-11-26: a pass worked out apart from the run's limit, each
rounded to whole cycles, lost one where a stop fell between cycles.

**Seeing why it's slow:** `PS2EMU_CLOCK_TRACE=<file>` records every domain's steps and waits as a
Chrome trace for Perfetto. The `profile` preset builds release code without link-time optimization
and with frame pointers, so `perf record --call-graph=fp` attributes time properly, and
`scripts/profile-scenes` sorts a benchmark scene's time by part of the machine. It keeps every
run: the profile, log and JIT map in `build/profile-scenes/history/`, and each thread's parts and
commonest functions as rows of `build/profile-scenes/results.csv` and `symbols.csv`, with the
time and commit, so that a part's share can be followed from commit to commit. The EE JIT's counts of
blocks linked straight on, and their instructions, cost about 2% of Tekken Tag's speed, so they're
kept only with `PS2EMU_JIT_COUNTS` set, as `profile-scenes` sets it. Host threads are
named, so `perf report --sort comm` splits by domain. A thread's whole profile can mislead, as
domains take turns holding each other up: `scripts/profile-phases` profiles a scene and traces
its clock together, on the host's monotonic clock, and sorts each sample by what the others were
doing then, giving what each domain does while it holds the EE up (and the EE while the graphics
domain waits on it), which is the only work that, made faster, makes a run faster. From the same trace, `experiments/models/overlap_trace.py` gives how much of a run the EE and the graphics side work at once, and how much each works alone. Counting what each part does, and timing
each scheduler event with the cycle counter, has found more than reading profiles: see
[graphics-domain.md](history/graphics-domain.md).

**Profiles to keep:** `scripts/profile-capture` records every benchmark scene in both layers, the
reference for 6 s of guest time and the playable emulator for the scene's span, from the scenes'
threaded states, which load in either. Each run samples cycles, branch misses and cache misses at
once, with call stacks, so later questions are answered from the recordings with `perf report`
and `perf annotate` rather than by running again; all sixteen take about five minutes, four at a
time. They stay in `build/profiles/<date>-<commit>` with the runs' `--stats` logs, the arguments, a
copy of the emulator and the JITs' maps. With `PS2EMU_PERF_MAP` set, the JITs name their blocks
for perf by guest address (`ee 0x0015f5b4`, `vu1 0x0120`) in `/tmp/perf-<pid>.map`, where perf
looks for them.

**Games' VU1 programs:** `scripts/vu-captures` runs the VU1-heavy benchmark scenes (SotC, GT4,
FFX's film, Katamari) on one thread with `PS2EMU_VU_CAPTURE` set, which saves VU1's code, data
memory and registers at chosen starts of each program; then replays them all through the
interpreter and the JIT, which must leave everything the same, with bursts whole and cut short;
then deletes them, as they hold games' code and data. `--keep` leaves them in `build/vu-captures`
for `PS2EMU_VU_CAPTURES=build/vu-captures build/dev/tests/ps2_tests "games' VU1 programs*"`. It
records no benchmark results.

**Experiments to keep:** code tried and taken out again, probes and bounds alike, goes in
`experiments/` as diffs, with a README saying what each was, the commit it applies to,
what it showed and where its numbers are written up, so a measurement can be repeated or built
on.

Every switch the emulator and its tests read from the environment; `PS2EMU_BUILD` is the
scripts' own, above.

| Variable | Does |
|---|---|
| `PS2EMU_DET_LOG=<prefix>` | Keeps rolling hashes of what each domain receives, to find where two runs part |
| `PS2EMU_DET_WIN_LO=<tick>`, `PS2EMU_DET_WIN_HI=<tick>` | With it, logs every note between two times |
| `PS2EMU_JIT_COUNTS=1` | Counts the links the EE JIT's blocks run, for `--stats` |
| `PS2EMU_VU_CAPTURE=<folder>` | Saves VU1's programs as they start, for `scripts/vu-captures` |
| `PS2EMU_VU_CAPTURES=<folder>` | Gives the replay test captures to run; without it the test skips |
| `PS2EMU_CLOCK_TRACE=<file>` | Writes the threads' timeline |
| `PS2EMU_JIT=<parts>` | Compiles only the parts listed, of `ee`, `vu0` and `vu1`, to find which JIT a fault is in |
| `PS2EMU_GS_THREADS=<n>` | Sets the CPU's drawing threads |
| `PS2EMU_PERF_MAP=1` | Names the JITs' blocks for perf, in `/tmp/perf-<pid>.map` |
| `PS2EMU_VULKAN_DEVICE=<name>` | Picks a Vulkan device |
| `PS2EMU_VULKAN_VALIDATION=1` | Turns on Vulkan's validation layers |
| `PS2EMU_PIPELINE_CACHE=<folder>` | Keeps the GPU's compiled pipelines there, where it's otherwise `~/.cache/ps2emu/pipelines`; empty keeps none, to time a driver's compiling |

## Traps

- The emulator's logs carry the consoles' output, which can make them look binary to tools that
  skip binary files, as some setups' `grep` does: a search that finds nothing may not have
  looked. `grep -a` reads them as text.
- A wait that loops on `pgrep -f <pattern>` matches its own command line, and never ends.
- On the console, VPU_STAT shows VU1 busy a moment after CMSAR1 starts it, so a poll for it to
  stop must first see it start, or it reads results before they're written.
- Disabling interrupts for long on the console stops ps2link's networking: keep such stretches
  short, and print afterwards.
- A program that returns from `main` under ps2link loses the console: the next program
  prints nothing and ps2link's reset doesn't return, in 1.6.0 and in a build of 2026 alike.
  Every probe sleeps at its end.
- A register a probe reads but never set holds what the loader left, and each loader leaves
  its own. Compare only what the probe set, or what it shows doesn't change.
- On the console, data a probe reads from a `host:` file sits in the data cache: `FlushCache(0)`
  before DMA reads it, or DMA reads whatever memory held before, which can be the last run's
  data, and the console looks as if it answers differently each time.
- CTest's `ENVIRONMENT` property, given through `catch_discover_tests(... PROPERTIES ENVIRONMENT
  "A=1;B=2")`, sets only the first variable: the list is split on its way, and the rest become a
  property of that name. A test's environment that must hold is set in the test program
  (`tests/sanitizers.cpp`).
- A function that tells the thread sanitizer of a fiber switch (`__tsan_switch_to_fiber`) must be
  inlined: the sanitizer notes each function's entry and exit against the fiber it's in, and one
  that changed fibers leaves on a stack of calls it never entered, which underflows.
- A change to the saved-state format, such as a new registered event or a new register, makes
  every saved state unloadable, the benchmark's included.
