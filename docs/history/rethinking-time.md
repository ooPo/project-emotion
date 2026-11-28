# Rethinking time

A step back, taken on 2026-11-17 after VIF1 was given its measured timing (fc45987): what the
design as built limits, whether threading is worth keeping, and a better way to keep the units in
step. It follows [starting-over.md](starting-over.md), which led to M8's clock, and
[decoupling.md](decoupling.md), which planned the promises below.

[layers.md](../layers.md) (2026-11-18) supersedes the plan below where they differ: the JIT is no
longer held cycle for cycle to the interpreter, and the lookahead and threads belong to the
playable layer, not the reference, which is `--reference`, one domain, rather than one thread
with a lookahead of 512. Its order of work is done; the promises below are still open, and
layers.md's "What's open" has the rest.

## What the design limits

The parts are sound: chips that know only their ports, channels between them, runs that repeat
exactly. What limits us is time, in four ways.

**Timing accuracy varies a lot from unit to unit.** VIF1 now takes words, refills its FIFO and
starts programs as the console measured. The EE still runs every instruction in one cycle, with
no instruction or data cache and no cost for uncached memory or the bus. Games depend on relative
timing, on which side of a handshake gets there first, so making one unit exact can create a race
with a unit that isn't. Katamari Damacy stopping on "Sending things to Earth" once VIF0 goes at
the console's speed may be one: VIF0 slowed to the console's speed, while the EE it races still
runs too fast. That's a guess, not a finding. The general rule holds either way: each unit made
exact makes the ones that aren't more harmful. So the EE's timing should come next: loops in and
out of the caches, uncached RAM, the scratchpad, register reads and `SYNC`, timed on the console
with COP0 Count.

**Each timing model exists twice.** VIF1's model was fitted by a Python simulation of the DMA
feed, the FIFO and the VIF (`experiments/models/vif-fit.py`), then written again in C++ by hand with the
parameters copied across. The two can disagree, and the model that ships isn't the one that was
fitted. Units that run on their own from a probe's input, as `vu_replay` and `gs_replay` begin to,
with timing parameters as data, would let the fit drive the emulator's own code.

**The console's answers come slowly.** Each feature is a probe in C written by hand, a run on the
console and an offline comparison, and the census takes about 25 minutes to find what to probe.
Replaying what games really send would scale better: capture a game's VIF1 stream, GIF packets
or VU programs, replay them on the console, and compare memory and the picture. Any capture then
becomes a test with the console's answer, within the same safety rules as the probes.

**Frame hashes can't tell a fix from a regression.** Every timing change moves some scenes a
moment along, and each new hash has to be checked by eye. Game tests that check what happens (Jak
reaches its film, Katamari passes its loading screen by a given time) would survive timing work,
keeping exact hashes for the units checked against the console. Inputs recorded from boot would
make saved states a cache, rebuilt when their format changes, rather than the thing a test rests
on.

## Threads

Measured at fc45987 with the JIT, each scene from its checkpoint:

| Scene | One thread | Threaded | One thread, lookahead 512 |
|---|---|---|---|
| Katamari Damacy, first level | 45% | 65% | 33% |
| Disgaea, battle demo | 134% | 217% | 62% |
| Sonic, Green Hill | 234% | 338% | 78% |

All nine runs gave the same frames and the same pictures per second.

- **Threads give about 1.5 times the speed of one thread.** Most of Katamari's time on one thread
  is VU1 (the graphics domain is busy 64% of it), and threads mostly hide that.
- **Threads cost no accuracy.** One thread runs the same model, with the same lookahead's delay on
  every message to the EE. The delay comes from how the domains synchronise, not from threads, so
  dropping threads would gain nothing on its own.
- **A shorter lookahead changed no result, and cost 1.4 to 3 times the speed, on one thread.** These
  scenes don't depend on how promptly the EE hears from the others. And exact timing between domains
  can't come from shorter steps: each domain stops every quarter of the lookahead, whether or not
  anything passes between them.

So threading stays. It's isolated, and results are the same either way.

## Synchronising on interactions

How far a domain may run is now set by a fixed window, the lookahead: the leader runs up to the
slowest follower plus `L`, and a follower's messages take `L` to arrive. This is temporal
decoupling with a global quantum, in SystemC's terms, and it runs into the same trade-off there:
messages either arrive late or the domains stop often.

Instead, each unit says the earliest time it could next affect anyone, and the others run freely
up to the earliest of those. A message then lands at its own time, with no lookahead added, and
units stop only where something could pass between them. Interactions are rare: in a second of
Katamari, no interrupts at all from the GS or the graphics domain, about 1,400 SIF0 quadwords and
about 2,100 reads.

| Unit | When it could next affect the EE |
|---|---|
| GS | Never, while IMR masks every interrupt (built: the EE runs ahead of the GS) |
| VIF1 and VU1 | Its next VIFcode with the I bit, found by skimming the stream as the DMA sends it (built and left out in M9: the EE's wait moved into its reads of `VPU_STAT`, so it was no faster) |
| Timers, the blanks | Worked out from their registers |
| DMA | When its transfer ends, which follows from the tags |
| IOP | The hard one: a CPU, so a bounded window, needed only with the EE, and only while SIF or SBUS traffic is possible |

Reads still wait for the unit read, as now; the promises remove the holds and the late messages,
not the reads. VIF1's promise showed what that leaves: once the EE could run ahead of the graphics
domain, it waited in its reads of `VPU_STAT` instead. So promises pay for speed only alongside
cheaper reads, such as the mailboxes with a short history that [starting-over.md](starting-over.md)
describes, where a reader ahead of the writer looks up what the register held at its own time.

The model is the same on one thread or several. On one thread an interaction costs a fiber switch,
not a handover between threads, which is the cheap way to exact timing. Threads are then best used
for work that never feeds back into guest time, as GS drawing already is, and SPU2 mixing could
be; the domains themselves stay threaded only if that still pays once they stop much less often.

## The reference check

Run the same day (7fe34c0), on one thread with a lookahead of 512 against the usual 8,192:

| What | Result |
|---|---|
| Benchmark scenes | 6 of 8 the same frame. FFX's ruins and Shadow of the Colossus's opening show the same scene a moment apart (a figure's animation, Wander's cloak), at the same pictures per second |
| `check-system` | 12 of 16 pass. The four disc boots (CD, DVD, raw CD, DVD threaded) load 23,824 cycles earlier, the same for CD and DVD; the BIOS, menu, MPEG, coverflow and snapshot checks are unchanged |

So the lookahead's delay is guest-visible after all, in disc loading and in two games, as small
shifts in time rather than anything broken. Which is nearer the console isn't known: that needs
how long a round trip over the SIF really takes, timed on the console with Count, the EE writing a
SIF register the IOP answers. The console's latency is likely far below 8,192 cycles, so the
shorter lookahead is probably the nearer of the two, but that should be measured, not assumed.

## The SIF on the console

`scripts/sif-probe` then timed round trips from the EE to the IOP on the console (medians, EE
cycles; [discoveries.md](../discoveries.md#how-long-the-ee-waits-for-the-iop) has them all):

| Round trip | PS2 | Emulator, 8,192 | Emulator, 512 |
|---|---|---|---|
| SIF command, answered from its handler | 5,738 | 13,236 | 4,768 |
| RPC call that returns at once | 18,330 | 22,266 | 13,214 |

Neither lookahead is the console's. The usual one makes a single answer 2.3 times too slow; the
short one makes both quick, because the software around them runs faster here than on the
console. So the lookahead can't be tuned to fit: messages need the SIF's own latency, and the CPUs
their own speed, before round trips come out right. That makes the EE's timing the next step
whichever way the clock goes, and suggests timing the IOP's side of a round trip too, to split
the SIF's latency from the software's.

## The EE on the console

`scripts/ee-timing` then timed the EE's own work ([ee-hardware.md](../hardware/ee-hardware.md)). It's
both faster and slower than the emulator's one cycle an instruction: two a cycle where instructions
pair and hit the caches, and far more where they wait: a data cache miss about 37 cycles, an
uncached load 30, a register read 10 to 84, a divide 37. Which way a game's code leans decides
whether it runs ahead of or behind the console here, and the round trips over the SIF above
suggest the software around them runs ahead.

The emulator now charges the waits that don't depend on what's in the caches: register reads,
uncached and uncached-accelerated loads, and HI and LO after a multiply or divide (ee-hardware.md
lists them). Charging the register reads first showed the PS2 logo polling GIF_STAT through 51
timeouts, a bug in how the GIF's DMA channel treated TTE (discoveries.md); fixed, disc boots
reach the game's program 20 seconds sooner. The caches, stores, dual issue and the FPU are next.

## Building the EE's caches into the timing

`src/ee/ee_cost_model.h` showed what the rest of the EE's timing would cost games
([ee-hardware.md](../hardware/ee-hardware.md)): up to 2.3 times the cycles charged now, mostly in data
cache
misses, with dual issue taking back a quarter to a third. The console's mixed pairs then showed
that misses don't block (discoveries.md), so that overstates them. The plan for building it in:

- **One set of rules for both engines**, `src/ee/ee_timing.h`: fetch by doublewords, dual issue,
  a scoreboard of when each register is ready, the caches' tags, and a bus that misses, uncached
  reads and register reads hold while later instructions go on. Its state is in `EeState`, saved
  with states and shared by both engines. What an instruction waits goes into `state.stall`,
  spent before the next one, so a run still never passes its budget.
- **The scoreboard carries across branches.** The first plan started it afresh after each delay
  slot, so that a block's cost would follow from its instructions alone; but a miss before a
  branch makes a value late by up to 50 cycles past it, which that would lose. Instead the JIT
  works out a block's issue cost assuming its inputs are ready, and checks the few registers it
  reads first, and the fetch, against the scoreboard when it starts.
- **The interpreter** charges by it with `--timed-ee`: done (2026-11-18), held to `ee-timing`
  with three rounds of mixed pairs on the console (ee-hardware.md). It costs the BIOS's boot a
  fifth of its speed.
- **The JIT** charged by it too, at first: done exactly (2026-11-18), issuing and retiring each compiled
  instruction through the same timing, loads and stores on the fast path charged at their
  physical address, CACHE and the coprocessors in the interpreter. Held to the interpreter on
  random programs and on Sonic's and Katamari's boots, saved state for saved state. It costs four
  times the host time where the EE is busy: Sonic's first 70 seconds at 29% of real speed,
  against 126%. Most of that is the timing's own work for each instruction, not calling it:
  issuing and retiring a run of integer instructions in one call, when nothing could stop it
  partway, saved nothing. [layers.md](../layers.md) then let the JIT go: it charges each block a
  cost worked out once, as it's compiled, from the same rules, and runs as fast as before.
- **Order, as planned:** the timing core in the interpreter; then the JIT, held to the
  interpreter cycle for cycle on tests and games; then `--timed-ee` becomes the only timing, and
  the recipes, checkpoints and frames are timed again, with a census. As done: the timing core is
  the interpreter's and the reference's, and the JIT charges block costs from the same rules.

## What to do, in order

As planned on 2026-11-17. Steps 1 and 3 are done; step 2's reference became `--reference`
(layers.md); steps 4 and 5 are open, and step 5's testing by what games do is `scripts/outcomes`.

1. Keep threading as it is.
2. Use one thread with a lookahead of 512 as an occasional reference, over more scenes and over
   disc boots, which have depended on the lookahead before. It's slow, but it's the nearest we
   have to exact timing between domains.
3. Measure the EE's timing on the console, and model it: the waits that don't depend on the
   caches are in (2026-11-17); the caches, dual issue and the FPU are in the interpreter behind
   `--timed-ee` (2026-11-18), and the rest follows the plan above.
4. Move to promises and mailboxes with history, unit by unit, once the reference in step 2 finds
   a scene that depends on the lookahead, or speed needs it. Together they take away the
   lookahead's delay and most of its stops; the measurements above say neither is pressing yet.
   The first candidate is within the graphics domain: VIF1's writes to VU1's memory, carrying
   their times so that VU1's loads see each as of its time. While compiled VU1 code stopped where
   stepping does (discoveries.md), VU1 ran in bursts of a few cycles while VIF1 fed it, which
   cost Katamari, FFX's ruins, GT4 and SotC 16% to 41% of their speed; since layers.md, compiled
   blocks run whole again.
5. Over time: fit models with the emulator's own units, replay captured game work on the console,
   and test games by what they do.
