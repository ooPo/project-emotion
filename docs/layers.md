# Three layers

What the project is building, and the rules each part follows. This was written on 2026-11-18,
after the EE's timing was built into the JIT exactly (69c54c9, d81a800). It worked, but the JIT
ran four times slower, and the code got harder to follow with each step. That's the sign of a
rule that no longer fits. The rule was that every engine must match the interpreter cycle for
cycle. This document replaces it.

[architecture.md](architecture.md) has the design as built, and [rethinking-time.md](history/rethinking-time.md)
has the work on time that led here. [realtime-mode.md](realtime-mode.md) (2026-11-26) adds a third
machine beside the two, looser on purpose, held to them by measuring how far it moves, and
[granularity.md](granularity.md) how the three could be one machine at three grains. The order of work below was done the same day, and "What's
open" at the end has what remains.

**In short, as built:** `--reference` is the reference: two domains on one thread, the IOP's
and the EE's with every other unit, the IOP's messages arriving a fixed latency late, the
interpreters, the EE's measured timing (`ee_timing.h`), exact floats, the software GS and a
console's disc timing. Everything else is the playable emulator: four domains on threads, the
JITs, block costs, fast floats, the GPU and poll skipping. `check-system` and `scripts/outcomes`
hold the playable emulator to the reference by what games do, saved states move between them,
and recipes of input wait for what the game does, so that they work in either.

## What the project is for

1. **Documentation of the PS2,** verified on a real console: how each unit behaves and how long
   it takes, measured by probes, written up in the hardware docs.
2. **A reference implementation:** software that does what the documentation says. It doesn't
   need to run at real speed.
3. **A playable emulator,** built on the reference. It's fast because it takes shortcuts the
   reference shows are safe.

Each layer rests on the one before. The console is the authority for the documentation, the
documentation for the reference, and the reference for the playable emulator.

## The guiding rule: simple first

A simpler solution is usually the better one: easier to read, to check and to change. The
interpreter is the model. It's slow, but anyone can read it and see what the PS2 does.

Complexity has to earn its place, and the place it earns is in the playable layer, not the
reference. When a change makes the reference harder to read for the sake of speed, it's in the
wrong layer.

## The reference

The interpreters, the devices and the measured timing, written to be read.

- **It's as accurate as we know how to make it.** Every timing the console measured, such as the
  EE's dual issue, caches and bus or VU1's pipeline, is charged here.
- **It has one thread, and a run depends only on the guest.** Every unit but the IOP is in the
  EE's domain, where each runs in order of its local time and a message arrives when it was sent.
  The IOP is a second domain (`Ps2Layout::Reference`): it never runs past the EE, what the EE does
  there happens with the IOP standing at the EE's time, and what the IOP sends the EE arrives a
  fixed latency later, `reference_latency`, 512 EE cycles, which the SIF's round trips can't
  tell from anything shorter. The
  only threads are the software GS's drawing, which changes nothing it computes.
- **It has no speed machinery.** It has no JIT hooks, fast-page tables, poll skipping, cached
  status reads or anything else whose only purpose is speed. Idle skipping is the exception,
  kept because it's no less true than running the loop ("Skipping, measured", below).
- **It's what the console is compared with.** Its answers are the emulator's answers in
  [accuracy-status.md](accuracy-status.md): the probes run on it.
- **It's deterministic.** The same inputs give the same run, cycle for cycle.

Its speed matters only as far as testing needs it. A census or a probe has to finish in
reasonable time, so the reference can be made faster by plain means, such as better data
structures or less work done twice, but not by shortcuts that change what it computes.

## The playable emulator

The same devices and the same state, with faster engines and shortcuts swapped in.

- **Engines:** the EE JIT, the VU JIT, the GS on the GPU, and faster paths later.
- **Time:** the leader-and-follower clock with its lookahead, threads, and cheaper timing models.
- **Shortcuts:** idle skipping, status reads answered from a recent read, and HLE where it pays.

It's held to the reference by outcomes, not by its path. It's "accurate enough" when a game does
the same things: it reaches the same places, shows the same pictures and gets the same answers
from the hardware. How many cycles it took to get there, or which instructions ran in which
order inside a block, doesn't have to match.

## Exact work, approximate time

The rule that divides what may differ from what may not:

- **The work is exact.** Given the same inputs, a fast engine computes the same results as the
  reference: the same registers, the same memory, the same VRAM. A JIT that gets an instruction's
  result wrong is broken, however fast it is.
- **The time may be approximate.** A fast engine may charge a cheaper estimate of how long work
  takes, such as one cost per block worked out when it's compiled, or a cost per memory region in
  place of a cache. It may also synchronise less often, or skip idle time.
- **HLE is one exception to the work rule,** and it's bounded. It replaces work with the same
  effect at an interface the guest can see, such as an IOP module's RPC replies. What crosses that
  interface must be what the reference would send.
- **Fast floats are the other.** The vector units' arithmetic may use the host's SIMD, with the
  PS2's clamping and rounding toward zero. Their results may differ from the exact floats in the
  last place, with the same zero and sign flags, and underflow flagged where non-zero operands
  give zero but not for an exact cancellation (discoveries.md). The last place of a quotient or
  a root is one of them: a console's divider steps to it, the result cut or one more, and the
  stepping costs some twenty times the division, so fast floats take the result cut
  (`ps2_float::Divider`, since 2026-12-06). The EE's own FPU steps in both machines. The reference always uses the
  exact floats. `vu_arithmetic_test` holds the fast floats to that bound, and tests that require
  the same work of two engines, such as a JIT against the interpreter, also run with exact floats.
  `--exact-floats` rules floats out when a game goes wrong. Where a game could notice, such as a
  comparison that flips, the outcome checks below are what catch it.

Timing is where games are sensitive, so "approximate" still has limits. A fast path's timing
must stay on the same side of every race a game depends on. In practice that means:

- Waits that games poll for, such as DMA ends, VIF and GIF status and the SIF, stay close to the
  reference's.
- An estimate is fitted to the reference's own timing on real code, not chosen by hand. A block's
  cost comes from the same rules as the reference's, applied once.
- Every shortcut can be turned off, so when a game goes wrong the shortcuts can be ruled out one by
  one.

## How the playable emulator is checked

- **Engine tests.** A fast engine runs the same programs as the reference and must end with the
  same registers and memory. Cycle counts aren't compared. The random programs in `jit_test`
  do this, with the JIT charging one cycle an instruction (`--unit-costs`) so that its runs line
  up with the interpreter's; `check-system`'s `=interp` checks do the same over whole boots.
- **Unit tests.** Captured streams, such as VIF1's data, GIF packets and VU programs, go through
  both layers' units, and the memory and VRAM that result must be identical.
- **Game milestones.** A game run in both layers must reach the same milestones in about the same
  guest time: console lines, and the first read of each file on the disc, such as a film's or a
  level's. "About the same" is a tolerance, chosen per game. `check-system`'s `~ref` checks and
  `scripts/outcomes` do this (step 5).
- **Pictures at milestones.** A picture taken a set time after a milestone should show the same
  scene, by `scripts/outcome.py`'s blurred likeness. An exact hash is kept only where the timing
  is exact, and a scene a moment along is a pass, not a change to check by eye.
- **Determinism.** The playable emulator is still deterministic for a given set of settings. The
  same run gives the same result on any number of threads, as now, so its own tests can keep exact
  hashes against its own previous runs.

## Shared state

Both layers use the same state structs, `EeState` and the rest, and the same saved states. So a
run can go fast to a scene and continue in the reference (`play --from <checkpoint>
--reference`), or a game can be played to a point and the reference can take over to look
closely. The fast layer's extra state, such as compiled blocks, fast-page tables and a JIT's
caches, isn't saved; it's rebuilt from the guest's state (step 6).

## What this changed

As planned when this was written, and done in the order of work below:

- **The EE JIT's timing.** The per-instruction timing calls of 69c54c9 and d81a800 came out.
  The JIT charges each block a cost worked out once from `ee_timing.h`'s rules when the block is
  compiled. The interpreter's timing is the reference's.
- **VU1's compiled code** went back to running whole programs, rather than stopping where the
  interpreter's bursts end (9dc96e8). The interpreter keeps exact bursts.
- **The clock.** The lookahead, threads and cached status reads are the playable layer's. The
  reference was the present scheduler with one domain; since step 9 it's two, the IOP's
  messages arriving a fixed latency late, with no cached status reads.
- **The tests.** `check-system` keeps exact hashes for each layout, the reference's among them,
  and holds the playable runs to the reference's by milestones and pictures.
- **The census** runs on the playable layer: it records which features games use, and the work
  is exact there.

## The audit

The code as of c7b6c01, against the rules above, before the order of work. It's kept as the
record of where things stood; the table's first, fourth, fifth and sixth rows are gone, and poll
skipping is `EePollSkip`.

**The reference is nearly there already.** `MachineBuilder` connects devices in the same domain
directly, and with one domain there's no clock at all: no lookahead, no messages, no waits for
another domain and no polled registers answering from a recent read. `make_ps2` always builds
four domains. Put every device in domain 0 and it needs two one-line fixes: `set_latency` must
do nothing without a clock, and the SIF's IOP side must find its scheduler as domain 0. With
those, the BIOS menu gives the same picture as four domains (`0x6a2b332cfcf73add`), in 39 s
against 31 s on one thread. That was `Ps2Layout::One`, behind `--reference` (step 1 below),
until step 9 gave the IOP a domain of its own.

**What sits in shared code that belongs to the playable layer:**

| Where | What | Size |
|---|---|---|
| `ee_interpreter.*` | The JIT's way in: `timed_issue`, `timed_retire`, `timed_retire_fetched`, `execute_fetched`, the budget the compiled code checks | About 150 lines |
| `ee_interpreter.*`, `ee_poll_loop.*` | Skipping idle loops and poll loops, with the remote read counts and the answers it remembers | About 450 lines |
| `iop.*` | Skipping the IOP's idle loops | About 30 lines |
| `ee_interpreter.*`, `ee_cost_model.h` | The cost model of c53cecd, which `ee_timing.h` has replaced, and its report at exit | About 300 lines |
| `ee_jit.*` | Timing each compiled instruction (69c54c9, d81a800) | About 250 lines |
| `vu_core.cpp`, `vu_jit.*` | Compiled VU code stopping where the interpreter's bursts end (9dc96e8) | Small |
| `app/main.cpp` (now `app/options.cpp`) | `--threaded`, `--lookahead`, `--jit`, `--timed-ee`, `--exact-floats`, `--instant-disc`, `--software-gs`: each picked separately, with no name for the reference | |

**The EE interpreter has three kinds of timing.** One is the waits of 7364f05, charged by
region: register reads, uncached loads, and HI and LO. The second is `ee_timing.h`, behind
`--timed-ee`, and the third is the cost model, which only reports. The reference needs only
`ee_timing.h`. The waits by region are exactly the cheap model the playable layer wants, for the
code the JIT hands back to the interpreter. The cost model can go.

**What already fits.** The GS has the software renderer as its reference and the GPU as an
engine that's exact in its work. The VU's fast floats are a playable-layer engine in all but
name. They're within the last place of the exact floats, not equal to them, so they're a stated
exception to the work rule (above).

**Open questions.**

- **Idle skipping in the reference.** Measured (2026-11-18): see "Skipping, measured" below.
- **States across layouts.** Settled (2026-11-18): the playable layer saves where nothing is in
  flight (architecture.md, "States across layouts").
- **The reference's speed.** Measured: the BIOS menu at 22% of real speed, the DVD boot at 37%,
  games at 8% to 17% ("What's open").

## Skipping, measured

Measured on 2026-11-18, with the reference's BIOS menu and DVD boot, and 40 seconds of Katamari
Damacy's and Sonic's boots with the JIT. All of them showed the same pictures either way.

| Run | As usual | Without poll skipping | Without any skipping |
|---|---|---|---|
| Reference, BIOS menu | 15.3% of real speed | 15.1% | 4.3% |
| Reference, DVD boot | 30.8% | 24.4% | 15.1% |
| JIT, Katamari's boot | 347% | 274% | |
| JIT, Sonic's boot | 180% | 71% | |

The reference runs were six at once, so their speeds are lower than usual; the ratios hold.

- **Poll skipping** costs the reference little and the playable emulator a lot. The reference
  gives the same results without it, so it left the interpreter for `EePollSkip`, which only the
  playable emulator turns on.
- **Idle skipping** costs the reference 2 to 3.6 times its speed to leave out. The DVD boot
  loads its program 56 cycles earlier without it, which looked at first like a flaw in the skip.
  It isn't one. Processes in a domain take turns in slices of 64 cycles, and a process ahead of
  another sees what that one does up to a slice late. A running loop notices an interrupt at the
  time it has reached, while a skipped one wakes at the interrupt's own time. The slice itself
  moves the result further than the skip does:

| Slice | Loaded at, with idle skipping | Without | Difference |
|---|---|---|---|
| 16 cycles | 2,926,269,944 | 2,926,269,952 | 8 |
| 64 cycles (the default) | 2,926,270,016 | 2,926,269,960 | 56 |
| 256 cycles | 2,926,270,144 | 2,926,270,152 | 8 |

So idle skipping stays in the reference. Running the loop isn't the truth to hold it to; the
slice is the reference's limit. Within one domain, what one process does reaches another up to a
slice late, so the reference is exact to the guest only within a slice. Closing that means
delivering what crosses between processes at its own time, rather than shortening the slice,
which only makes the error smaller and the reference slower. It's the reference's version of
the promises in [rethinking-time.md](history/rethinking-time.md). Closed since (step 9): the EE and the
IOP were the only processes, and the IOP is now a domain of its own.

## Order of work

1. **A reference machine:** `--reference` builds one domain with the interpreters, the EE's
   timing, exact floats, the software GS and real disc timing. It comes with the two fixes above,
   and `check-system` gains a reference run. Done (2026-11-18): the BIOS menu runs at 22% of real
   speed, and the DVD boot at 37%, loading its program at cycle 2,926,270,016, 207 million
   cycles (0.7 s) before the four domains do. `menu-ref` and `disc-dvd-ref` keep hashes of their
   own, and the EE's test programs pass in both layouts.
2. **The EE interpreter as the reference:** its timing is `ee_timing.h`, or the waits by region for
   the JIT's call-outs. The cost model comes out, and the JIT's way in shrinks to running one
   instruction. The cost model is gone (2026-11-18). Poll skipping has moved out (2026-11-18): it's
   `EePollSkip`, which the playable emulator's interpreter and JIT turn on and the reference leaves
   off. Idle skipping stays in both, for the reason below.
3. **The EE JIT's timing:** each block is charged a cost from `ee_timing.h`'s rules, worked out
   when it's compiled, with memory charged by region. The per-instruction timing comes out. The
   engine tests compare registers and memory, not cycles. Done (2026-11-18): the JIT is back to
   its untimed code with one change, the cycles each block counts, and the interpreter has lost
   its calls for a timed JIT. It runs as fast as it did untimed (Katamari's boot 365% of real
   speed, Sonic's 183%), and came within tolerance of the console on 57 of 97 `ee_timing` tests
   (65 since 2026-11-21, ee-hardware.md). `--unit-costs` makes it charge one cycle an instruction, as the interpreter
   does untimed, so that `jit_test`, `check-system --jit` and the probes' `--jit` hold its work
   to the interpreter's exactly.
4. **VU1's compiled code** runs whole programs again. Done (2026-11-18): 9dc96e8's stops inside
   compiled blocks are gone, and blocks run whole, past where a burst ends; the interpreter still
   stops there. `check-system --jit` is unchanged. VU1-heavy scenes are back to their speed before
   9dc96e8: Katamari 64%, FFX's ruins 76%, GT4 49%, SotC 34%.

   Doing it showed that step 3 had broken a promise: Shadow of the Colossus's opening ended on a
   different frame each run, threaded. Block costs depend on where a block starts, and with
   threads, where the EE's runs stop depends on the host, cutting blocks in different places.
   The EE now finishes a block past such a stop (architecture.md, "A compiled EE block isn't
   cut"), and the scene gives the same frame threaded, three runs out of three, and on one
   thread. A test in `jit_test` cuts runs at random targets and holds them to one long run.
5. **Tests by outcome:** milestones and scene checks across the layers, and exact hashes for the
   reference. Done (2026-11-18). A run's milestones are the EE's and IOP's console lines and,
   new, the first read of each file on the disc, with their guest times (`--stats`); its picture
   is taken a set time after a milestone (`--milestone-frame`), so that runs whose timing differs
   are pictured at the same point in what the guest did. `scripts/outcome.py` compares two runs:
   the same milestones in the same order, each within a tolerance, and pictures of the same
   scene, by their blurred difference over their content. `check-system` holds every playable
   run of the menu and the DVD boot to the reference's, the JIT with its own costs included, and
   `scripts/outcomes` does the same for five games booted without presses: Shadow of the
   Colossus, Okami, Jak, Tekken 5 and Disgaea. All agree, with 250 to 280 milestones each:

   | Run | Worst milestone, against the reference |
   |---|---|
   | Menu, interpreter / JIT | +0.05 s / -0.05 s |
   | DVD boot, interpreter / JIT | +0.72 s / -0.07 s |
   | Five games, JIT, threaded | -0.10 s to -0.23 s |
   | Five games, JIT, instant disc reads | -3.3 s to -4.2 s on DVDs, in the same order |

   The JIT's block costs bring it closer to the reference than the untimed interpreter in every
   case. Recipes with presses at fixed times can't be compared this way: their presses are timed
   for `play`'s instant disc reads, and land elsewhere with real ones. Steps (7, below) fix that.
6. **States across layouts,** so the playable layer can take a run to a scene and the reference
   can carry on from there. Done (2026-11-18). A state's portable part names processes and events
   and keeps each channel as its reader sees it; its native part keeps what only its own layout
   has, so the same layout still resumes exactly (architecture.md). Four domains save where
   nothing is in flight between them, which games reach within a fraction of a millisecond: in
   eight heavy scenes, 69% to 99% of points 2,048 cycles apart were quiet, and the longest wait
   was 94 of them. `play <game> --from <checkpoint> --reference` carries a playable checkpoint on
   in the reference: Shadow of the Colossus's opening at 30 s runs on at 5.5% of real speed, to
   the playable emulator's scene. `check-system`'s `snapshot>ref` resumes a four-domain state in
   the reference, and `snapshot_test` resumes every test program in the other layout, to the same
   memory.
7. **Input that waits for the game:** a recipe in steps (`--step`, `src/app/input_script.h`), each
   waiting from the step before for a time, a file read, a console line, a word of RAM, or the
   picture staying still or changing, so that a run that loads faster or slower still presses at
   the same point in what the game does. Done (2026-11-18). `scripts/recipe-steps` turns presses at
   fixed times into steps anchored to milestones; Sonic's recipe, so turned, gives its benchmark
   scene the same frame as before with instant reads, and reaches Green Hill with real ones,
   which the fixed presses never did. In `scripts/outcomes` the reference and the playable layer
   go through Sonic's milestones, its steps among them, within 0.16 s, to the same picture.
   On its missing-settings dialog, "after change" then "after still:0.5" pressed 2.5 s sooner
   than the recipe had. With holds and stillness, Sonic's recipe went from 106 presses to 12 steps
   and reaches the game 2.8 s sooner. Stillness has to be measured from the picture as it settled,
   not from the field before: the title's slow fade into the menu changed too little from field to
   field to count as moving, and a press during it went unheard.

   Every recipe is in steps now (2026-11-18). Turning the rest showed where stillness misleads:
   - A press waiting for stillness half a second after the one before landed while that one was
     still held, about a second, so the game saw both: FFX chose LOAD for NEW GAME and GT4's name
     screen typed the same letter over and over. Stillness now counts from when the step before
     lets go.
   - A still picture isn't a game waiting for a press. In FFX it pressed in cutscenes that
     weren't over, and the run went elsewhere; Katamari Damacy's King, always moving, is rarely
     still at all. Both are turned with `--no-still`, keeping the old presses' times after what
     the game reads.
   - TTT, GT4 and Sonic use stillness and reach their scenes with a console's disc reads too;
     Katamari Damacy does without it. FFX does too, since 2026-11-19: its title's presses, at
     fixed times, landed on nothing once its logos came later with a console's reads. Start now
     goes in as the publisher's screen and then Squaresoft's logo come up, each a sharp change
     whichever reads, and Up once the title is up (`new:0.5`, which passes over the mostly blank
     logos). From there the rest of its recipe, at the old times, reaches the ruins either way.

   `scripts/outcomes` now holds TTT, GT4 and Katamari Damacy to the reference too.
   GT4 showed where waiting for stillness still drifts: its menus settle later in the reference,
   by about a second at each step that waits for them, so presses at fixed times after one of
   those landed in transitions there and were lost. Its menu presses now have time to spare, and
   the press on the grid waits with `new:0.5`, for the picture to settle on a screen unlike the
   one when the step before happened and showing something over a fifth of it at least, which
   skips the loading screen on the way: both fade in, and the loading screen's spinner is too
   small to keep it from counting as still, so neither a change nor stillness alone told them
   apart. A picture can also wait for a step now (`picture = "step 30:"`), so that a scene well
   along is pictured at the same point in both. Then the reference's grid seemed to take no
   Cross. It did: a state saved at 166 s was still on the driving options, a screen behind, and
   took OK and then the race when pressed by hand. The press lost was eight seconds after the
   introduction's last, at a fixed time, which in the playable emulator came on the title and in
   the reference on the loading screen before it, which takes longer there. Every press after it
   fell a screen behind. It waits with `new:0.5` now, and GT4 agrees with the reference on 325
   milestones within 2.2 s, to the same race. The lesson: a press at a fixed time after anything
   that loads is a guess about how long loading takes, and the reference loads more slowly.

8. **Two machines, not three.** Done (2026-11-20). With no flags, the emulator was a third
   machine left from before the layers: four domains on one thread, the EE interpreted at a cycle
   an instruction, drawing on the GPU. It held `check-system`'s hashes and ran every probe, though
   it was neither layer; and the playable emulator as checked by outcomes read the disc as a
   console does, while as played (checkpoints, the benchmark, the census) it read it instantly.
   Now the playable emulator is what runs with no flags, threaded, with the JITs and real disc
   reads; `--interpreter` and `--one-thread` are switches for finding faults, which must give
   the same work. `--timed-ee` and `--instant-disc` are gone, and `scripts/recipe-steps` with
   them, every recipe being in steps. The probes run on `--reference` by default, and `--jit` or
   `--vulkan` runs them in the playable emulator instead; every suite kept gives what it did
   before. `check-system` holds only the reference to hashes. The playable emulator is held to
   the reference by outcomes, to itself on one thread, and its JIT, charging a cycle an
   instruction, to its interpreter, exactly (`=interp`): what `check-system --jit` did against
   the old machine's hashes, which those runs still give.

9. **The reference exact beyond its slice.** Done (2026-11-20). In one domain, the EE and the
   IOP were the only processes, taking turns in slices of 64 cycles, so what passed between them
   (the SIF's registers and DMA, IOP memory and the CDVD as the EE reaches them, the blanks)
   arrived up to a slice early or late, and the DVD boot loaded its program at a different cycle
   for each slice. Everything else in the domain runs on events or on items stamped with their
   time, which arrive at their own. The IOP is now a domain of its own, kept in step by the
   playable emulator's clock on the same thread: it never passes the EE, the EE's reads and
   writes there happen with it at the EE's time, and its messages to the EE arrive a fixed
   latency later, as they would over a real bus. The SIF's polled registers don't answer from
   old reads here. With slices of 16, 64 and 256 cycles, the menu and the DVD boot now give the
   same frames, and the DVD loads at the same cycle, 2,926,271,472, 1,456 later than before.

   No latency fits the console's round trips (`sif-probe`): its mailbox takes 134 cycles here
   whatever the latency, against the console's 284, and the SIF command and RPC times move in
   steps rather than with it, so the IOP's own speed dominates them. A latency of 64 cycles cost
   2.4 times the speed of 512 on the DVD boot, so it's 512 until it's measured. At 512 the
   reference boots the DVD at 57% of real speed, against 37% in one domain: the EE and the IOP
   take turns 128 cycles at a time, rather than every 64.

Steps 1 and 2 make the reference real. Step 3 is the one that wins the speed back, and it should
come out simpler than what it replaces.

## What's open

As of 2026-11-18, after the order of work:

- **The SIF's latency.** The reference's IOP messages arrive 512 EE cycles late (step 9).
  Closed on 2026-11-20: with the IOP's timing modelled, `sif-probe`'s round trips come within 5%
  of the console's and don't change for any latency up to about 1,000 cycles, so 512 stays
  ([iop-hardware.md](hardware/iop-hardware.md#round-trips-from-the-ee)).
- **The reference's speed.** Games ran at 8% to 17% of real speed, all on one thread: in Sonic,
  the EE interpreter with its timing took about 85% of it, and in Shadow of the Colossus the VU
  interpreter with exact floats about 23%. Drawing, on 8 threads of its own, kept it waiting
  under 0.4 s in runs of minutes. Since 2026-11-18 the interpreter decodes each word of memory
  once, kept beside the word so that a changed word decodes again, and fetches within a page read
  host memory without translating again; the VUs keep each pair's register use the same way. The
  BIOS menu went from 27% to 37% of real speed, 3 s of Sonic from 15% to 22%, and Shadow of the
  Colossus from 5.5% to 6.0%, with the same results. What's left of the EE's time is the timing
  model's own work for each instruction, spread over its scoreboard, pairing and fetch.
- **The JIT's timing** leaves out cache misses and pairing across blocks, and comes within the
  console's tolerance on 65 of 97 `ee_timing` tests (ee-hardware.md). Uncached stores, HI and LO
  and the multiplier pipes are charged by `ee_timing.h`'s rules since 2026-11-21.
- **Watching the picture on the GPU** costs 16% of the playable emulator's speed while a step
  waits on it, mostly reading the frame back; averaging it into blocks on the GPU and reading the
  answer a couple of fields later would save most of that.
