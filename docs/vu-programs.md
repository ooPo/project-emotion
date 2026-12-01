# VU1's microprograms, compiled whole

A design, 2026-11-25, for the first of [realtime.md](history/realtime.md)'s larger changes. Stages 1, 3
and 4 are built and stage 2 was set aside, as the sections from "Stage 1, as built" on record;
the text before them is the design as written, before any of it existed. VU1's code was then compiled a block at a time (`src/vu/vu_jit.cpp`, through the IR):
a block ends at every branch and its delay slot, at XGKICK and at the E bit, and blocks are
linked so that one goes on into the next within a burst. This compiles instead the whole of what
a program can reach from where it starts, with what's known about it from end to end.

## Why, as measured

On Shadow of the Colossus's opening, one thread, 20 guest seconds, the graphics side does 39.4
seconds of work. Its thread (the recording in `build/profiles/2026-11-25-ed6e181`):

| | Share |
|---|---|
| VU1's compiled code | 40.1% |
| Going in and out of VU1's blocks | 8.4% |
| Everything else: VIF1, XGKICK's sending, the GIF, messages, the scheduler | about 50% |

SotC runs 8.5 million VU1 programs in those 20 seconds, most of 100 to 300 cycles; its blocks
run 344 million times, nine pairs a run, half of them two or three pairs long. The six commonest
blocks are two thirds of the compiled time.

What a block can't know, switched off (wrongly) to bound it (`experiments/README.md`):

| Switched off | Graphics work | Saved |
|---|---|---|
| Nothing | 39.4 s | |
| MAC, status and their history | 36.0 s | 3.4 s |
| Each pair's check for Q and P landing | 37.6 s | 1.8 s |
| Operands' conversion to host form | 37.6 s | 1.8 s |
| The test for underflow | 38.1 s | 1.3 s |
| Stall checks and ready cycles | 39.2 s | 0.3 s |
| The cycle's store each pair | 39.4 s | 0 |

A block can't drop these because it can't see past its own end, and VU1's blocks are short:
flags kept until something reads them saved 1.1%, as nearly every pair is within four of a
block's end, whose flags the next block may test; host form is known only from a block's start.
Seen whole, a program shows which flags are read and where, which registers are in host form at
each point, and where Q or P can land. What it could save, as estimated in history/realtime.md: about
1.5 s of the flags, 1.2 of the conversions, 1.5 of the checks for Q and P, and 2.5 of going in
and out: about 7 seconds, 18% of the graphics work.

## What must stay true

- **The same results as the interpreter, bit for bit,** with fast floats as now and with exact
  floats through the interpreter's functions: registers, flags, the flag history as a test reads
  it, memory, Q, P, and the cycle.
- **The same timing,** every stall where `VuCore::step()` takes it, so that every frame hash and
  `=interp` check stays as it is.
- **Stopping where a burst must stop.** VU1 runs in bursts that end at a cycle limit, the next
  write to its memory that's due (VIF1's), or XGKICK finding PATH1 busy; it must be able to stop
  between any two pairs a block may end between now, and go on from there, compiled or not.
- **Code that changes is noticed,** by the count of writes to VU1's code memory that linking
  already keeps.

## The design

**A program is a region.** From a start address, everything reachable without leaving: through
conditional and unconditional branches whose targets are known, which on VU1 are all but JR and
JALR. It ends at the E bit, at JR and JALR (a region of their own at each target, found when
first jumped to), at XGKICK and at whatever the interpreter must run. Its pairs are the blocks
of today, joined by the IR's own jumps rather than through the link table, with a back edge's
check of the burst's limit where a loop goes round, as `Repeat` checks now. A burst entering
mid-region enters at a block's start, as now.

**Analyses over the region's graph,** each a fixed point over its blocks, each also what the
interpreter would leave if a burst stopped at a block's end:

1. **Host form:** which lanes of which registers the fast arithmetic left in host form, meeting
   as the lanes known on every way in. Today's `HostForm`, carried across blocks.
2. **Flags read:** for each arithmetic instruction, whether its MAC and status can be seen: by a
   flag test within four pairs on any path, by a call, at a region's exit, or where a burst may
   stop. Between, MAC and status stay in IR values (the lazy flags of
   `experiments/2026-11-25/vu-lazy-flags.diff`), with the sticky bits gathered as masks.
3. **Q and P in flight:** where a division or an EFU instruction can still be landing. Only there
   does a pair check, as `settle_then_go` does now; at a region's entry, the first pairs check
   until the longest latency has passed, since what came before isn't known.
4. **Stalls:** as now, a check only where a write within three pairs, or what came before the
   region, can be waited for; in a region, the last three pairs of every predecessor count.

**Where a burst stops.** Every block end stays a place a burst can stop, with everything written
back as the interpreter would leave it: flags, the history, the cycle. The analyses take block
ends as places something outside may look, unless the burst's limit is checked first and the
block goes straight on. That is the one design question to settle by measuring: how often a
burst stops at each block end in SotC, and what writing back costs there.

**Caching.** By start address, as blocks are now, each region with the words it was compiled
from, checked as `block_at()` checks them, and with the count of code writes.

## First: XGKICK's pace

The captures' first replay found the two engines disagreeing on one of SotC's programs, at 0x0088:
both left every register, flag, byte of data memory and cycle the same, but sent the GIF
different data, 111 quadwords from the interpreter (84 with bursts cut short) and 120 from the
JIT. The program writes over what its XGKICK hasn't sent yet, and `VuCore::pump_kick()` sends at
most 8 quadwords a burst, from data memory as it is then, while the program goes on: what goes
depends on where bursts end, which the engines place differently, and the interpreter by the
burst's length. That holds for the reference too. Before any of the compiler, the kick's pace
should be the console's, by VU1's cycles, so that whatever runs the program sends the same data.

**The probe.** VU1 kicks a packet of 32 A+D writes to the GS's LABEL, the kth setting bit k of
LBLID and leaving the rest (IDMSK bit k alone). The program then waits m cycles, and from there
writes over quadword k at m + k, one SQ a pair, with a write that clears bit k. Afterwards the EE
reads SIGLBLID: bit k set means PATH1 had read quadword k before the program wrote over it.
Across m from 0 to about 80, that gives when each quadword is read, by VU1's cycles: how soon
the kick starts, its pace, and whether it pauses. Then: the same with the GIF busy on PATH3, and
with a second XGKICK waiting, which the manual says stalls until the first is done.

`tests/hardware/vu_probe.c` gains a kind of case that resets the GIF before it, waits for the GIF
to go idle after it, and returns SIGLBLID in the slot after the cycles; `scripts/vu-probe`, a
suite that makes the programs; `vu-replay`, the kicked quadwords' LABEL writes kept as the GS
keeps them. The GS's own setting-up isn't needed: LABEL draws nothing.

*Measured, 2026-11-25:* PATH1 reads the kth quadword after the tag at the XGKICK's cycle + 3 +
3k, one every three cycles, from an idle GIF (vu-hardware.md, "XGKICK's pace"). The emulator's
kick now moves by VU1's cycles at that pace, in `VuCore`, whichever engine runs the program, and
all 510 captures replay the same through both, with bursts whole or cut short. A replay runs a
program for at most 2 million cycles, as some wait on writes of the game's that aren't captured.

## Measured again, 2026-11-26

With blocks linked and XGKICK paced, SotC's graphics thread, threaded
(`build/profile-scenes/history/2026-11-26T00-31-03_a555ffe_sotc-opening-threaded`): VU1's
compiled blocks about 32%; going in and out of them only `VuJit::find_or_compile` 0.8%,
`VuCore::run_cycles` 0.7% and part of `VuCore::run`'s 1.8%, as linking took most of the 8.4%
above. Stage 1's own bound is so about 1 s, not 2.5: it's built for the stages after it, and is
judged with stage 3, as the rule below allows. The same profile has `VuCore::pump_kick` at 3.4%
and `VuCore::catch_up`, called for each of VIF1's words, at 2.8%.

## Stage 1, as built

**Labels in the IR.** `Label` names a place in a block, and `Branch` goes there, always or if a
value isn't zero. No value made before a label is used after it, as with `Repeat`, so nothing is
held in a register there whichever way it's reached: the back ends refuse a block where
something is, and a front end forgets what it has cached (the Builder's cycle). Tested on the
host against the evaluator with blocks of stretches branching at random, forwards and back.

**A region** is found from its start as blocks are now, each block's successors followed: a
branch's target and, for a conditional one, the pair after its delay slot, within the code
memory; the pair after a block that stopped at its longest. JR and JALR, XGKICK, the E bit and
what the interpreter must run end it, as does a cap on its blocks. Each block is compiled as
today, after its label; at its end, where it would go on through the link table, it goes to its
successor's label instead if that's where it's going, under the same conditions as the link (the
burst's cycles), setting the frame's start and budget as the link does. A block that branches to
itself goes round as `Repeat` did. Anywhere else, the link table and the return, as now. VU0's
programs, which aren't linked, stay a block at a time.

**The cache** checks a region's blocks' words, each where it is, and skips the comparison while
the count of code writes is what it was when last checked.

**Every block of a region is an entry.** The back ends say where each label landed, and each block
of a region is kept as a start of its own, entering the region's code at its label, valid while
the whole region's words are. Compiled first as a region for each start a burst asked for, GT4's
20 seconds made 15.2 MB of VU1 code for 267 regions, every block compiled 17 times over, against
0.95 MB a block at a time, and its VU1 code ran slower for it: 22.5% of the thread against 20.4%,
GT4 4.5% slower and SotC 2% on one thread. Shared, regions run exactly as fast as blocks did
(SotC 24.0%, GT4 25.7% on one thread, either way), as the bound said; every frame is the same, and
the 510 captures replay the same through both engines.

## Stages 3 and 4, as built

**What flags cost, piece by piece.** Switched off one after another on SotC's graphics work, one
thread (frames changing where they're seen): nothing 39.3 s; the underflow lanes 38.9; the status,
its "any" bits, sticky bits, load and store 36.9; MAC too, its masks and packing 35.1; every flag
store 33.5. The status was the most, and needs little per instruction: the sticky bits are only
every MAC ORed.

**The status only where it's seen.** Each arithmetic instruction stores its MAC and ORs it into
a value; the status is made from the latest MAC and that value (Builder::write_status()) only
before a call, or a group whose fallback may read it (not settling Q and P, PATH1's reading or
VU0's window), before a history entry, and at the block's end. The EE's blocks, which may read
VU0's status after any instruction, write it each time as before. Alone this saved 0.1 s, as
nearly every pair is within four of a block's end, whose history entries the next block may test.

**History only where a test can follow.** A block's last four pairs record their flags only if a
test may come within four pairs after them on some way through the region's blocks, anywhere the
region doesn't know what follows counting as a test: 39.2 s to 38.2. Since 2026-12-01 an entry
holds only the flags those tests read (clipping, MAC or status), so the status is worked out
only before a status test: 5% off Shadow of the Colossus's graphics side in the realtime machine
and a fifth off Katamari Damacy's ([speed.md](speed.md), "Gran Turismo 4's VU1 code"). Carrying the pending sticky
bits from block to block in the frame, so that the status was made only where the code left the
region, cost more than it saved (39.8 s; `experiments/2026-11-26/vu-status-carried-whole.diff`).

**Q and P checked only where seen.** A pair checks for a division's or the EFU's result landing
only if its upper instruction reads Q, its lower is MFP, either goes the interpreter's way, or it's
its block's last; elsewhere a result lands a pair or more late, before anything reads it, and
each block leaves the registers as stepping would. Which pairs those are is found by compiling
them into a block that's thrown away. 38.2 s to 37.0.

Together, SotC's graphics work 39.3 s to 37.0 (5.9%), GT4's 31.9 to 30.7 (3.8%), one thread;
threaded, SotC 42.1% to 43.9% of real speed, GT4 45.2% to 46.7%, FFX's ruins 90.9% to 93.8%, the
film 100.8% to 103.1%, Katamari 108.3% to 110.1%. Every frame, the 510 captures and the system
checks are the same.

## Stage 2, set aside

Converting operands to host form, all of it switched off, was 2.4 s of SotC's 37.2 s of graphics
work after stages 1, 3 and 4 (frame unchanged). The conversion clamps an exponent of 255 to the
largest value with its sign; done as the magnitude's excess taken off with integer subtraction,
5 vector operations and 2 constants rather than 7 and 4, it's bit for bit the same, and took
SotC's graphics work to 36.4 s, FFX's ruins from 93.8% to 96.1% of real speed and Katamari from
110.1% to 114.3%. What's left, about 1.6 s, host form across blocks would only partly save, and
every block of a region is also entered from outside it, after the interpreter or the EE may have
written the registers, so each block would need a second version compiled for that: set aside.

## Stages

Each keeps every result the same, and is measured on SotC's and GT4's graphics work on one
thread against its bound; kept if it saves 5% or more, alone or with the stage before it.

1. **Regions, with the blocks of today joined by jumps.** Nothing else changes: it measures what
   going in and out costs (bound 2.5 s), and builds the graph the rest needs.
2. **Host form across the region** (bound 1.8 s).
3. **Flags only where they can be seen** (bound 3.4 s, with the sticky bits still made).
4. **The check for Q and P only where they can land** (bound 1.8 s).

## Verification

- **The VU JIT's random programs** (`tests/vu/vu_jit_test.cpp`) are straight lines and one loop
  now. They gain forward branches, nested loops, divisions and EFU instructions in flight across
  branches, flag tests after branches, WAITQ, and bursts cut at every pair.
- **Real programs.** A capture of VU1's programs as games run them, code and data memory and
  registers at each start, from SotC, GT4, FFX and Katamari, kept outside the tree as discs'
  contents are, and replayed through the interpreter and the compiler, which must agree exactly.
  It doesn't exist yet; it is the first thing to build.
- **The probes' VU suites**, every frame hash, `=interp` and `=cut`.

## Open

- How often a burst stops inside a program, in each scene, which decides how much of the flags
  and host form is kept across block ends.
- Whether JR and JALR targets in practice are few enough to treat as regions of their own.
- VU0's programs, through the same compiler, once VU0's code memory's writes are counted.
