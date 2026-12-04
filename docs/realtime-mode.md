# A third machine: realtime

A design, 2026-11-26, since built: `--realtime` is `make_realtime()`, with ten licences as of
2026-12-01, listed in one table under "Licences taken". On that day it runs Shadow of the
Colossus's opening at 85% of real speed and Gran Turismo 4's race at 79%, where the playable
machine runs them at 52% and 62% ([speed.md](speed.md)); on 2026-12-04 all four figures are
lower, 73% and 61% against 42% and 47%, for a reason not yet traced. The sections are in the order they
were written, each bound and licence with its date. [layers.md](layers.md) has the documentation,
the reference and the playable emulator; [realtime.md](history/realtime.md) has the work towards real
speed so far, and where it stopped. This adds a third machine beside the two, looser than the
playable one on purpose, with the other two kept as they are and used to measure how far it has
moved from them.

## Why

After VU1's programs were compiled whole (vu-programs.md), FFX's film, Katamari, Tekken Tag,
Disgaea and Sonic run at real speed or faster and FFX's ruins at 96%, but SotC's opening runs at
44.5% and GT4's race at 47%. Every lever left was bounded (history/realtime.md, "Where it stands"): the
graphics domain's remaining work is spread thin, coarser data movement done exactly is worth
about 6%, and the EE's work is spread as thinly. In SotC the EE and the graphics domain take
turns, as the game's own code makes them: with graphics work made free, SotC would reach about
60%. Exactness is what holds them to taking turns, and the playable emulator keeps exact work.

Other emulators reach real speed in these games by doing less: VU1 on its own thread, loosely
tied to the EE; data moved in large steps; approximations where a game doesn't notice, and fixes
for each game where one does. This project can do the same in a machine of its own, with a
difference: the reference and the playable machine stay exact, so every shortcut can be measured
against them, and when one breaks a game, the place it parts from the exact run can be found
rather than patched around.

## The three machines

| Machine | Work | Time | Held by |
|---|---|---|---|
| Reference (`--reference`) | Exact | Exact, as measured | The console, through the probes |
| Playable (the default) | Exact | Approximate, deterministic | Outcomes against the reference; `=1`, `=interp`, `=cut` |
| Realtime (`--realtime`) | Approximate where licensed | Looser | Its divergence from the playable machine, measured |

**The playable machine stays the default,** so that running the emulator shows what the project
is for. Realtime is chosen. This can be revisited later.

**Realtime is deterministic.** The same input gives the same run, on any host, threaded or not,
as the other two do. That keeps replays, recipes and bisecting working, and it's what makes
divergence measurable at all: a run that changes with the host's timing can't be compared with
anything. A shortcut that can only work timed by the host is an exception, named as one, and kept
out unless nothing else will do.

## Licences

Realtime isn't one switch. Each way it departs from the playable machine is a licence: named,
written down here, switched on in `make_realtime()` and nowhere else, and each with:

- **what it changes,** in the terms of the hardware docs;
- **its bound,** measured before it's built, as everything has been: what it could save at most;
- **its gain and its divergence,** measured once built, on the benchmark's scenes and the
  census's games.

**What a licence must give** is weighed three ways: its gain, against the complexity it adds or
takes away, and against how far it moves the run from the playable machine's. The gain is
stated by stage as well as by run (speed.md, "The rules"). In the exact
machines the bar is 5% of the change's own stage, or less where a change makes the code simpler. In realtime it's lower, as
speed is what the machine is for: a licence that's a setting or a few lines, and whose divergence
is next to none, is worth a gain of a few percent; one that adds a mechanism, or changes what a
game does, must give much more. Candidates, by what's known of them:

1. **VU1 alongside the EE.** The EE goes on while VU1 runs a program, VU1's effects reaching the
   rest a fixed lag of guest time later, rather than VIF1 and the EE waiting for the program as
   they do now. Deterministic with a fixed lag, not a host thread's whim. The only lever known
   that's large enough to change SotC and GT4: it turns their taking turns into overlap. Not yet
   bounded.
2. **Data moved in bursts:** VIF1 a command or a DMA burst at a time, PATH1 a packet at a time,
   the GIF in large steps. Bounded done wrongly at 6.3% of SotC's graphics work
   (`experiments/README.md`); more without exactness.
3. **A longer lookahead between domains.** Taken, at 16,384 EE cycles: see below.
4. **VU1's flags only where a test reads them,** the sticky bits not kept: bounded at 3.4 s of
   SotC's 39.4 s of graphics work before stages 3 and 4. Taken on 2026-11-30, for more than
   that: see below.
5. Whatever profiles of realtime find next, each bounded before it's built.

## Divergence

What's acceptable is to be found as the licences are tried, not fixed in advance. What's measured
from the start, each realtime run against the playable machine's run of the same recipe:

- **Outcomes:** the same milestones (`--stats` disc reads, recipes' steps reached), and how much
  later or earlier in guest time.
- **Pictures:** the frames at milestones, compared by how close they are rather than by hash,
  which will differ.
- **Where it parted,** when an outcome differs: the two runs bisected to the first point where
  they diverge, with the tools the playable machine's determinism hunts already use (rolling
  hashes of what each domain receives, cut steps, replays). That says which licence did it and
  what the game was doing, so the licence can be narrowed or dropped rather than the game
  patched.

Each licence's divergence goes in a table here, by scene and game, as its bound and gain do.

**As built, 2026-11-28.** `ps2emu --realtime --licences <names>` takes only the licences named
(`lookahead`, `path1`, `unpack`, `steps`, and since then `span`, `polls`, `idle`, `outer`, `flags` and `overlap`;
`all`; `none`, which is the playable machine exactly,
and is checked to be). `scripts/benchmark --licences` runs the scenes so, and `--each-licence`
runs them with none, each alone, all but each, and all, and prints the table below. Every run of
the benchmark writes a frame each second of the scene (`--frames`), and a realtime run is scored
by all of them against the playable machine's at the same cycles: the worst unlikeness, when it
came, and the mean; with them, whether its milestones are the playable machine's in the same
order, and how far the worst moved. Before, the score was the last frame alone.

Of real speed, the gain over none, and the worst frame's unlikeness, one run each:

| Licences | SotC | GT4 | FFX's ruins |
|---|---|---|---|
| none | 49.7% | 52.2% | 107.1% |
| lookahead | 51.7%, +4.0%, 0.000 | 52.3%, +0.2%, 0.000 | 109.6%, +2.3%, 0.007 |
| path1 | 52.9%, +6.4%, 0.000 | 53.8%, +3.1%, 0.000 | 111.8%, +4.4%, 0.008 |
| unpack | 51.3%, +3.2%, 0.000 | 55.4%, +6.1%, 0.034 | 112.5%, +5.0%, 0.009 |
| steps | 52.1%, +4.8%, 0.000 | 55.5%, +6.3%, 0.000 | 109.0%, +1.8%, 0.003 |
| all but lookahead | 54.8%, +10.3%, 0.000 | 58.3%, +11.7%, 0.034 | 118.4%, +10.6%, 0.012 |
| all but path1 | 54.7%, +10.1%, 0.000 | 57.0%, +9.2%, 0.034 | 116.8%, +9.1%, 0.015 |
| all but unpack | 56.6%, +13.9%, 0.002 | 58.2%, +11.5%, 0.000 | 115.3%, +7.7%, 0.011 |
| all but steps | 55.6%, +11.9%, 0.001 | 57.8%, +10.7%, 0.034 | 121.9%, +13.8%, 0.048 |
| all | 57.3%, +15.3%, 0.000 | 58.8%, +12.6%, 0.034 | 121.9%, +13.8%, 0.047 |

What it says:

- **The four are worth 13% to 15% together, and no one of them more than 6%.** They add up,
  roughly: none hides another's gain, and none needs another to give its own.
- **Each scene's milestone came at the same cycle with every set,** and its pictures per second
  were the same.
- **The frames through the run see what the last frame didn't.** GT4's last frame is the
  playable machine's with every set, and the old score called each "ok"; with `unpack`, the
  frame 7 seconds in differs, in the road below the horizon and nowhere else, and no frame
  before or after it does. FFX's ruins has the same in its fourth second. That's a frame caught
  while the game was drawing it, a different part done: drawing lands at a different moment
  within a frame, and the game goes on as it did. A change that lasted, as GT4's race starting
  15 seconds early would, shows as a high mean; these are 0.002 to 0.004.
- **So the worst frame alone isn't the score to judge by.** A worst of 0.05 with a mean under
  0.005 is a moment inside one frame; a mean that rises is the game doing something else.

**The span, 2026-11-28** (`RealtimeLicences::vif1_span_cycles`, 1,024 cycles; granularity.md,
C7, stage 4): VIF1 and VU1 run across programs in one event, each program whole at
its MSCAL. With the other four: SotC 57.4% to 60.7%, FFX's ruins 121.8% to 126.6%, GT4 as it
was; frames within 0.000 of the playable machine's in SotC, and the same in the other two.

**The EE's waiting made cheap, 2026-11-29** (`RealtimeLicences::call_polls` and
`spinning_threads`; `polls` and `idle` to `--licences`; overlap.md has how they were found).

- **Poll loops that ask through a call** (`find_ee_call_poll_loop`). The playable machine skips
  a loop that only reads a status register until something can change it. Realtime also skips
  one whose read is in a short routine it calls: a routine with no calls or stores of its
  own, that only loads, does integer arithmetic and branches forward, and returns to a branch
  that goes back to the call. It's a licence and not the playable machine's because where
  such a loop leaves depends, by a few cycles, on where a pass was when the wait ended, and
  the playable machine's frame of SotC shows it.
- **A thread that only spins on system calls isn't run** (`EeSpinningThread`). A thread making
  the same system calls from the same places with every general register the same, four
  turns running, all of them GetThreadId, WaitSema, PollSema or SignalSema, with no interrupt
  taken meanwhile, is stopped at its next call until an interrupt, and then run until it's
  seen to spin again. What it gives up: anything such a thread counts in memory, as SotC's
  idle thread counts its turns to read the clock every millionth.

With the other five, SotC: with neither 60.0% of real speed; `polls` alone 59.6%, 2 million
loops skipped, worst frame 0.006; `idle` alone 63.1%, the game's system calls 11 million to
1.2 million, worst frame 0.001; both 63.8%, worst frame 0.001. The other seven scenes as they
were: no thread is found spinning in any, and their frames are as before. The outcomes in
`check-system` are the playable machine's.

**VU1's outer products with the host's floats, 2026-11-29** (`RealtimeLicences::
fast_outer_products`, `use_fast_outer_products()`; `outer` to `--licences`). Without exact
floats the VUs' arithmetic is done with the host's, in the interpreter and in compiled code
alike, all but OPMULA and OPMSUB, the two halves of a cross product, which were still done
exactly, in C++, called out of the compiled code. In Gran Turismo 4 that was a seventh of what
the graphics side does while it holds the EE (speed.md, "Looking again"). Realtime now does
them as it does the rest: one multiply of the two registers' lanes in turn, with the same
flags. The interpreter and the compiled code are held to each other on it by the test that
holds them on the rest.

It's a licence and not the playable machine's because its bits aren't the exact ones: random
operands differ in a last place, a zero's sign, or the largest value. In the scenes it shows
only in SotC's last frame, whose hash changes and whose pictures don't (0.000).

| Realtime | The graphics side before | After | The run before | After |
|---|---|---|---|---|
| Gran Turismo 4 | 1.00 | 0.92 | 1.45 | 1.38, 72.3% of real speed |
| FFX's ruins | 0.40 | 0.35 | 0.79 | 0.73 |
| FFX's film | 0.29 | 0.25 | 0.75 | 0.72 |
| Katamari | 0.48 | 0.44 | 0.63 | 0.59 |
| Shadow of the Colossus | 1.12 | 1.12 | 1.32 | 1.32 |

**A list in flight, 2026-11-30** (`RealtimeLicences::overlap`, `machine/overlap.h`; `overlap`
to `--licences`). The first stage of [overlap.md](overlap.md), which has the design, what it
gives up and its figures: a frame's list on channel 1 has its end and the GS's FINISH told by
rule, as long after its start as the last list's came, and the graphics side and the GS don't
hold the EE back meanwhile. Only a game that sends a frame as one long list of a steady length
flies: Shadow of the Colossus, 1.22 to 1.19, and Katamari Damacy, 0.56 to 0.47. The other
six scenes fly nothing and are as they were.

**VU1's flags only where a test reads them, 2026-11-30** (`RealtimeLicences::lazy_vu_flags`,
`use_lazy_vu_flags()`; `flags` to `--licences`). Every arithmetic instruction a VU1 program
runs made its four flags a lane, MAC, and the status with its sticky bits: a compare with
zero, two for overflow, three or four for underflow, a narrowing and a store, for one add or
multiply. Programs test few of them.

*Bounded first, crudely* (`experiments/2026-11-30/vu-flags-bound.diff`, `PS2EMU_NO_VU_FLAGS`):
with none made at all, SotC's graphics side goes from 1.07 host seconds a guest second to
0.86 and its frames stay within 0.002; Gran Turismo 4's from 0.81 to 0.71, and it draws
wrongly (0.138), as its programs clip by them.

*The licence.* The VU's JIT already knew which pairs' flags a test can read: a test reads the
pair four cycles back, so only pairs with a test within four after them, or within four of
the block's end where one may follow, are written to the flags' history. With the licence, a
compiled arithmetic instruction makes flags only if such an entry holds them: its own pair's,
or a later pair's before the next arithmetic instruction; and a block's last always does. So
MAC and the status's own four bits are what they'd be at every test and at every block's
end. What's given up is the status's sticky bits, which gather only the flags that were made,
and so what FSAND, FSEQ and FSOR see of them. VU1 only: see below.

A test holds compiled programs with the licence to the interpreter on random programs, tests
of MAC among them: every register, MAC, the cycle and memory the same, and the status but for
its sticky bits; tests of the status are left out of those programs.

| Realtime | The graphics side before | After | The run before | After |
|---|---|---|---|---|
| Shadow of the Colossus | 1.04 | 0.93 | 1.27 | 1.22, 81.7% of real speed |
| Gran Turismo 4 | 0.81 | 0.77 | 1.34 | 1.29, 77.3% |
| FFX's ruins | 0.29 | 0.25 | 0.70 | 0.68 |
| FFX's film | 0.20 | 0.18 | 0.68 | 0.67 |
| Katamari | 0.43 | 0.41 | 0.58 | 0.56 |

Every frame of every scene is the one it was without the licence, hash for hash. A tenth off
the graphics side in SotC, where it was the last stage over 1.00, a seventh in FFX's ruins, a
twentieth in Gran Turismo 4.

*Not VU0's.* The first build took VU0's programs too, and Katamari Damacy's EE then did 62%
more work for the same frames: 117 million instructions in blocks for 72 million, and 0.67
million idle loops skipped for 1.12 million. The EE reads VU0's status after a program, sticky
bits and all, and without them that game takes a longer way to the same picture. VU1's status
is read by its own programs' tests alone, short of VU0 reaching it through its data.

**The FPU's branches compiled, 2026-11-30: a licence for an hour.** Compiled as the other
branches are, BC1F, BC1T and their likely forms compute the same and are charged a few cycles
otherwise, which moved the playable machine's last frame of SotC to the same view a moment
apart, and no other frame. They went in as a licence, `branches`, and Naomi had the playable
machine compile them too and its frame recorded again, so there's no licence now
(speed.md, "The EE's stage in Gran Turismo 4").

## Bounds taken

**VU1's programs taking no guest time** (`experiments/2026-11-26/vu1-instant-switch.diff`:
a program run to its end in one burst, its next event a cycle later, PATH1 reading at once),
threaded, of real speed, the exact machine against the switch:

| Scene | Lookahead | Exact | VU1 instant |
|---|---|---|---|
| SotC | 8,192 | 44.6% | 29.8% |
| SotC | 65,536 | 47.7% (59.9 pictures/s) | 31.0% |
| SotC | 262,144 | 69.5% (47.8 pictures/s) | 46.5% |
| GT4 | 8,192 | 47.0% | 46.8% (frame unchanged) |
| GT4 | 65,536 | 63.3% (57.2 pictures/s) | 51.2% |
| GT4 | 262,144 | 169% (16.4 pictures/s) | 145% |

VU1 taking no guest time made SotC a third slower: the host does the same work, and the EE,
no longer waiting in guest time, meets the graphics domain's other points of contact (its status
reads, VIF1's DMA finishing) sooner and more often. What couples the two is the lookahead: the EE
can't be more than one ahead of the graphics domain, and every read it makes there waits for it.
Licence 1 as first put can't overlap them; it would take the EE's view of the graphics side moved
apart from it: VIF1's DMA done on the EE's side once its data is taken, and the graphics side's
registers read as they stood a fixed lag earlier, so that the graphics domain can fall behind by
that lag, deterministically. That's a change to where the domains meet, to be designed on its own.

**The lookahead** (licence 3) is a lever with no new code: at 65,536 EE cycles, SotC 7% faster with
its pictures per second the same, GT4 35% faster with 57.2 pictures a second rather than 60; at
262,144 both games slow down in guest time, which the speed doesn't show.

**A lag on what the graphics side sends the EE** (`experiments/2026-11-26/graphics-lag-switch.diff`:
its messages to the EE that many cycles late, the channels into it as long), threaded:

| Scene | Lag | Speed | Pictures/s |
|---|---|---|---|
| SotC | none | 44.0% | 59.9 |
| SotC | 65,536 | 44.1% | 59.9 |
| SotC | 262,144 | 55.5% | 47.8 |
| SotC | 1,048,576 | 72.8% | 18.7 |
| GT4 | none | 46.6% | 60.0 |
| GT4 | 65,536 | 64.7% | 57.2 |
| GT4 | 262,144 | 164% | 16.3 |

The games wait each frame for what the graphics side signals, VIF1's DMA finishing, its
interrupts, the GS's, so a lag on the signals slows them in guest time by as much: not a gain.
What PCSX2's MTVU does instead is give the EE its signals at once and do the work behind them later,
the EE waiting only where it needs a drawing's result. Deterministic, that would make VIF1, VU1
and PATH1 a pipeline the EE feeds, with VIF1's interrupts and DMA's end known on the EE's side.

**What that could give at most.** The EE's guest time in 20 seconds on one thread: SotC 48% game
work, 7% polling (VIF1's DMA, 0x10009000, the most, 1.6%), 45% idle, asleep until an interrupt;
GT4 31%, 8% and 61%. Sleeping costs the host next to nothing, and threaded the two sides' host work
mostly overlaps already: the EE's thread busy 65% of the time and the graphics domain's 81% in
SotC, 61% and 71% in GT4. Perfect overlap would cut a run to the busiest thread's work: SotC about
55% of real speed rather than 45%, GT4 about 66% rather than 47%. A ceiling of 20% to 40%, for the
largest change to the machine since its domains, and not real time, which needs each side's own
work about halved. Not designed further for now.

**The game's poll answered early, by a fixed rule** (2026-11-28; the first of speed.md's
directions, and licence 1 as the paragraph above leaves it). Bounded from the realtime machine's
own runs, all four licences taken, with nothing built: `--stats` gives the host time each
domain's thread spent running, apart from its waits for the others, over 20 seconds of the
guest's.

| | SotC | GT4 |
|---|---|---|
| The run | 34.9 s, 57.3% | 34.0 s, 58.8% |
| The EE's thread running | 25.4 s | 21.7 s |
| The graphics domain's running | 25.5 s | 20.6 s |
| The GS's running | 9.7 s | 14.6 s |
| The EE held by the others | 9.0 s | 11.7 s |
| The graphics domain waiting for the EE | 8.8 s | 12.8 s |
| **With neither waiting for the other** | **25.5 s, 78%** | **21.7 s, 92%** |

- **The ceiling is the busier thread.** Were the EE never held by the graphics side, and the
  graphics side never without work while the EE had more to send, a run would take what the
  busier of the two takes: 78% of real speed in SotC and 92% in GT4, from 57% and 59%. No
  licence bounded before comes near that.
- **It's a ceiling, and a soft one both ways.** Below it: the graphics side can't start on what
  the EE hasn't sent, so a queue between them smooths the work but doesn't make it even. Above
  it: the EE's 25.4 and 21.7 seconds include its waiting loops, which an early answer ends. In
  SotC 99 million of them read a DMAC register in those 20 seconds; what they cost isn't
  measured.
- **Alone it doesn't reach real time in SotC,** whose graphics domain takes 25.5 seconds for
  20 of the guest's. With the bulk graphics executor, whose bound is on that side's work, it
  might: the two multiply, where each licence so far has added.
- **Where the two sides meet is the DMAC, not the status registers.** In 20 seconds SotC's EE
  reads the graphics domain's registers 8,153 times and GT4's 296,619 times: nothing. What
  holds the EE is channel 1, which is the EE's own and can't finish a transfer before VIF1 has
  taken it, and VIF1 can't take it while VU1 runs: 3.06 billion of SotC's 5.9 billion cycles,
  and 1.59 billion of GT4's (`experiments/README.md`, the overlap probe). So the answer to give
  early is the transfer's end.
- **Why the two tries before went the other way.** VU1 taking no guest time left the lookahead
  between the domains, and the EE met the graphics side more often; a lag on the graphics
  side's signals made the games wait longer. This is neither: the EE's side of the transfer
  ends by a rule of its own, at the rate an unhindered VIF1 would take it, and the graphics
  side works through what was sent behind it, with nothing to say to the EE about it.

**What it would need,** each to be counted before any of it is built:

1. *Counted, below.* What comes back from the graphics side that a game acts on, and how
   often: VIF1's and VU1's interrupts, the GS's FINISH and SIGNAL from packets VU1 sent, reads
   of VU1's memory or of VIF1's registers after a transfer. Each is either given a fixed lag
   or makes the EE wait, and a game that waits on one each frame gets that lag each frame.
2. How far behind the graphics side falls, in guest time, at the worst: a picture shown before
   its drawing has arrived is the divergence this licence would have, and the score built in
   step 3 measures it.
3. The clock: the EE may now pass the graphics domain by more than the lookahead, which no
   domain may do today. One pair of domains, one direction, by a stated amount.

**What comes back, counted** (`experiments/2026-11-28/back-to-the-ee-probe.diff`; realtime, 20
guest seconds, for each of the game's own frames):

| | SotC | GT4 |
|---|---|---|
| The game's frames a second | 41.7 | 60 |
| Channel 1's transfers (to VIF1) | 1 | 1 |
| Reads of channel 1's CHCR | 116,000 | 2 |
| Channel 2's transfers (to the GIF) | 1 | 82 |
| VIF1's interrupts | none | 81 |
| The GS's interrupts, all FINISH | 1 | none |
| Reads of VIF1's registers | 3 | 163 |
| Reads of the GIF's, and of VU1 through COP2 | 6 | 2 |

The two games wait in different ways, and neither waits on what a fixed lag could answer.

- **SotC sends a frame as one transfer and does nothing until it ends.** It reads channel 1's
  CHCR 97 million times in the 20 seconds, then takes one FINISH, and only then begins the next
  frame. So the game is serial by its own code: of the run's 34.9 seconds the graphics side
  works 25.5 while the EE spins, and the EE works about 9.4 while the graphics side has
  nothing. Told early that the transfer had ended, the EE would go straight to waiting for
  FINISH, which is the GS saying the drawing is done.
- **GT4 is stopped by VIF1 81 times a frame.** Its list holds VIF codes with the interrupt
  bit; at each, VIF1 stalls, the EE's handler reads VIF1's CODE and STAT, sends a transfer to
  the GIF on channel 2 and lets VIF1 go. It polls nothing. The EE does its own work meanwhile,
  as on a console, and what holds it here is the lookahead: while the graphics side is busy it
  runs slower than the EE, and the EE may not pass it, as the next interrupt could come at any
  cycle.
- **What comes back is a time, not a fact.** In both, the EE needs to know when the graphics
  side reached a point: the list's end and the drawing's, once a frame, or a mark in the list,
  81 times. That time depends on how long VU1's programs ran, so no rule on the EE's side
  gives it; a fixed lag in its place changes each frame's length, which the tries before
  showed as fewer pictures a second.

**So the bound above stands for a different licence than the one meant.** 78% and 92% are
what overlap would give; a fixed rule can't give overlap, since the EE's next step waits on a
time only the graphics side's work yields. What could:

- **A time guessed from the frame before.** The list's end, or each mark, taken to come as
  long after its start as the same point did last frame, which is known by then if the
  graphics side is at most a frame behind. Deterministic, as the guess is made of guest times
  alone. Each frame's length would be the last one's, and a picture would be shown a frame
  after its list was sent. SotC needs one such time a frame; GT4 needs 81, at marks that
  would have to be matched from frame to frame.
- **Running ahead and going back** (speed.md's second direction): the same guess, checked
  when the true time is known, and the EE rewound if it mattered. Exact, and dearer.
- **The graphics side's own work,** which is the other factor in either. With the game
  serial, SotC reaches real speed only if the graphics side's 25.5 seconds become 10.6, which
  is 2.4 times; overlapped by a frame, 1.3 times would do.

**A time guessed from the frame before: how wrong it would be**
(`experiments/2026-11-28/transfer-times-probe.diff`, `experiments/models/transfer_lengths.py`;
realtime, 20 guest seconds; EE cycles, of which a field is 4,915,200):

| | SotC | GT4 |
|---|---|---|
| Transfers to VIF1 | 832 | 1,198 |
| A transfer's length, on average | 3.71 million, 0.75 of a field | 2.09 million, 0.43 |
| From one start to the next | 1.44 fields | 1.00 |
| Its length against the one before: median | 12,600 (0.33%) | 6,700 (0.37%) |
| 9 in 10 within | 42,500 (1.2%) | 82,000 (2.7%) |
| 99 in 100 within | 84,800 | 185,000 |
| The worst | 1.86 million | 389,000 |
| VIF1's interrupts in a transfer | none | 29 to 85 |
| Frames with as many as the one before | | 927 of 1,197 |
| An interrupt's gap from the last, against the frame before's: median | | 0 |
| 9 in 10 within | | 780 |
| 99 in 100 within | | 7,750 |

- **A frame is very like the one before.** Half the time the guess for the list's end would be
  within a third of a percent, 13,000 cycles, which is less than the lookahead the realtime
  machine already runs with (16,384). GT4's marks repeat better still: the gap from one of
  VIF1's interrupts to the next is the same to the cycle as a frame before in more than half
  of them, since the same program runs on the same amount of data.
- **The tail is where it would show.** One frame in a hundred is out by 85,000 cycles in SotC,
  about a fiftieth of a field, and the worst, where the scene changes, by a third of a field.
  GT4 has a different number of marks from the frame before in 270 frames of 1,197, and for
  those there's no guess to make from position alone.
- **SotC's frames are one field or two, 1.44 on average,** so the game is already missing
  vblanks by a margin that the transfer's length decides. A guess a fiftieth of a field out
  will sometimes move a frame from one side of a vblank to the other, which changes that
  frame's length by a whole field. How often is the next thing to count, and it's the
  divergence this licence would have.

**The guess tried on the game, 2026-11-28** (`experiments/2026-11-28/guessed-end-switch.diff`).
SotC's frame, from the probe's times: at a vblank the game sends a small transfer to the GIF
and, 10,000 cycles on, the frame's list to VIF1; FINISH comes 360,000 cycles into it, from
the list's start; the list ends about 3 million cycles in, and the game spins till then; then
it works on the next frame and waits for a vblank, the next or the one after.

With channel 1's CHCR made to read as if each transfer took as long as the one before, and
nothing else changed, 20 guest seconds, realtime:

| | As it is | With the guess |
|---|---|---|
| The game's frames | 833 | 833 |
| Of one field, and of two | 467, 365 | 467, 365 |
| Frames whose length in fields differs | | none |
| The most any frame's start moves | | 1,638 cycles |
| Pictures a second | 59.9 | 59.9 |
| Frames against the playable machine's: worst, mean | 0.000, 0.000 | 0.002, 0.000 |
| Transfers still going at their guessed end | | 380 of 831 |

- **The guess moves nothing the game does.** Not one frame of 832 changes its length, though
  the guess is 13,000 cycles out half the time and 1.9 million once, and 380 times the EE
  goes on while VIF1 is still working. A frame's length is decided by the game's own work
  after the list, which ends a third of a field or more before the vblank it waits for: the
  list's end is 1.8 million cycles before the next vblank at the median, and within 20,000 of
  it once in a hundred.
- **So the count that could have ruled the idea out doesn't.** One scene, 20 seconds; scene
  changes are in it, and a fight isn't.
- **A long lookahead can't stand in for the overlap,** which was tried next as the cheap way
  to see it: at 262,144 cycles and more the game makes 480 frames or fewer whether or not the
  guess is on. The lookahead lags both ways, so the list reaches VIF1 late and what VIF1 has
  taken is heard of late, and a transfer that takes 3 million cycles takes 21 million at a
  lookahead of a million; the guess, made from the lengths the EE sees, inherits that. The
  overlap needs one direction only: the EE's data to the graphics side as prompt as now, and
  the graphics side free to fall behind, with nothing it sends the EE needed sooner than a
  frame later.

**What's left before it can be measured** is designed in [overlap.md](overlap.md). The nine
reads a frame turned out to be idle checks just after a vblank, when the graphics side has
long been idle: they're where the two sides join, and stay. What the EE must be given by rule
is the list's end and the GS's FINISH, and the clock already lets a follower that sends the
leader nothing fall behind it.

## Beyond settings

Every licence was at first a setting on the playable machine, and settings can only turn its
fine grain, not replace it. (Since then the span, VU1's flags and the list in flight have each
added a path of their own.) [granularity.md](granularity.md) has the ideas for going coarser:
granularity as a setting of the one machine, with the playable machine a tuned midpoint between
the reference and realtime; shortcuts that stay exact; and second paths held to the first as the
JIT is to the interpreter.

## Licences taken

All ten, as `RealtimeLicences` in `src/machine/ps2.h` holds them, with where each is written
up. The first two are described in full below the table, as they were when they were the
only ones; the rest are under "Divergence" and "Bounds taken" above, in the order taken.

| `--licences` | Since | What it does | What it gives up | Written up |
|---|---|---|---|---|
| `lookahead` | 2026-11-26 | Domains hear from each other within 16,384 EE cycles, not 8,192 | Promptness between domains; Shadow of the Colossus's frame by 0.000 | Below |
| `steps` | 2026-11-26 | Coarser steps for VIF1, VU1's bursts, PATH1, the GIF and the DMAC | When within an event each item moves | Below, and [granularity.md](granularity.md), A1 |
| `path1` | 2026-11-26 | PATH1 straight into the GIF, its packet read whole at the XGKICK | The packet's pace through the GIF | granularity.md, C7 |
| `unpack` | 2026-11-27 | VIF1's UNPACKs in bulk, the DMA's feed untimed | Which part of a frame is drawn at a given moment (Gran Turismo 4, one frame by 0.034) | granularity.md, C7 |
| `span` | 2026-11-28 | VIF1 and VU1 in spans of 1,024 cycles | Their order within a span | "The span", above |
| `polls` | 2026-11-29 | Poll loops that ask through a call skipped | The loop's own cycles | "The EE's waiting made cheap", above |
| `idle` | 2026-11-29 | A thread that only spins on system calls not run | That thread's cycles | The same |
| `outer` | 2026-11-29 | VU1's outer products with the host's floats | Their last bits; Shadow of the Colossus's frame by 0.000 | "VU1's outer products", above |
| `flags` | 2026-11-30 | VU1's flags made only where a test can read them | The status's sticky bits, which gather only the flags made | "VU1's flags only where a test reads them", above |
| `overlap` | 2026-11-30 | A frame's list in flight, its end and FINISH told by rule | The end's time, which is the last list's and not this one's | "A list in flight", above, and [overlap.md](overlap.md) |

**3. The lookahead, 16,384 EE cycles rather than 8,192** (`RealtimeLicences::lookahead`; a
`--lookahead` given stands). Swept over every scene, threaded, of real speed, frames against the
playable machine's:

| Scene | 8,192 | 16,384 | 32,768 | 65,536 |
|---|---|---|---|---|
| SotC | 44.5% | 45.8% | 47.4% | 47.6% |
| GT4 | 46.9% | 47.5% | 47.5% (race 15 s early) | 62.2% (57.2 pictures/s) |
| FFX's ruins | 94.8% | 98.3% | 98.1% | 96.4% |
| FFX's film | 104.3% | 107.6% | 108.3% | 105.9% |
| Katamari | 113.8% | 116.8% | 116.6% | 117.2% |
| Tekken Tag | 116.9% | 120.9% | 122.5% | 120.9% |

At 32,768 the speed and the pictures per second looked well, but GT4's race clock read 16.25 s
where the playable machine's read 0.8, and the car had left the track: the race began 15 s
earlier, so the recipe's input met another moment of it. Only the frame showed it, which is why
the benchmark now scores a realtime frame against the playable one. At 16,384, against the
playable machine's runs of the same session: Sonic +11%, Disgaea +9%, Katamari +3.4%, Tekken Tag
+3.0%, FFX's film +2.3%, its ruins +2.0% (to 97.2%), SotC +1.8%, GT4 +1.7%; every frame the
same but SotC's, which differs by an unlikeness of 0.000; `check-system`'s outcomes the same,
within the tolerance. Below the exact machines' 5% where it matters most, it's kept as one
setting with next to no divergence, by the rule above.

**A1. Coarser steps** (`RealtimeLicences::granularity`, granularity.md): VIF1 512 words an event
rather than 32, VU1 caught up to it once an event rather than each word, VU1's bursts 4,096 cycles
rather than 128, PATH1 64 quadwords an event rather than 8, the GIF 128 rather than 16, the DMAC 64
rather than 16; measured realtime's way with `--quanta`. Against the playable machine's runs of the
same session, with the lookahead: SotC 44.3% to 51.2%, GT4 46.9% to 55.7%, FFX's ruins 95.8% to
102.9%, its film 104.6% to 113.9%, Katamari 112.5% to 126.6%, Tekken Tag 113.1% to 128.5%,
Sonic +13%, Disgaea +14%; every frame the playable machine's but SotC's, unlikeness 0.000; each
game's pictures per second and check-system's outcomes as they were. One by one, on SotC, each
gave 1% to 4% (VIF1's 2%, the catch-up's 4%, VU1's bursts 2%, PATH1's 2%, the GIF's none, the
DMAC's 4%). Making the steps settings cost the playable machine about 2% (Tekken Tag 119.6% to
117.5%), as they're no longer constants. What's left of the machinery is paid by the item, not the
event: a message for each GS register written, a callback for each quadword pushed, VIF1's and
the GIF's loops a word or quadword at a time (granularity.md, A2).

## Saved states

States move between the reference and the playable machine now. Between those and realtime they'd
be good to have and may not be possible: a realtime state may hold VU1 mid-program while the EE
is past it, which neither of the others can be in. States saved in realtime load in realtime;
what crosses, and how, is settled per licence, if it can be.

## Building it

- `make_realtime()` beside `make_reference()` and `make_playable()` in `src/machine`, starting as
  the playable machine with no licences, so that its runs are the playable machine's exactly.
- Each licence a setting it passes to the devices it changes, as `PlayableSettings` does now, so
  the playable machine's code paths stay as they are and are still the ones checked.
- `scripts/benchmark --realtime`, and a realtime column in `check-system`'s outcome checks, so
  every licence is measured in the same places as everything else.

## First

1. With realtime the playable machine exactly (no licences), the benchmark and outcomes run in it,
   to have the measuring in place before anything is loosened. *Done 2026-11-26:*
   `make_realtime()` and `RealtimeSettings` (`src/machine/ps2.h`), `--realtime`,
   `scripts/benchmark --realtime` (frames compared, "differs" reported, not refused) and
   `check-system`'s `menu-play=realtime` and `disc-dvd-play=realtime`. Every scene's frame and
   speed are the playable machine's.
2. Bound licence 1: SotC and GT4 with VU1 crudely decoupled, frames be what they may, to see the
   speed it could give. If it's large, design it properly, deterministic, as the first licence.

## Open

- Whether realtime may differ in outcomes at all, or only in pictures and timing.
- How states cross between machines, if they can.
- Whether realtime becomes the default for playing, later, once its divergence is known.
