# Speed

Where the emulator's speed stands, what gave it, what was measured and not taken, and the plan
from here. This is the current state in one place; the designs and measurements it
rests on are named at the end. The plan is this page's own.

## Where it stands

The benchmark's scenes (`scripts/benchmark`), threaded, drawing on the GPU, on a Ryzen 7 5700X
with an RTX 4060 Ti, on 2026-12-06, with the vector units' divider cut. Speed is guest time
over host time, so 100% is real speed.

| Scene | Playable | Realtime |
|---|---|---|
| Disgaea, the title's demo battle | 507% | 540% |
| Sonic the Hedgehog, Green Hill Zone | 378% | 406% |
| Tekken Tag Tournament, a fight | 128% | 129% |
| Katamari Damacy, the first level | 122% | 232% |
| Final Fantasy X, the blitzball film | 115% | 145% |
| Final Fantasy X, the ruins | 106% | 144% |
| Gran Turismo 4, a race | 57% | 76% |
| Shadow of the Colossus, the opening | 49% | 83% |

Six of the eight run past real speed in both machines. The two heavy scenes don't.

**Between 2026-12-01 and 2026-12-04 these fell by a tenth to a quarter, and most of it is back:**

| Scene | Playable, 12-01 | 12-04 | 12-06 | Realtime, 12-01 | 12-04 | 12-06 |
|---|---|---|---|---|---|---|
| Disgaea | 498% | 481% | 507% | 540% | 517% | 540% |
| Sonic the Hedgehog | 372% | 380% | 378% | 411% | 405% | 406% |
| Tekken Tag Tournament | 133% | 111% | 128% | 134% | 113% | 129% |
| Katamari Damacy | 131% | 105% | 122% | 254% | 185% | 232% |
| Final Fantasy X, the film | 122% | 107% | 115% | 149% | 138% | 145% |
| Final Fantasy X, the ruins | 114% | 93% | 106% | 146% | 127% | 144% |
| Gran Turismo 4 | 62% | 47% | 57% | 79% | 61% | 76% |
| Shadow of the Colossus | 52% | 42% | 49% | 85% | 73% | 83% |

Twenty-odd changes for accuracy went in on 2026-12-02 and nobody looked at the speed after
them, as `scripts/check` held the scenes' frames and not their speeds. Traced on 2026-12-06 by
building old commits beside the present one, it was two things
([discoveries.md](discoveries.md)). Most was the vector units' divider stepping as a console's
does, to settle a result's last place; the playable machine's fast floats were never held to
that place, so they take the result cut again and the reference steps
([layers.md](layers.md), "Fast floats"). The rest that was found is the VIFs' timing, about two
and a half points of Gran Turismo 4's, left as it is. About three of its points are in neither,
and are what 12-06 is short of 12-01 by. `scripts/check` now holds three scenes to their speeds
recorded in `tests/system/speeds.txt` ([testing.md](testing.md)).

**Everything after this point is as measured on or before 2026-12-01,** and its stage times and
percentages are that day's. On 2026-12-06, as on that day, every stage of the two heavy scenes
is under 1.00 host seconds for a second of the guest's in realtime: the longest is the drawing,
0.97 in Shadow of the Colossus and 0.90 in Gran Turismo 4.

Every scene shows the playable machine's pictures per second in realtime and reaches its
milestones at the same times. Scored by a frame each second against the playable machine's
(`scripts/outcome.py`: 0 the same, 1 as different as a black screen), the worst single frame
is 0.028, in Final Fantasy X's film, and the highest mean over a scene 0.003, the same film's:
a frame caught with a different part of it drawn, and nothing that lasts
([realtime-mode.md](realtime-mode.md), "Divergence"). The reference runs games at 8% to 17% of
real speed, on one thread, and isn't meant to be fast.

## The rules

Rewritten on 2026-11-29, with Naomi, after the profiles had been flat for a fortnight and three
estimates in a day had come in high.

**The target.** In the two heavy scenes, every stage under 1.00 host seconds for a second of
the guest's, and the stages working at once ("Stages", below). A change is weighed by how much
of what's left of that it covers, and the work on a scene is done when it's there.

**The exact machines give the same results.** A change for speed in the reference or the
playable machine leaves the unit tests, the JIT against the interpreter, every probe suite, the
system checks and the scenes' frames as they were. Nothing is traded there.

**A bound is the work switched off, or done crudely.** A change is bounded before it's built,
to see the most it could save. Time sorted from a profile into what a change would keep and
what it would drop is an estimate, and is called one: three of those were two to five times
too high.

**The bar is 5% of the change's own stage,** where that stage is over 1.00 or the scene's
longest, and less where the change makes the code simpler. Changes that share one mechanism
are counted together. The run's own gain is still measured and written down beside it; a
stage that isn't the longest shows nothing in the run until the longest is shorter.

**What falls short comes out, and is kept as a diff** in
[experiments/](../experiments/README.md), with one exception: an exact change, small, that
lowers its stage and not yet the run stays in, as it's waiting for the other stage. One that
adds a mechanism and lowers no stage comes out.

**The realtime machine is where exactness may be traded.** Each departure is a named licence,
weighed by its gain, by stage and by run, against its complexity and against how far it moves
the run from the playable machine's ([realtime-mode.md](realtime-mode.md)).

## What gave it

In the order built, with the scenes each moved most:

| Change | Gain |
|---|---|
| The EE JIT, then the VU JIT, both held to the interpreters by random programs | The light scenes past real speed |
| The GS quiet while its interrupts are masked, so the EE needn't wait for it | Katamari 154% to 177%, Sonic 185% to 264% |
| Drawing on the GPU, in compute shaders, with the same pictures as the CPU's | Katamari's frames took 70 ms on eight threads |
| Blocks linked to each other without a call into C++ | Tekken Tag 60% to 80%, Sonic 281% to 348% |
| GS register writes sent between domains in batches | Katamari 228% to 243%, Disgaea 186% to 203% |
| A sprite's reads and targets taken from its vertices, not the scissor | Gran Turismo 4 from 7.7%, once drawing's backlog was counted, to 51% |
| VU0's programs run compiled when the EE waits for them | Tekken Tag 80% to 98% |
| SYSCALL and BREAK taken without a C++ exception | Shadow of the Colossus 26.5% to 31.9% |
| The display reading only the lines it shows; texture reads bounded by REGION_CLAMP | Tekken Tag 68% to 112% |
| The scheduler's events in a vector of plain data | 2% to 5% in every scene but Sonic's |
| The IR, and MMI, COP2's moves and the rest compiled through it | Final Fantasy X 3% to 4%; AArch64 as a second back end, not a second JIT |
| VU1's programs compiled whole, flags and the checks for Q and P only where they're seen, XGKICK at the console's pace | Shadow of the Colossus 42% to 45%, Final Fantasy X's ruins 91% to 96% |
| Values that live past a group kept in registers | The scenes as measured on 2026-11-27, above |

## What holds the two heavy scenes

In Shadow of the Colossus and Gran Turismo 4 the EE and the graphics domain (VIF1, VU1 and the
GIF) take turns, as the games' own code makes them, and no stage has one large cost left. As
it stands on 2026-12-01, in the realtime machine:

**Shadow of the Colossus** sends each frame as one transfer and waits for it to end. With the
list in flight ([overlap.md](overlap.md), stage 1) the EE works beside it, and the run, 1.18
host seconds for a second of the guest's, is the graphics side's own work for five sixths of
its length. So it's bounded by its stages: the graphics side at 0.88 and drawing at 0.91.

- The graphics side's profile is flat: VU1's compiled code about two fifths, VIF1 and the
  messages between domains an eighth each, the GIF a twelfth, VU1's dispatch a fifteenth.
- The thread that draws spends most of its time waiting for the GPU, which is about 72% busy
  at this speed ("The stages again", below).

**Gran Turismo 4** is still serial. Traced, the EE and the graphics side both work for 31% of
the run, the graphics side alone for 34% and the EE alone for 30%
([overlap.md](overlap.md), "Gran Turismo 4").

- VIF1 stops for the EE 81 times a field, and stands stalled for 27.7% of guest time. The
  stalls aren't the cost: made shorter, the run is slower and the frame the same. A field
  takes about the graphics side's work plus the EE's for the guest time the graphics side has
  none, so a second off the graphics side comes off the run whole, and a second off the EE
  about a quarter of it.
- Overlapping them would mean the 81 interrupts told by rule and each handler's answer held
  for the stop it answers: a second design, not begun, and not made smaller by anything
  measured.
- Drawing is its longest stage, 0.87, with the GPU about 78% busy. Two fifths of that
  thread's time is 1.16 million palette loads done on the GPU, because the game draws sprites
  on its palettes' pages ("The stages again", below). The GS waits for drawing 0.1 seconds in
  26, so that isn't what the run waits for today.

**In the exact machines** the two scenes run at 51% and 62%, from 51% and 54% on 2026-11-27:
the playable machine has taken what turned out exact (DMA and image data in runs, the FPU's
branches and unaligned accesses compiled, drawing on a second thread) and none of the
licences. The model that first said why, for Shadow of the Colossus, the EE's own work and
then the longer of the graphics side's and the EE's beside it, is in
[granularity.md](granularity.md), "Why a long span is slow".

## The yardstick: PCSX2 on the same host, 2026-12-01

The mark the plan asked for, taken to judge this emulator by and not the other: the two
heavy scenes in an established emulator, PCSX2 2.8.2 (its AppImage), on this machine. The host has no screen, so it ran on a virtual one (Xvfb),
where it still found the NVIDIA card for Vulkan; its speed was read from its own overlay in
pictures of that screen, six a run, with the frame limiter off. Shadow of the Colossus is its
opening from boot, as ours is; Gran Turismo 4 was walked through the same menus to the same
race (the Nürburgring, the Ford Ka, left alone on the grid) and each run started from one
saved state there. `experiments/2026-12-01/yardstick/` has the scripts.

Of real speed, the mean of six readings and their range:

| | Shadow of the Colossus | Gran Turismo 4 |
|---|---|---|
| Ours, playable | 51% | 62% |
| Ours, realtime | 84% | 76% |
| PCSX2, software renderer (3 threads), VU1 on a thread of its own (MTVU) | 66% (62 to 75) | 177% (166 to 207) |
| the same without MTVU | 72% (63 to 88) | 174% (172 to 179) |
| the same with 7 drawing threads | 100% (88 to 133) | |
| PCSX2, Vulkan renderer, MTVU: its defaults | 213% (174 to 241) | 512% (495 to 543) |
| the same without MTVU | 183% (176 to 192) | 357% (311 to 412) |
| and without "instant VU1" | 195% (156 to 208) | 288% (251 to 319) |

And its threads' work, in host seconds for a second of the guest's (its overlay's
milliseconds a frame, times 59.94), beside our stages in the realtime machine:

| | Shadow of the Colossus | Gran Turismo 4 |
|---|---|---|
| PCSX2: EE and VU1 on one thread (no MTVU) | 0.55 | 0.28 |
| PCSX2 with MTVU: EE, VU1 | 0.40, 0.41 | 0.18, 0.13 |
| Ours: EE, graphics side | 0.56, 0.92 | 0.84, 0.76 |
| PCSX2, Vulkan: GS thread; the GPU's time | 0.46; 0.11 | 0.19; 0.02 |
| PCSX2, software: GS thread; each of 3 drawing threads | 0.60; 1.1 | 0.41; 0.35 |
| Ours: GS's registers, making draws ready, drawing; the GPU's time | 0.54, 0.62, 0.91; about 0.86 | 0.79, 0.46, 0.87; about 1.03 |

What it says:

- **The mark is twice real speed in Shadow of the Colossus and five times in Gran Turismo
  4,** with PCSX2 as it ships. Ours is at two fifths and a seventh of that.
- **For PCSX2, the renderer's kind is most of its speed.** With its software renderer, which
  draws by rules as ours does, it runs Shadow of the Colossus at 66% on three threads and
  about real speed on seven: slower than our realtime machine, or level with it. Its Vulkan
  renderer rasterises on the GPU's own hardware, for an eighth and a fiftieth of the GPU
  time ours takes (ours from how busy the GPU is at the speed it runs), and by default with
  blending it calls "basic" for Gran Turismo 4.
- **For us it isn't, as bounded the same day** ("A renderer that costs nothing", below): with
  every draw dropped our two scenes gain 9% and 6%, and with uploads and palette loads
  dropped too, 13% and 12%. A fast renderer pays PCSX2 because its CPUs' side is fast.
- **On the CPUs' side ours does 2.7 times the work in Shadow of the Colossus and 5.7 times
  in Gran Turismo 4:** the EE and the graphics side together, 1.48 and 1.60 host seconds a
  guest second against 0.55 and 0.28. In Shadow of the Colossus our EE alone is about level
  with theirs; the graphics side is where it goes, VIF1, VU1 and the GIF at the grain they
  keep time at. In Gran Turismo 4 both sides are several times theirs.
- **Their overlap is worth 16% and 43%.** MTVU, VU1 on a thread that nothing waits for,
  gives Shadow of the Colossus 183% to 213% and Gran Turismo 4 357% to 512%: the same order
  as what our overlap's first stage gave, and less than its bounds promised. It's the
  work, not the turns, there too.
- **Not like for like.** PCSX2's runs aren't repeatable, and its defaults take shortcuts ours
  doesn't: VU1's programs taking no guest time, wait loops and INTC polls skipped, VU flags
  made late. Without "instant VU1" Shadow of the Colossus shows half as many pictures a
  second, so that row isn't the same work. The readings are six moments of a scene whose
  load changes, uncapped, and the scenes are matched by eye, not by cycle.

A trap on the way: the first set of runs was wrong. The script stopped PCSX2 by a process
name it doesn't have (the AppImage's is `AppRun`), so each run went on, uncapped, under the
next, and the figures were low by a third to a half. Found because a thread's CPU time was
minutes in a run seconds old; every figure above is from runs made one at a time, checked.

### A renderer that costs nothing, bounded 2026-12-01

The third of the plan's directions is a second renderer for the realtime machine, rasterising
on the GPU, and the yardstick made it look like the largest thing left. Bounded by switching
the work off (`experiments/2026-12-01/no-draws-bound.diff`, `PS2EMU_NO_DRAWS`): primitives
dropped as the GS hands them over, so nothing is made ready or drawn; then uploads and
palette loads dropped as well. The pictures are blank or wrong, both games go on at the same
pictures a second and reach the same milestone at the same time.

| Realtime, 20 guest seconds | Shadow of the Colossus | Gran Turismo 4 |
|---|---|---|
| As it is | 84.3%; the run 1.19 | 76.4%; 1.31 |
| No primitive drawn | 92.3%; 1.08 | 81.2%; 1.23 |
| and no upload or palette load | 95.5%; 1.05 | 85.8%; 1.17 |
| Stages then: EE, graphics side, GS's registers | 0.46, 0.90*, 0.36 | 0.69, 0.75*, 0.63 |

**So the most any renderer could give is 13% and 12%, and neither scene reaches real speed
with drawing free.** A real one would give less: PCSX2's costs a GS thread 0.46 and 0.19
host seconds a guest second. What holds both runs is the graphics side, 0.90 and 0.75 with
nothing else to wait for, and the EE beside it; the yardstick's other row says the same,
our CPUs' side at 2.7 and 5.7 times PCSX2's. The second renderer isn't built, and stays
behind the CPUs' side in any order of work. Palette loads and uploads alone are 0.44 and
0.67 of the drawing thread's stage with no primitive drawn, which is the work the stage
profile found in Gran Turismo 4.

### The graphics side's work switched off, bounded 2026-12-01

After the renderer, the other thing the yardstick pointed at: PCSX2's graphics side moves
data in bulk and keeps no time, and does a third to a sixth of ours' work. Bounded the same
way, with drawing already off so that pictures don't matter
(`experiments/2026-12-01/no-vu1-bound.diff`): what VU1 kicks dropped before the GIF reads it
(`PS2EMU_NO_PATH1`), and then VU1's programs not run at all (`PS2EMU_NO_VU1`), VIF1 still
unpacking, stalling and interrupting as it does. Both games go on, at the same pictures a
second and to the same milestone.

| Realtime, drawing off, 20 guest seconds | Shadow of the Colossus | Gran Turismo 4 |
|---|---|---|
| Drawing off alone | 95.5%; EE 0.46, graphics side 0.90*, GS 0.36 | 85.8%; 0.69, 0.75*, 0.63 |
| and VU1's kicks dropped | 103.5%; 0.48, 0.79*, 0.13 | 93.7%; 0.68*, 0.67, 0.47 |
| and VU1's programs not run | 135.1%; 0.68*, 0.35, 0.19 | 123.6%; 0.71*, 0.23, 0.45 |

Which splits the graphics side's stage three ways, in host seconds a guest second:

| | Shadow of the Colossus | Gran Turismo 4 | PCSX2's thread for it |
|---|---|---|---|
| VU1's programs themselves | 0.44 | 0.44 | 0.41 and 0.13, kicks included |
| What they kick, through the GIF | 0.11 | 0.08 | |
| VIF1, DMA and the rest | 0.35 | 0.23 | On its EE's thread |

What it says:

- **With drawing and all of VU1's work free, the scenes run at 135% and 124%,** and the EE
  is then the longest stage at about 0.7. That's the ceiling over everything on the
  graphics side and the GS together; nothing real reaches it, since VU1's programs have to
  run somewhere.
- **No one of the three gets a scene to real speed.** Drawing free: 96% and 86%. On top of
  that, the kicks free: 104% and 94%. Real speed with pictures needs drawing cheaper, the
  graphics side cheaper and VU1 working beside the EE and not ahead of it in turn, all at
  once: a machine built another way, not a licence on this one.
- **In Shadow of the Colossus our VU1 is level with PCSX2's,** 0.44 and its kicks 0.11
  against 0.41. The excess there is VIF1 and the machinery of keeping its time, 0.35, for
  work PCSX2 does inside its EE's 0.40.
- **In Gran Turismo 4 our VU1 takes three times PCSX2's,** 0.44 against 0.13. That's a
  particular thing and not the design's grain: the one lead here small enough to follow,
  and followed below.

### Gran Turismo 4's VU1 code, looked into 2026-12-01

Counted with probes since removed: Gran Turismo 4's VU1 runs 71 million cycles a guest
second and Shadow of the Colossus's 167 million, so its compiled code takes about 4 ns of
the host's time a cycle against 2. Its hottest region, the program entered at `0x1C50`, was
81 KB of host code for 204 pairs, 400 bytes a pair, where Shadow of the Colossus's hottest
has 210. What makes it fat is what the program is: three fifths of its pairs are arithmetic
(Shadow of the Colossus's, a fifth), and it tests the clipping and MAC flags every few
pairs, so nearly half its pairs wrote an entry to the flags history, each with the status
worked out first. A larger limit on a region's blocks (128 for 32) changed nothing.

**The history holding only what's read** (`5e95a41`): an entry now holds only the flags the
tests that can pick it read, clipping, MAC or status, and with the lazy flags arithmetic
makes its flags only for a MAC or status test. Exact, and every frame as it was.

| Realtime | Before | After |
|---|---|---|
| Gran Turismo 4: its hottest region; all its VU1 code | 81 KB; 1,547 KB | 70 KB; 1,411 KB |
| Gran Turismo 4: graphics side, the run | 0.76, 1.31 | 0.73, 1.27 |
| Shadow of the Colossus: graphics side, the run | 0.92, 1.19 | 0.88, 1.18 |
| Katamari Damacy: graphics side, the run | 0.39, 0.47 | 0.31, 0.39 |

So the lead gave Gran Turismo 4 about 4% of its graphics side, Shadow of the Colossus 5%
and Katamari Damacy a fifth, 214% to 254% of real speed; and it doesn't close the distance
to PCSX2's 0.13, which is that program's arithmetic and flags done at a few instructions
each where ours takes forty operations for an arithmetic instruction with its flags.

**And it found a flaw in the reference.** The narrower entries made the JIT and the
interpreter disagree on one random program in a million and a quarter checks: the history is
a ring of eight entries placed by their stamps, and after a long wait for Q or P a newer
entry took the place of the one a flag test should have seen, in the interpreter too. Fixed
in `0cfac6b`, with a test ([discoveries.md](discoveries.md)).

## Stages

Since 2026-11-29 a change is weighed by what it takes off its own stage as well as by what it
takes off the run that day. Naomi's point, after a day of bounds that came in under their
estimates: no one part was the hot spot when this began, so the two sides have to come down
together, and lowering one shows its worth when the other is lowered. A stage that isn't the
longest shows nothing in the run until the longest is shorter. That day the EE's own work in
Shadow of the Colossus was halved for 5% of the run, and an exact change that took a tenth
off the graphics side was turned down as "4%".

`scripts/benchmark` prints the stages after its runs and keeps them in `results.csv`: the host
seconds each thread works for a second of the guest's, apart from its waits for the others.
A run can't take less than its longest stage, and takes the sum of those that take turns. Real
time wants every stage under 1.00 and the stages working at once.

The realtime machine, at the commit that gave drawing a second thread, the longest stage
marked:

| Scene | The run | EE | Graphics side | GS's registers | Making draws ready | Drawing | IOP |
|---|---|---|---|---|---|---|---|
| Katamari | 0.66 | 0.24 | 0.51* | 0.08 | 0.05 | 0.25 | 0.10 |
| the same on 2026-11-30, before its list flew | 0.56 | 0.18 | 0.41* | 0.09 | 0.06 | 0.24 | 0.10 |
| and with its list in flight | 0.47 | 0.16 | 0.40* | 0.09 | 0.05 | 0.23 | 0.10 |
| and the flags history holding only what's read | 0.39 | 0.17 | 0.31* | 0.09 | 0.05 | 0.23 | 0.10 |
| Disgaea | 0.19 | 0.08 | 0.02 | 0.06 | 0.04 | 0.09 | 0.12* |
| Sonic | 0.26 | 0.19* | 0.02 | 0.04 | 0.00 | 0.08 | 0.11 |
| FFX's film | 0.78 | 0.58* | 0.29 | 0.23 | 0.12 | 0.24 | 0.13 |
| FFX's ruins | 0.81 | 0.54* | 0.41 | 0.23 | 0.13 | 0.23 | 0.14 |
| Gran Turismo 4 | 1.76 | 1.10* | 1.03 | 0.78 | 0.47 | 0.86 | 0.15 |
| the same, the GS quiet but for its writes | 1.65 | 1.12* | 1.03 | 0.83 | 0.47 | 0.87 | 0.15 |
| and DMA bursts sent as runs | 1.47 | 0.91 | 1.03* | 0.80 | 0.47 | 0.86 | 0.15 |
| and taken in as runs | 1.44 | 0.88 | 0.99* | 0.79 | 0.47 | 0.86 | 0.15 |
| and VU1's outer products the fast way | 1.38 | 0.88 | 0.92* | 0.81 | 0.47 | 0.87 | 0.15 |
| and image data in runs | 1.36 | 0.88* | 0.80 | 0.77 | 0.46 | 0.86 | 0.15 |
| and the FPU's branches and unaligned accesses compiled | 1.35 | 0.83 | 0.82 | 0.77 | 0.46 | 0.87* | 0.15 |
| and VU1's flags only where they're read | 1.29 | 0.81 | 0.77 | 0.76 | 0.46 | 0.87* | 0.16 |
| and the flags history holding only what's read | 1.27 | 0.82 | 0.73 | 0.78 | 0.47 | 0.87* | 0.15 |
| Shadow of the Colossus | 1.47 | 0.85 | 1.22* | 0.52 | 0.64 | 0.87 | 0.12 |
| the same, UNPACKs done whole | 1.40 | 0.85 | 1.12* | 0.53 | 0.63 | 0.86 | 0.12 |
| and the GS quiet but for its writes | 1.37 | 0.84 | 1.14* | 0.53 | 0.62 | 0.87 | 0.11 |
| and DMA bursts sent as runs | 1.33 | 0.71 | 1.13* | 0.54 | 0.62 | 0.88 | 0.12 |
| and taken in as runs | 1.31 | 0.70 | 1.10* | 0.53 | 0.63 | 0.92 | 0.12 |
| and PATH2's image data in runs | 1.28 | 0.69 | 1.06* | 0.53 | 0.63 | 0.90 | 0.12 |
| and the FPU's branches and unaligned accesses compiled | 1.28 | 0.67 | 1.06* | 0.53 | 0.63 | 0.90 | 0.12 |
| and VU1's flags only where they're read | 1.22 | 0.67 | 0.93* | 0.54 | 0.62 | 0.92 | 0.12 |
| and its list in flight (overlap.md, stage 1) | 1.19 | 0.57 | 0.93* | 0.53 | 0.62 | 0.91 | 0.11 |
| and the flags history holding only what's read | 1.18 | 0.57 | 0.88 | 0.54 | 0.61 | 0.91* | 0.11 |
| Tekken Tag | 0.73 | 0.69* | 0.13 | 0.23 | 0.26 | 0.40 | 0.11 |

Before that, at `8407059`, drawing was one stage and the longest in both heavy scenes: 1.17 in
Gran Turismo 4, whose run was 1.69, and 1.31 in Shadow of the Colossus, whose run was 1.59.

And the playable machine's two heavy scenes: Gran Turismo 4 1.89, with the EE 1.08, the
graphics side 1.29*, the GS 0.79 and drawing 1.18; Shadow of the Colossus 2.00, with 1.36,
1.62*, 0.53 and 1.14.

What it says:

- **Every stage of both heavy scenes is under 1.00, since 2026-11-30:** the last over was
  Shadow of the Colossus's graphics side, 1.06 until VU1's flags were made only where they're
  read (realtime-mode.md, "VU1's flags only where a test reads them"), and 0.93 since. Three
  were over in each on 2026-11-29's morning. That's half the target.
- **And each run is well over its longest stage,** 1.29 against 0.87 and 1.22 against 0.93:
  the stages take turns. That's the other half, where they meet
  ([overlap.md](overlap.md)), and it's now all of what's left in both: 77.3% and 81.7% of
  real speed. The first stage of the overlap, built the same day, takes Shadow of the
  Colossus to 1.19, 83.8%, and Katamari Damacy from 0.56 to 0.47, 211%. Its second stage
  gave 2.5% more and isn't kept: with the first in, that run is the graphics side's own work
  five sixths of the time (overlap.md, "Stage 2"), so what's left there is the stages
  themselves, the graphics side at 0.93 and drawing at 0.91.
- **The bar is by stage** ("The rules", above).

### Looking again at what was turned down, and at who waits for whom

On 2026-11-29, after two days in which the gains came from trips paid for each item, promises
coarser than what was known, and a stage too long for one thread, and not from faster code:
whether things turned down earlier by the run's speed would stand by their own stage, and how
the gap between each run and its longest stage is made up.

**The VU code experiments stand as they were.** Measured again by the graphics side's stage,
in the realtime machine, two rounds each:

| | Shadow of the Colossus | Gran Turismo 4 |
|---|---|---|
| As it is | 1.11 to 1.12 | 0.99 to 1.00 |
| MAC kept as vectors until the status is written | 1.11 to 1.12 | 1.01 to 1.02 |
| VF values held between instructions, constants kept across groups | 1.12 | 1.00 |
| the first of those alone, and the second alone | 1.12, 1.10 | 0.99, 0.99 |

No gain by stage either. VU1's code is near what this way of compiling gives, as was said then.
The flags written only where they're read no longer applies to the tree, and the GIF moved
beside the GS needs PATH1 and PATH2 sent across domains, which they aren't with the licences
that hand them straight to it; neither was measured again.

**Gran Turismo 4's gap is the graphics side working while the EE waits.** From
`scripts/profile-phases --emulator-args=--realtime`, which sorts each sample by what the other
domains were doing then, over 12 guest seconds:

| Thread | | | |
|---|---|---|---|
| EE | alone 18% | beside the graphics side 45% | held 37% |
| Graphics side | holding the EE 36% | beside it 32% | waiting 32% |
| GS | holding the EE 1% | beside it 44% | waiting 55% |

(Those were taken with a trace whose times were wrong, as below. Taken again on 2026-11-30,
with the outer products and the image runs in: the EE alone 23%, beside 46%, held 31%; the
graphics side holding it 31%, beside 33%, waiting 35%; the GS holding it under 1%. The same
picture.)

For over a third of the run the EE waits and the graphics side works. That's the stops: the
EE can't pass a VIF1 that may interrupt it. So in that third, what the graphics side does is
the run, second for second, whatever its stage's total is. What it's doing then: VU1's
compiled code 45%; **VU arithmetic done in C++ 14%**, the outer product (5.4%), square roots
and divisions, called out of the compiled code; the GIF 11%; VIF1 9%; VU1's dispatch 8%.

**For Shadow of the Colossus the tool and the run's own statistics disagreed,** the tool
finding the EE held 2% of the time and the statistics 43%. Found on 2026-11-30: since the
clock began reading the host's time from the processor's cycle counter (`HostTime`), a
trace's events started on that time and ended on the steady clock's. The two drift apart by
up to a part in a thousand, milliseconds in a run of seconds, and most waits last
microseconds: nine events in ten of that scene's trace ended before they began, and the tool
passed them over. Which way and how far they drift is settled anew each run, which is why
Gran Turismo 4's table came out near right. A trace now takes the steady clock for both ends,
which is also what the profiler's samples are set beside. With that, over 12 guest seconds:

| Shadow of the Colossus | | | |
|---|---|---|---|
| EE | alone 11% | beside the graphics side 56% | held 33% |
| Graphics side | holding the EE 39% | beside it 46% | waiting 15% |
| GS | holding the EE 2% | beside it 32% | waiting 66% |

The statistics of the same run have the EE waiting 42% and held 6.9 seconds of 17.3; the
tool's third is of a thread that also loaded the state. What the graphics side does while it
holds the EE: VU1's compiled code 51%, VIF1 14% (the whole UNPACKs 7%), the GIF 8%, VU1's
dispatch 7%, messages between domains 6%. Nothing in it stands out as the outer product did
in Gran Turismo 4: it is the scene's vertex work, at the pace compiled code goes.

What it comes to: the stage table says which thread is longest, and this says which of its
work is on the path. In Gran Turismo 4 that's a third of the run, and the arithmetic VU1 does
in C++ is the largest part of it that isn't already as fast as it gets.

*Taken up the same day.* The outer product is exact arithmetic, kept so even where the rest
is the host's, so doing it the fast way isn't the exact change it was put forward as: its
bits differ. It's a licence of the realtime machine's (realtime-mode.md, "VU1's outer
products"), where Gran Turismo 4's graphics side goes from 1.00 to 0.92 and its run from 1.45
to 1.38, 72.3% of real speed. The square roots and divisions are the same case, and smaller.

### The EE held by a GS that had nothing to say

Looked at on 2026-11-29, for Gran Turismo 4, whose run was 1.76 against a longest stage of 1.10.
The EE's 12 seconds of being held, in 20 of the guest's, split three ways: 5.3 behind the
graphics side, 1.2 behind the IOP, and **5.7 behind the GS**. Shadow of the Colossus had 4.9
there too.

The GS holds the EE back because it might interrupt it, and it tells the clock when it can't:
with every interrupt masked. Both games leave one unmasked, FINISH, which Gran Turismo 4
never raises in the race and Shadow of the Colossus raises once a frame. And the GS is the
last in the chain and behind with its work, so the EE waited for it to catch up through
thousands of register writes, none of which could interrupt anything.

FINISH and SIGNAL are raised by a write to those registers and by nothing else, and those
writes come through the GIF. So the GS now makes the clock a narrower promise
(`Clock::quiet_but_for`): with only those two unmasked, and past the last such write the GIF
sent it, and past any FINISH it's holding until drawing ends, it can send the EE nothing until
the GIF sends it more. It then holds the EE back no more than the graphics side does. It's
exact, in every machine with domains: no message comes at another time, and every frame and
check is as it was. A test has a follower fall behind on work, call the leader for one message
in five, and be heard at the same times with the promise as without, twenty runs over.

| | The run before | After | The EE held |
|---|---|---|---|
| Gran Turismo 4, realtime | 1.76 | 1.65, 60.8% of real speed | 12.1 s to 9.2 s |
| Gran Turismo 4, playable | 1.96 | 1.84 | |
| Shadow of the Colossus, realtime | 1.40 | 1.36, 73.0% | 10.4 s to 9.8 s |

The EE is still held 9 seconds in Gran Turismo 4, now all but one of them behind the graphics
side: that's the 81 stops a frame, where VIF1 may interrupt at any cycle.

### What still holds Gran Turismo 4's EE

Counted on 2026-11-29, with two lines of logging in the clock that aren't kept: each time the
leader is held, behind whom, at what guest time and for how long; and each message the
graphics side sends it, with its time.

The EE is held 8.0 seconds in 20 behind the graphics side. In those 20 seconds the graphics
side sends it 385,000 messages: 97,700 are VIF1's interrupts, the game's 81 stops a frame, and
288,000 are VIF1 and the GIF saying how much they've taken of what the DMAC sent them, so that
it knows it has room.

| Of the 8.0 seconds held, the time when | Nothing at all was coming | No interrupt was coming |
|---|---|---|
| for more than 4,096 cycles | 5.6 s | 7.5 s |
| for more than the lookahead, 16,384 | 1.7 s | 6.1 s |
| for more than 65,536 | none | 2.9 s |

- **What the EE is waiting out is mostly not the interrupts.** For 6.7 of the 8.0 seconds the
  next thing to come was a word about what had been taken, not an interrupt.
- **So a promise about VIF1's interrupts alone, as the GS now makes about its own, is worth
  1.7 seconds at the most,** a twentieth of the run. It would be exact: VIF1 interrupts only
  at a code with the interrupt bit, and whether one is in what it holds can be known.
- **With the words about room gone as well, 6.1 seconds,** nearly a fifth of the run. Those
  can't simply go: the DMAC's channel is the EE's, a list is three or four times what the
  queue to VIF1 holds, and when the channel ends is something a game can see. In the realtime
  machine the list could be queued whole, as [overlap.md](overlap.md) has it for Shadow of the
  Colossus, with the channel's end told by rule; Gran Turismo 4 reads that channel's CHCR
  twice a frame, where Shadow of the Colossus reads it 116,000 times, so it has less to lose
  by it. That and the promise together are the next thing to bound.

**Bounded the same day, and there's nothing there**
(`experiments/2026-11-28/gt4-whole-list-quiet.diff`). With the list queued whole, nothing said
of what's taken, and the graphics side taken to be quiet whenever VIF1 has raised every
interrupt it's been sent a code for, the race runs as it should, 1,199 pictures, and the EE is
held as long as before: 1.72 host seconds a guest second for 1.67.

The promise is never true when it would matter. Once the list is queued whole, all 81 of its
codes with the interrupt bit have been sent, so there's always one VIF1 hasn't reached. What
the EE would need is when VIF1 will reach the next, and the least that can be said from the
list is the words between them, a cycle each: about 2,800 cycles, where the stops are 26,000
apart. The rest of the gap is VU1's programs running, which only running them tells. So the
6.1 seconds were the time between stops as it turned out, not time anything could have
promised beforehand.

That closes the exact way for Gran Turismo 4's remaining holds. What's left to it is the
guess, each stop taken to come where it did the frame before ([overlap.md](overlap.md),
"Gran Turismo 4"), or its stages' own cost, the EE's first, at 1.12.

### The EE's stage in Gran Turismo 4: a trip for each quadword

Profiled on 2026-11-29, as that scene's longest stage, at 1.12. Of the EE's thread at work: its
compiled code a quarter; **messages between domains a seventh**; the JIT's dispatch a seventh;
instructions handed to the interpreter a ninth, 17 million of them the FPU's branches and 12
million unaligned loads and stores; the DMAC and its neighbours a twelfth.

The messages are the DMAC's. In 20 seconds the EE sends 295 million, nearly all quadwords on
their way to the GIF and VIF1: Gran Turismo 4 sends about 3 megabytes of textures a frame
through PATH3. Each went from the DMAC's loop into its channel and from there to the clock
by a call of its own, with the route and the time looked up again for each.

A burst of a transfer now goes together (`Channel::push_run`, `Clock::send_run`): up to a
burst's quadwords, read from main memory in one piece, pushed at one time and handed to the
clock as one run. The clock gets the same items in the same messages at the same times, so
it's exact, in every machine with domains: every frame and check is as it was.

| Realtime | The EE before | After | The run before | After |
|---|---|---|---|---|
| Gran Turismo 4 | 1.12 | 0.91 | 1.65 | 1.47, 67.4% of real speed |
| Shadow of the Colossus | 0.84 | 0.71 | 1.36 | 1.33, 75.1% |
| Katamari | 0.24 | 0.19 | 0.67 | 0.63 |

The EE's stage is a fifth shorter in Gran Turismo 4 and under 1.00 for the first time, and the
run 12% faster; in the playable machine it goes from 1.84 to 1.66. The graphics side is now
that scene's longest stage, at 1.03.

**And taken in as a run on the other side** (`Clock::set_stream_run`,
`Channel::push_remote_run_quietly`): the clock hands a message's quadwords to the reader's
channel in one go, as many as it has room for, where it asked the channel about each. Exact
again. The graphics side goes from 1.03 to 0.99 in Gran Turismo 4, under 1.00, and from 1.13
to 1.10 in Shadow of the Colossus; the runs from 1.47 to 1.44 and 1.33 to 1.31. With that
every stage of Gran Turismo 4 is under 1.00, and what's left of its run, 1.44, is its stages
taking turns.

What was left on the EE's list there, each exact: the FPU's branches compiled and not handed
to the interpreter, and the unaligned loads and stores likewise.

**Both done on 2026-11-30.** LWL, LWR, LDL, LDR and the four stores, 14.5 million in Gran
Turismo 4's 20 seconds, read the word or doubleword the byte lies in through the fast pages,
and write it back for a store, as the interpreter's own do. Exact, in every machine: every
frame and check is as it was.

BC1F, BC1T and their likely forms ended a block, and the interpreter ran the branch and its
delay slot: 16.6 million times in Gran Turismo 4 and 12.9 million in Shadow of the Colossus.
Compiled as the other branches are, on FCR31's condition bit, with the interpreter behind
them where COP1 isn't usable, they compute the same and are charged a few cycles otherwise,
and that moves the playable machine's last frame of Shadow of the Colossus: the same view, a
moment apart (155,000 pixels differ, nearly all by 4 or less). No other playable frame moves
and no realtime one. A block charges a branch and its slot as a pair, by the rules a block is
costed with, where the interpreter charged the slot alone. They were a realtime licence
first; Naomi had the playable machine compile them too, and that frame is recorded again.

The random programs that set the JIT beside the interpreter have the FPU's compares, its
branches and all eight unaligned accesses at any byte among them now, compiled and with the
IR evaluated.

| Realtime, the EE's stage | Before | Branches | And unaligned accesses | The run |
|---|---|---|---|---|
| Gran Turismo 4 | 0.88 | 0.83 | 0.83 | 1.36 to 1.35 |
| Shadow of the Colossus | 0.69 | 0.66 | 0.67 | 1.28 |

The branches are 6% of Gran Turismo 4's EE, which was its longest stage; the run barely
moves, as the EE there is held a third of the time whatever its own work costs. The unaligned
accesses by themselves, four runs each way: 0.832 against 0.843, 1% of the stage and about
what two runs differ by. They stay as exact and sixty lines, and one fewer thing handed to
the interpreter. Gran Turismo 4's longest stage is now drawing, at 0.87. In the playable
machine, with the branches compiled, Shadow of the Colossus's EE goes from 1.20 to 1.18 and
its run stays at 1.95; Gran Turismo 4 runs at 1.63, its EE at 0.85.

**SQ's slow way, looked into the same day and left.** SQ took the slow way 6.4 million times
in Gran Turismo 4's 20 seconds, more than any other access, and SD a million. Nearly all go
to one page, 0x80001000: the kernel saves and restores the registers there at each
interrupt, some ten thousand a second, and the page holds kernel code the JIT has compiled
too. A page with compiled code is watched, so every store to it goes through the bus to be
checked against the blocks there, and none is in the fast tables. Bounded with those stores
going straight in, unwatched (`experiments/2026-11-30/ee-unwatched-stores.diff`): the EE's
stage 0.836 to 0.816 over three runs each, the run 1.34 to 1.30, each about what runs differ
by. A watch finer than a page would be a mechanism in the fast path of every store, for 2% of
a stage that's under 1.00: not built.

### The GIF's image data, a quadword at a time

Counted on 2026-11-29: what the GIF takes in 20 guest seconds, by path and by format.

| Quadwords | Gran Turismo 4 | Shadow of the Colossus | FFX's ruins |
|---|---|---|---|
| PATH1, PACKED and REGLIST | 167 million | 182 million | 53 million |
| PATH2 IMAGE | 0.1 million | 39 million | 23 million |
| PATH3 IMAGE | 221 million | none | 40 million |
| Everything else | 4 million | 15 million | 5 million |

More than half of what Gran Turismo 4's GIF takes is image data on PATH3: 184,000 quadwords
a frame, 2.9 megabytes of textures sent again each frame. Each was popped from the GIF's
channel by itself, with a word about room and a count of what had been taken, and became two
writes of HWREG for the GS, 32 bytes of message for 16 of data.

An IMAGE packet's data now goes as runs (`Channel::pop_run`, `Gif::on_gs_image`): up to a
burst's quadwords off the channel at once, told of at the same counts as one by one, and sent
to the GS as the quadwords they are, which it takes as the same two writes each. Exact, in
every machine with domains: a test has runs pushed and popped leave the same items and the
same words of what was taken as single ones, and every frame and check is as it was.

| Realtime | The graphics side before | After | The GS's registers | The run |
|---|---|---|---|---|
| Gran Turismo 4 | 0.92 | 0.80 | 0.79 to 0.77 | 1.39 to 1.36 |
| FFX's ruins | 0.35 | 0.32 | 0.24 | 0.73 to 0.71 |
| Shadow of the Colossus | 1.12 | 1.10 | 0.54 to 0.53 | 1.32 to 1.31 |

An eighth off Gran Turismo 4's graphics side, and 2% off its run: the image data isn't much of
what holds the EE. Its EE is now its longest stage, at 0.88.

PATH2's image data, all of Shadow of the Colossus's, didn't go that way: in a span VIF1 gives
a DIRECT's data straight to the GIF, a word at a time and each fourth a quadword. Done the
next day, in the realtime machine, where spans are: at a quadword's start VIF1 takes up to 128
whole quadwords of a DIRECT from its FIFO at once (`Vif::direct_run_to_gif`), as many as are
there and the span has room for, and the GIF takes them as it would each
(`Gif::take_run_directly`), an IMAGE packet's data among them going on as a run. Nothing the
game sees moves: every realtime frame is the one before the change, and a test has a DIRECT
with an IMAGE packet in it, whole and cut across arrivals, give the GS the same writes and data
as its words one by one.

| Realtime | The graphics side before | After | The run |
|---|---|---|---|
| Shadow of the Colossus | 1.10 | 1.06 | 1.31 to 1.28 |
| FFX's ruins | 0.32 | 0.29 | 0.71 to 0.70 |

4% of the stage that is Shadow of the Colossus's longest and its only one over 1.00, and 2% of
its run: under the bar by itself, and kept as the other half of one mechanism with the runs
above, with which it counts.

### The thread that draws

Looked at on 2026-11-29, as the longest stage in both heavy scenes. It's the GPU renderer's
own thread: it takes the GS's draws, makes each ready for the compute shader, gathers them
into batches and hands them to the GPU.

- **About three fifths of its work is on the CPU, and that is making draws ready:** a
  triangle's edges, its rows, and above all its gradients, which are exact and done in 128-bit
  division (`shading_of`, `through_reciprocal`, `toward_zero`, `gpu_primitive_of`,
  `GsTriangle::row`). Together about 70% of the thread's own instructions in SotC. The rest of
  its time it waits for the GPU.
- **A quarter of its samples were reads of the host's clock,** from waiting with a timeout
  while tasks are set aside, and from timing each batch. Its own timing now reads the clock
  the cheap way, as the machine's clock does. That's idle time, not work, and the stage didn't
  move.
- **Tried: the last column a triangle draws, bounded and not walked for.** The shader tests
  every pixel, so any column past the last would do, and finding the last walks every row.
  With the triangle's own bound, GT4's drawing fell 4% and SotC's rose 13%: SotC has many
  triangles that draw nothing, which the walk finds and the GPU otherwise has to. Walking the
  short ones and bounding the tall gave GT4 2.5% and SotC nothing. Not kept.
- **Tried: draws made ready on the GS's thread** (`experiments/2026-11-28/
  draw-setup-on-gs-thread.diff`), which has room: its stage is 0.46 and 0.72. Exact, and
  drawing fell to 0.78 and 0.84, under 1.00 in both. But the GS's rose to 1.49 and 1.37, by
  twice what drawing lost, and the runs were a quarter slower. The GS's thread is in the chain
  the EE waits on; the work is on the wrong side of it there. Not kept.

So the stage is the right size for two, and the second half wants a thread that nothing waits
on: draws made ready on a thread of their own between the GS and the GPU's, or the gradients
made cheaper where their values fit in 64 bits.

**Built, 2026-11-29: a thread that makes draws ready** (`GpuDrawing::prepare`). Everything the
GS submits passes through it in order; it makes each draw into what the shader takes and
hands them on, 64 at a time, to the drawing thread, which is left the batches and the GPU.
Exact: every frame and check is as it was. In the realtime machine:

| | Drawing before | Making ready | Drawing | The GS's registers | The run |
|---|---|---|---|---|---|
| Shadow of the Colossus | 1.31 | 0.64 | 0.87 | 0.46 to 0.52 | 1.59 to 1.47 |
| Gran Turismo 4 | 1.17 | 0.47 | 0.86 | 0.72 to 0.78 | 1.69 to 1.76 |
| Tekken Tag | 0.52 | 0.26 | 0.40 | 0.21 to 0.23 | 0.74 to 0.73 |

- **Drawing is under 1.00 in both heavy scenes,** and no longer the longest stage of either:
  that's now the graphics side in Shadow of the Colossus (1.22) and the EE in Gran Turismo 4
  (1.10).
- **Shadow of the Colossus is 8% faster, 68% of real speed; Gran Turismo 4 is 4% slower.** The
  two halves together are more than the one was (1.51 for 1.31, and 1.33 for 1.17), for the
  handing on, and the GS's own stage is up by 0.06 in both. Where drawing held the run up, as
  in Shadow of the Colossus, that's well spent; in Gran Turismo 4, whose run is held by how
  its stages take turns and not by drawing, it's a cost until that's dealt with. The other
  scenes are within 1%.
- **Three things it needed, each found by a scene getting slower.** A draw as the shader takes
  it is kept beside the queue's jobs, not in them, or the GS's thread pays for handing over
  jobs five times the size. The GS's thread looks at how much is in flight without taking the
  drawing thread's lock. And what isn't a draw goes straight to the drawing thread when the
  preparing thread has nothing in hand: a wait for drawing to finish otherwise wakes two
  sleeping threads in turn, which cost Tekken Tag, whose EE waits so 13,000 times, 8%.

### The stages again, 2026-12-01: the GPU, and Gran Turismo 4's palettes

With overlap looked into for both heavy scenes (overlap.md), what bounds them is their
stages. Profiled again in the realtime machine.

**The graphics side is as flat as it was.** Of its work in Shadow of the Colossus: VU1's
compiled code two fifths, VIF1 an eighth, messages between domains an eighth, the GIF a
twelfth, VU1's dispatch a fifteenth. Gran Turismo 4 the same with more in the GIF. Nothing in
either stands above the rest.

**The thread that draws spends most of its time off the CPU,** which a profile of the CPU
can't show: it has 8% of the samples for 0.9 host seconds of work a guest second. Timed by
the wall clock instead (`experiments/2026-12-01/drawing-probes.diff`), over 20 guest seconds:

| The drawing thread | Shadow of the Colossus | Gran Turismo 4 |
|---|---|---|
| Its work in all | 19.2 s | 17.8 s |
| Draws | 13.4 s for 27.7 million | 5.9 s for 16.0 million |
| Uploads | 3.2 s for 119,000 | 2.4 s for 207,000 |
| Loads of the CLUT | 0.1 s for 883,000, all on the CPU | 7.3 s for 1,160,000, all but 5,769 on the GPU |
| Within those: batches sent | 78,000 | 228,000 |
| and waits for the GPU to be done with one sent 16 before | 7.1 s, 62,820 of them | 4.4 s, 200,490 |

- **The GPU is close to being the limit.** A batch is waited for only when the 16 before it
  are all still running, and nearly every batch sent is waited for. `nvidia-smi` has the
  card 72% busy in Shadow of the Colossus at 83% of real speed, and 78% in Gran Turismo 4 at
  76%: at real speed Gran Turismo 4 would want all of it. Drawing's stage is mostly how much
  the GPU is given to do.
- **What cuts the batches.** Shadow of the Colossus: an upload that lands on pages the
  batch draws or reads, 33,000 times; a draw that reads what the batch has drawn, moves the
  target or draws what it reads, 21,000. Gran Turismo 4: the second of those 102,000 times,
  and a load of the CLUT from pages the batch has drawn, 84,000.
- **Gran Turismo 4 draws on the pages its palettes are on.** It points the frame buffer at
  texture memory and draws sprites there, in a Z format 640 wide, every frame; two pages of
  that take 700,000 of the CLUT loads. A page the GPU has drawn is the GPU's until it's read
  back, so every load from one is a compute dispatch of its own, 58,000 a second, where
  Shadow of the Colossus's are all a copy on the CPU. A quarter of them repeat a load whose
  pages nothing has touched since. Reading the pages back once they've stood undrawn doesn't
  serve: after 64 batches undrawn they come back 20,627 times and drawing takes half as long
  again, and after 1,024 it's 227 times and no different. The sprites are real, and they
  keep coming.

**Where that leaves drawing.** In Gran Turismo 4 two fifths of the drawing thread's time is
those loads, and what would take them off the GPU is knowing which part of a page the GPU
drew, not only which page: a mask of a page's 32 blocks for a sprite's rectangle, so that a
load whose own blocks weren't drawn is the CPU's. That's exact, and a mechanism. But drawing
doesn't hold that run today: the GS waits for the drawing thread 0.1 seconds in 26, and by
the sums in overlap.md the run is the graphics side's work and the EE's beside it. It would
come off the longest stage and off the GPU, and show in the run only once the others are
shorter. In Shadow of the Colossus the GS waits for drawing 2 seconds in 24.

## Where a guest second goes

Step 1 of the plan below, measured on 2026-11-28 at `f45c28c` with `scripts/profile-scenes
--layout one`: the whole machine on one thread, so that its parts add up, drawing on the GPU's
own thread beside it. Host seconds for each second of the guest's:

| | Shadow of the Colossus | Gran Turismo 4 |
|---|---|---|
| **The machine's thread, all told** | **3.89** | **3.49** |
| The EE's domain | 1.36 | 1.06 |
| The graphics domain (VIF1, VU1, the GIF) | 1.79 | 1.45 |
| The GS's domain | 0.55 | 0.76 |
| The IOP's | 0.15 | 0.18 |

And the same thread's time by what it's doing, from the profile:

| | Shadow of the Colossus | Gran Turismo 4 |
|---|---|---|
| **The guest's own code:** the EE's compiled blocks | 7.8% | 5.9% |
| VU1's compiled blocks, and the VUs' arithmetic | 15.9% | 15.2% |
| **Getting to it and out of it:** the JITs' dispatch and routines | 14.3% | 11.2% |
| Instructions handed to the interpreter | 8.8% | 3.2% |
| **The parts between:** VIF1, the GIF, the DMAC and the rest | 15.8% | 13.8% |
| The GS's registers, transfers and display | 8.1% | 12.1% |
| The IOP and its devices | 3.3% | 4.3% |
| **Keeping time:** messages between domains | 6.0% | 11.2% |
| The scheduler, fibers, events and waiting | 6.0% | 5.9% |
| Allocation, libraries, the kernel and what's unsorted | 13.5% | 16.4% |

What that says:

- **The compiled code is not what's slow.** The EE's blocks take 1.1 ns for each guest
  instruction in Shadow of the Colossus (5.4 billion of them in 20 seconds) and 2.1 ns in Gran
  Turismo 4: about five to ten of the host's cycles. But the EE's domain as a whole takes 5 ns
  and 10.6 ns an instruction. Under a quarter of the machine's time, 24% and 21%, is the
  guest's own code, the EE's and VU1's together.
- **The rest is paid by the item.** Shadow of the Colossus hands 200 million instructions to the
  interpreter in those 20 seconds, 134 million of them loads of a DMAC or VIF register that the
  game polls, and enters 220 million blocks through the dispatcher. Gran Turismo 4 sends 919
  million messages between domains, 46 million for each second of the guest's, most of them
  GS register writes on their way from the GIF, at about 8 ns each.
- **Nothing would double it alone.** With every message, the scheduler and all waiting free,
  the two scenes would take 12% and 17% less. The cost is spread over how finely every part is
  stepped, which is what [granularity.md](granularity.md) is about, and which a realtime licence
  can change where the exact machines can't.
- **Threads cost a half more work.** The same scene on four threads spends 112 seconds of
  processor time where one thread spends 78, for a run that takes half as long by the clock.

The mark to aim at, the same scenes in another emulator on this host, isn't measured: none is
installed here.

## The reference, profiled

Step 2 of the plan below, on 2026-11-28: the reference booting the BIOS to its menu, 1.5 billion
cycles, under `perf`.

- **It wasn't on one thread.** [layers.md](layers.md) says the reference's two domains share a
  thread; nothing had told the clock so, and the IOP's ran on a thread of its own, spinning
  while it waited for the EE, which is most of the time. `make_reference()` now asks for one
  thread. A boot alone takes what it did, 23 seconds; eight at once, as the checks run them,
  take 52 seconds each where they took 60, and every hash is as it was.
- **The EE's interpreter is three quarters of the thread,** and its timing is more of that
  than its work: issuing, fetching and retiring each instruction by the measured rules take
  34% of the thread, executing it 13%, and stepping to it 15%.
- **Reading the host's clock took 6%,** for the time `--stats` reports each domain running
  and waiting, read at every step. It's now read from the processor's cycle counter
  (`common/host_time.h`), and a boot takes 22.0 seconds where it took 22.9.
- **Runs side by side hold each other up, and it's cores, not the cache.** One boot takes 23
  seconds, four at once 30 each, eight 51 and sixteen 101, on eight cores. A boot alone keeps
  2.8 cores busy: one interpreting, and nearly two drawing, as the software renderer draws the
  menu's 60 pictures a second in bands on threads of its own. Eight of them want 23 cores of
  the host's 8, each with two threads. Among eight, a boot runs the same 860 billion
  instructions in 46% more cycles, 2.3 to a cycle where alone it runs 3.4, which is what two
  threads sharing a core cost; its cache misses rise from 134 to 215 million, too few to matter
  beside that. Giving each run one drawing thread doesn't help: drawing then holds the
  interpreter up.

So what bounds the checks' system stage is the processor time the reference takes, and the
software renderer takes two thirds of it in a boot: of a drawing thread's time, reading texels
is 27%, sampling a level 19% and the band's own loop 28%.

**The software renderer's texel reads, bounded and left.** With every texel read made free, by
returning a made-up colour without touching VRAM, a boot's processor time falls from 62.8 to
48.0 seconds; a boot alone takes what it did, as the interpreter's thread is what it waits
for; and eight at once take 41 seconds each where they took 51. So a perfect texel path would
shorten the checks' system stage by a fifth at the very most. The path as it is has no hot
spot: a texel is found through its format's page table and read and unpacked inline, about a
hundred instructions spread evenly, four times for a filtered pixel. Taking a real part of the
fifth needs each texture decoded once and kept, with something to throw it away when VRAM
changes under it, which is the kind of machinery the reference is there to be without.

**The interpreter's timing, looked at and left.** Of the EE's thread in a boot, the timing
model takes about 30%: working out when each instruction issues (18%), retiring it (7.5%),
spending its cycle, which also counts COP0's Random down (3.6%), and the caches' tags (1.5%).
Executing the instruction takes 13% and stepping to it 15%. The model is a scoreboard of when
each register is ready, kept for every instruction, and its code is already short: a few
dozen operations with nothing repeated. Small things could be had, each under the bar: Random
worked out when it's read, not counted each cycle, which changes what a saved state holds; the
checks `step()` makes for a breakpoint, a poll and an interrupt before every instruction.

What would take a real part of the 30% is the timing of a run of instructions worked out once
and used again whenever the run starts from the same state: every operand ready, the same
place in the fetch, no wait inside it. That can be exact, since everything the timing depends
on can be tested, but it's a second way through the timing that must always agree with the
first, in the machine whose point is to have one. It isn't begun; if it's wanted, it wants a
design first, and a count of how often a run starts so.

**An IPU suite is the interpreter again.** `bdec-intra-big`, 2.5 seconds: one thread, 55% of
it issuing, stepping, fetching and retiring instructions, the IPU's own decoding 0.2%. Nothing
there that shouldn't be running.

So the reference is about as fast as a simple, exact machine gets on this host. What's left
in it is structure, a cache of textures or of timings, and each is a second path that must
agree with the first: realtime's kind of work, not the reference's.

## Measured and not taken

| Idea | What it came to |
|---|---|
| The graphics domain promising when it could next interrupt the EE | Built and exact, no faster: the EE's waits moved into reads of VPU_STAT |
| The GIF moved beside the GS | A few percent in most scenes, Shadow of the Colossus 21.5% down to 17.5% |
| Skipping loops that wait on a timer or a status register; batching stream items | Each exact, none measurably faster |
| Traces across blocks in the EE JIT | Built twice, exact, and no faster or slower: what a trace saves the host already predicts |
| Values kept across a block (the stage 3 pass) | Sonic 5%, the rest nothing |
| COP0's moves compiled | Shadow of the Colossus under 1% |
| VU1's operands kept in host form across a region | About 1.6 s of 36.4 s left to save, for a second version of every block |
| VU1 in longer bursts; ACC kept in a register | No difference |
| Data moved coarsely but exactly: VIF1, PATH1 and the GIF in larger steps | 6.3% of Shadow of the Colossus's graphics work at most |
| VIF1's codes before a program recognised by shape and unpacked whole | By hand for Shadow of the Colossus's commonest family: exact, 74% of programs, 4% of the run. Built generally afterwards, by UNPACK and without shapes: see "The realtime machine" |
| VU1's programs taking no guest time | Shadow of the Colossus a third slower: the EE meets the graphics side sooner and more often |
| A lag on what the graphics side sends the EE | The games wait for those signals, so they slow by as much in guest time |

## The realtime machine

`--realtime` is the playable machine with licences ([realtime-mode.md](realtime-mode.md)), and is
as deterministic as the other two. Ten are taken, each switched alone by `--licences`
(realtime-mode.md has each one's gain and what it moves):

| `--licences` | What it does | What it gave |
|---|---|---|
| `lookahead` | A lookahead of 16,384 EE cycles rather than 8,192 | 2% to 11%, every frame the playable machine's. At 32,768 Gran Turismo 4's race began 15 seconds early, which only the frame showed |
| `steps` | Coarser steps for VIF1, VU1's bursts, PATH1, the GIF and the DMAC | With the lookahead, 7% to 19% when it was taken |
| `path1` | PATH1 straight into the GIF, its packet read whole at the XGKICK | 3% to 6% |
| `unpack` | VIF1's UNPACKs in bulk | 3% to 6% |
| `span` | VIF1 and VU1 in spans of 1,024 cycles, an UNPACK whose data has all arrived done in one piece | 6% in Shadow of the Colossus and 4% in Final Fantasy X's ruins, then 8% off Shadow of the Colossus's graphics side |
| `polls` | Poll loops that ask through a call skipped | With `idle`, 5% in Shadow of the Colossus |
| `idle` | A thread that only spins on system calls not run | Shadow of the Colossus is the only scene with one |
| `outer` | VU1's outer products with the host's floats, as the rest of its arithmetic is | 8% off the graphics side in Gran Turismo 4 and 5% off its run; more in Final Fantasy X and Katamari |
| `flags` | VU1's flags made only where a test can read them | 14% off the graphics side in Shadow of the Colossus, 17% in Final Fantasy X's ruins, 5% in Gran Turismo 4 |
| `overlap` | A frame's list in flight: its end and FINISH told by rule, the graphics side and the GS not holding the EE meanwhile | Shadow of the Colossus 1.22 to 1.19, Katamari 0.56 to 0.47; the other six scenes fly nothing |

## The plan, agreed 2026-11-28

*Where it stands on 2026-12-01:* steps 1 to 3 are done, and step 4 has taken ten licences,
which with the exact changes found on the way brought Shadow of the Colossus from 58% to 84%
of real speed and Gran Turismo 4 from 59% to 76%. Of the directions below, the poll answered
by rule became the overlap's first stage; running ahead on a guess and a second renderer
hadn't been; the second was bounded that day at 13% and 12% with drawing free ("A renderer
that costs nothing", above), so it isn't the lever the mark first made it look. The plan is kept as it was agreed, with what came of each part in
italics.

The two heavy scenes won't reach real speed in the exact machines: the bounds above say so.
That isn't the hardware's limit. Other emulators run both games at full speed on processors
like this one, so the cost is our design's, chiefly exact timing between the EE and VU1, and
the question is how little of that exactness real speed needs. Both games are known as hard
ones, which is why they're in the benchmark; six of its eight scenes already run at real speed
or better.

So speed is now also an experiment, beside accuracy and not in place of it: what it takes to
reach real time, measured and written up as the hardware is.

**What each machine is for:**

- **The reference: efficiency, with no shortcuts.** Everything else is held to it, so a gain
  there can't cost accuracy, and its speed (8% to 17% of real) is what bounds the checks'
  boots and the IPU's suites. Profiled on 2026-11-28, and near what a simple machine can do
  ("The reference, profiled" above).
- **Realtime: the experiment.** Each departure from exactness is a licence with a name and
  three numbers: what it gains, what it costs in code, and how far it moves a run from the
  playable machine's. The table of those is the result.
- **Playable: exact, and fed by realtime.** A licence that turns out to change nothing a game
  can see, or that a little more work makes exact, moves down. The coarser steps for VIF1, VU1
  and the GIF went that way already: tried as a licence, and the exact part taken.

**What that needs that isn't built:**

- Licences switched one at a time, where `--realtime` is one bundle, so each is measured alone
  and with the others.
- A stronger score for how far a run has moved. Today it's the last frame against the playable
  machine's, which caught Gran Turismo 4's race starting 15 seconds early only because the
  frame happened to show it. Milestones and several frames through the run, as the outcome
  checks already hold the playable machine to the reference.

**The order:**

1. *Done: see "Where a guest second goes" above, and for the mark, "The yardstick".* **Measure where a guest second goes,** in host time for each unit of guest work, and split
   between the guest's own code and the machinery of exact timing: events, stops at block ends,
   devices caught up. In Shadow of the Colossus the EE alone takes about 1.5 seconds of host
   time for a second of the guest's, and how much of that is machinery isn't known. With it,
   the same two scenes in an existing emulator on this host, as a measured mark to aim at.
2. *Done: see "The reference, profiled" above.* **Profile the reference** on a boot and an IPU suite, for costs left since it was made
   simple. Whatever is found shortens every run of the checks.
3. *Done 2026-11-28: [realtime-mode.md](realtime-mode.md), "Divergence".* **The switch and the
   score** above. `--licences` takes them one at a time, and a run is scored by a frame each
   second and its milestones. The four licences taken give 13% to 15% together on the heavy
   scenes, none more than 6% alone, and move nothing that lasts.
4. **Licences, in the order step 1 points to.** The two already bounded are the bulk graphics
   executor (ceilings of about 69% and 77%) and the EE's view of the graphics side moved apart
   from it (about 55% and 66%, as measured before the first). Neither reaches real time alone.
   *Bounded again on 2026-11-28, three stages of the executor built
   ([granularity.md](granularity.md), C7):* what's left of it would take the graphics side's
   work from 25.5 seconds to 15.3 at best in Shadow of the Colossus, 81% of real speed, and
   past the EE's in Gran Turismo 4. Shadow of the Colossus needs that and overlap together.
   The stage left is the graphics side run as one loop, as the EE is, in place of events.

**Directions that might be new,** none bounded yet:

- *Bounded 2026-11-28 at 78% of real speed in Shadow of the Colossus and 92% in Gran Turismo
  4, from 57% and 59%, and then found not to be a fixed rule's to give:
  [realtime-mode.md](realtime-mode.md), "Bounds taken". Shadow of the Colossus waits once a
  frame for its one transfer to end and its drawing to finish; Gran Turismo 4 is stopped by
  VIF1 81 times a frame. Each waits for a time that only the graphics side's work yields, so
  overlap needs that time guessed, from the frame before, which is the next direction's
  ground. Tried on Shadow of the Colossus as a read of CHCR alone: not one of 832 frames
  changes its length. Designed in [overlap.md](overlap.md): the list sent whole, its end and
  FINISH told by rule, and the graphics side quiet towards the EE within a frame. By the
  model, 79% of real speed, and 83% with the EE's wait skipped. Bounded crudely on
  2026-11-29: the game runs as it should and no faster, because the EE's ten seconds beside
  the list are its idle loop, three system calls a turn, and the graphics side can't pass an
  EE that crosses guest time that slowly. Overlap and a cheap idle are worth having only
  together, and bounded together they still weren't enough: the graphics side must also be
  let ahead of the EE, and then the GS and its drawing are what the EE waits for. The two
  skips of the EE's waiting, alone, give 5% ([overlap.md](overlap.md)).*
  **The game's poll answered early, by a fixed rule.** The games take turns because their own
  code waits for VU1; elsewhere the wait is removed by telling the EE that VU1 has finished,
  which makes a run depend on how the host's threads fall. VU1 given a fixed latency in guest
  time would overlap the two sides and leave every run the same: a licence that can be stated
  exactly.
- **Running ahead on a guess, and going back.** The machine is a conservative parallel
  simulation, weakest where two sides can promise each other nothing, as here. The other
  classic kind lets each side run on and rewinds it when it guessed wrong, which would be
  exact and overlapped. It helps only where the game's wait isn't a true dependence, and
  rewinding an EE is dear: how often the guess would fail is the first thing to count.
- **Two renderers on purpose.** The compute renderer that draws by the console's rules stays
  in the reference and the playable machine; realtime could rasterise on the GPU, held to the
  exact one frame by frame, so that what it gives up is a measured difference in pictures.

**What it may come to.** Step 4 is weeks of work, and its known ceilings are under real speed
on this host. That real time needs more than these licences, or a later processor, would be a
finding too. Many small changes in the exact machines, each under the bar of 5%, stay refused
there by the rule above.

## Where the detail is

- [realtime-mode.md](realtime-mode.md): the realtime machine, its licences, bounds and
  divergence.
- [overlap.md](overlap.md): the EE beside the graphics side, the stage built, the stage taken
  out, and Gran Turismo 4 traced and counted.
- [granularity.md](granularity.md): one machine at three grains, and the ideas for going
  coarser.
- [jit-ir.md](jit-ir.md) and [vu-programs.md](vu-programs.md): the IR and its back ends, and
  VU1's whole-program compiler, each with its stages as built.
- [experiments/README.md](../experiments/README.md): every change tried and taken out, as a diff
  with what it showed.
- [history/](history/README.md): [realtime.md](history/realtime.md), the work towards real time
  in the exact machines, step by step; [graphics-domain.md](history/graphics-domain.md) and
  [decoupling.md](history/decoupling.md), the graphics domain's time and the EE running ahead;
  [milestones.md](history/milestones.md), M9's measurements as they were taken.
- [testing.md](testing.md): the benchmark, `scripts/profile-scenes` and `scripts/profile-phases`.
