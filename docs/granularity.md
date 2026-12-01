# Granularity: one machine, three settings

A design and a list of ideas, 2026-11-26, to be measured and built over time. Of it, A1
(coarser steps) and three stages of C7 (PATH1 straight into the GIF, UNPACKs in bulk, VIF1 and
VU1 in spans) are built, as licences of the realtime machine, the exact part of A1's steps went
into the playable machine, and B4 was measured and closed;
"Order of work" at the end has where each idea stands. [layers.md](layers.md) has the reference and the playable machine,
[realtime-mode.md](realtime-mode.md) the realtime machine, and [realtime.md](history/realtime.md) the
bounds that led here: every lever on the machines as they are was found small, because the cost
is in how finely they model the PS2, spread over every part, not in any one of them.

## The idea

The playable machine does the reference's work at the reference's grain: VIF1 a word at a time
with VU1 caught up before each, PATH1 a quadword every three cycles, the GIF sixteen an event,
every crossing of domains a message. In SotC's graphics thread VU1's compiled code is about 30%
and that machinery the rest. Faster emulators don't do it more quickly; they don't do it: a VIF
transfer unpacked at once, a VU1 program run to its end, the GS handed whole packets.

So granularity becomes a setting of the one machine, as threads and the JIT are now:

- **The reference** runs at the finest grain, as measured: the definition.
- **The playable machine** is the tuned midpoint: as coarse as is proven to change nothing, by the
  checks that already hold it (`=1`, `=cut`, `=interp`, `~ref`). Where coarser steps are exact,
  it takes them.
- **The realtime machine** runs coarser still, each coarsening a licence, measured for its gain and
  how far it moves a game (realtime-mode.md).

Where a coarse path needs code of its own, it's held to the fine one as the JIT is to the
interpreter: the same decoders and helpers shared, one written to be simple and the other to be
fast, and tests that compare them result for result. The JIT and Vulkan are the precedent: two
implementations, planned so that they overlap, each keeping the other honest.

## The ideas

Grouped by how each keeps the coarser path honest. Each says what it needs, how it's checked, and
what to measure first.

### A. Granularity as a dial: the same code, different settings

**A1. A quantum for every unit.** The step sizes that are constants now become one
`Granularity` setting, passed as `PlayableSettings` is: VIF1's words an event (`burst_words`,
32), VU1's burst (`burst_instructions`, 128) and whether it stops at a write that's due, PATH1's
quadwords an event (`burst_kick_quadwords`, 8), the GIF's (`burst_quadwords`, 16), the DMAC's
bursts (16) and the feed's (8), and how often VU1 is caught up to VIF1. The reference keeps today's
values; the playable machine takes whatever is proven to change nothing; realtime takes large
ones. One path for all three, so the coarse one never goes stale.
*Checked by:* the playable machine's values held by `=1`, `=cut` and the frame hashes as now; a
new check that each of its quanta at twice and half gives the same run where it should;
realtime's by `~realtime` and `benchmark --realtime`.
*Built, 2026-11-26:* `Granularity` in `src/machine/ps2.h`, each device's steps a setting, the
playable machine at the old values (every frame and check as before), realtime coarser as a
licence (realtime-mode.md, "Licences taken"), `--quanta` to measure others. SotC 44.3% to 51.2%
of real speed in realtime, GT4 46.9% to 55.7%, FFX's ruins to 102.9%; seven of eight frames the
same, SotC's by 0.000. Not the 69% ceiling: a profile with them on finds the scheduler 4.5% and
VU1's dispatch 9.2% of the thread rather than 6.3% and 11.6%, but the rest paid by the item.
GT4's and the ruins' frames came out the same even with VU1 caught up once an event, so some of
these steps may be exact for the playable machine too, which its checks can find.
*The playable machine's steps, 2026-11-26:* VIF1's 512 words, VU1's 4,096-cycle bursts and
PATH1's 64 quadwords keep its work exact and change only when things happen, as its rule allows
(layers.md), and it takes them: every check, `~ref` included, as before; seven of eight benchmark
frames the same and SotC's changed (9f363f6b), the same threaded, on one thread and cut short;
the census the same scenes. SotC 44.3% to 45.7%, Katamari 112.5% to 118.7%, FFX's ruins 95.8% to
98.0%, others 0% to 2%. The DMAC's 64 quadwords gave most of what the four did together (GT4 52.8%,
Tekken Tag 126.5%, the ruins 101.2%) but made SotC's run depend on where runs stop: one thread
gave d0015e2c, cut short cf624f25.
*Found and fixed, 2026-11-26,* with the determinism log kept for it (`PS2EMU_DET_LOG`,
testing.md, "When two runs differ"): the EE's exceptions parted first, a SYSCALL 35 cycles late
cut short, and its blocks showed why: a block split 4, 1 and 1 where the plain run split it 8, so
charged 33 cycles rather than 30. The run cut short had stopped between cycles, its limit and its
pass each rounded on their own (`Process::cycles_may_pass`), and the two came to a cycle less
than the plain run's limit to the same event. The pass is now what's left of a run whose limit
was the later one, counted from now as the limit is. Every check and frame stayed as it was; with
the fix, the playable machine takes the DMAC's 64 too: SotC 45.1% to 47.2% of real speed
(0a9572f9, the same threaded, on one thread and cut short), GT4 47.7% to 52.3%, FFX's ruins 97.8%
to 100.2%, Tekken Tag 118.1% to 123.1%, the rest 2% to 3%; their frames the same. *First:* the coarse-movement bound
(`experiments/2026-11-26/data-movement-switches.diff`, 6.3% done wrongly) shows the steps
alone save little while the machinery around each step stays; A1 is worth most with A2.

**A2. Coarse time, exact order.** Every event keeps its place in order, but in realtime
timestamps round to a quantum of EE cycles (64, 256), so that events falling in one quantum fire as
a batch, and messages between domains travel a quantum at a time. The scheduler, messages and
catch-ups are over 20% of the graphics thread, nearly all of it per event. *Needs:* the scheduler
and the clock to take a quantum; devices whose behaviour depends on the exact cycle of an event
to say so, and keep it. *Checked by:* realtime's checks; in the playable machine, a quantum of 1
is today's. *First:* count events and messages per quantum in SotC at 64 and 256 (a probe), which
bounds what batching could save.

**A3. Settings measured per game.** Rather than a database of fixes written by hand, the census
and the `~realtime` checks find, for each game, the coarsest settings that leave its outcomes as
they were, kept like `tests/system/scenes.txt` with each entry's divergence beside it. *Needs:* A1,
and recipes for each game reaching enough of it. *First:* once A1 exists, a sweep of one quantum
over every recipe.

### B. Shortcuts that stay exact: for every machine that can take them

**B4. VU1's programs remembered.** Many programs run each frame on the same inputs: still
geometry, the same matrices. Kept by a hash of the program and of every word of data memory and
every register it reads, a program's output (the quadwords it kicks, and the registers and memory
it leaves) is emitted again rather than computed. Exact if the key covers everything read: a
program's reads are known from its region (vu-programs.md), or recorded as it runs the first
time. *Checked by:* the capture replays, and every frame hash, unchanged. *First:* the hit rate
on the 510 captures (`scripts/vu-captures --keep`): how many starts repeat program and inputs, and
what hashing costs against running.
*Measured, 2026-11-26, and closed* (`experiments/2026-11-26/vu1-memo-probe.diff`, VU1
interpreted, 20 s, each program's run keyed and compared with the last 64K): keyed on the program
and every word of memory it read before writing it (PATH1's reads included), SotC's 8.5 million
programs repeated 6.7% of the time, GT4's 1.1 million 56.7%; with the VF and VI values each pair
read added, 6.5% and 5.2%; with ACC, Q, I and P as they started too, 0.3% and 2.1%. GT4 reads the
same geometry again with other matrices in its registers, as the camera moves, so its outputs
really differ. At most about 5% of programs, under 2% of the graphics work before what checking
the inputs costs (124 to 630 words a program): not worth building. Katamari repeats 35%, nearly
all one program, at 113% of real speed already.

**B5. Domains that speculate and roll back.** The EE runs ahead of the graphics side, assuming its
signals (VIF1's DMA finishing, its interrupts) come when the same pattern brought them last time.
Right, which in a steady scene is nearly always, the two overlap beyond the lookahead and the run
is exact; wrong, the EE goes back to a checkpoint and runs again with the signal where it really
came. Optimistic simulation, as Time Warp does it. *Needs:* checkpoints cheap enough to take each
frame (pages copied on write, or `fork()` as the checkpoint), and every input to the EE from
outside known to the check. *Checked by:* every exactness check there is, since it must change
nothing. *First:* how predictable the signals are: in SotC and GT4, log when each arrives,
frame by frame, and how often the last frame's pattern would have been right.

**B6. Graphics traces, recorded and replayed.** The first time a pattern of building a frame
appears (a DMA chain's shape, its VIF codes, which programs run in what order), it runs at the
finest grain and is recorded; then it's compiled into one bulk operation, run when the same shape
comes again with new data, with anything unexpected going back to the fine path, as a JIT block
hands the interpreter what it can't do. *Needs:* a way to name a shape (the chain's tags, the codes,
the programs' starts) and to tell a repeat cheaply. *First:* in SotC, how often a frame's shape is
the same as a frame before it.

*Counted at a program's grain, 2026-11-28* (`experiments/2026-11-28/code-shapes-probe.diff`;
realtime, 20 guest seconds). A shape here is the VIF codes VIF1 runs up to and with one MSCAL,
MSCALF or MSCNT, their data left out: what's unpacked where, in what format, and which program
then runs.

| | SotC | GT4 | FFX's ruins |
|---|---|---|---|
| Programs | 8.54 million | 1.11 million | 465,000 |
| Codes before each | 7.6 | 16.7 | 8.7 |
| Different shapes in all | 308 | 1,683 | 147 |
| The commonest shape | 16.7% | 4.2% | 29.2% |
| The 16 commonest | 79.7% | 16.0% | 70.2% |
| The 64 commonest | 95.0% | 29.4% | 92.6% |
| The 256 commonest | 100% | 52.8% | 100% |
| The same as the one before | 8.9% | 13.4% | 20.2% |

- **SotC and the ruins draw with a few hundred shapes,** and 64 of them are 19 programs in 20.
  GT4 has more, since how much it unpacks follows the size of each piece of the track, and a
  thousand cover nine tenths.
- **A shape seldom follows itself,** so it would be found by what the codes are, not by
  expecting the last one again: the seven or so code words at places the shape fixes.
- **What a shape done whole could save is VIF1's own work:** in SotC 17% of the graphics
  thread, 5.6 seconds of the 24, which is 0.66 microseconds for the 7.6 codes and 23 vectors
  before a program. With all of it free the run would be 27.9 seconds, 72% of real speed; a
  plan that checks seven words and makes four copies might take most of it, for 66% to 68%
  from 60.6%. VU1's dispatch, 4% more, would go the same way if the plan held the program's
  first block.
- **It's the largest thing left on the graphics side that isn't VU1's code,** and the estimate
  before this one was five times too high (stage 4, above). So the first step, if it's taken,
  is the cheapest part alone: the commonest shape in SotC done by hand, 17% of programs,
  measured before anything general is built.

*Done by hand, 2026-11-28, and left there*
(`experiments/2026-11-28/sotc-shapes-by-hand.diff`). SotC's commonest shapes are one family, a
vertex list: a V4-32 header at TOPS, n positions and perhaps n normals as V3-32, n texture
coordinates as V2-16 with the row added, n colours as unsigned V4-8, then MSCNT, with n from 3
up. Recognised by its code words in the FIFO and unpacked from it in one call, with VIF1 left
as the codes one by one leave it:

- **It takes 74% of programs' codes,** 6.36 million of 8.54 million, and every frame is the
  same to the bit as without it.
- **It gives 4%:** 59.8% of real speed to 62.2%, the graphics side's 24.4 seconds to 22.1. So
  VIF1's work for those programs was about 4 seconds and doing it whole saves a little over
  half; for every shape, perhaps 3 seconds and 5% to 6%, not the 10% to 12% estimated.
- **Two cheaper things gave less.** The rest of a quadword unpacked in one call where it now
  goes a word at a time: under 1%, and it changes the playable machine's frame.
- **Built after all, 2026-11-29, and more simply than that** (`Vif::unpack_whole`), once
  changes were weighed by their own stage (speed.md, "The rules"). No shapes are recorded: in
  a span, any UNPACK of a plain kind whose data has all arrived is decoded and written
  straight from the FIFO in one piece, with the decoders the words one by one use, and the
  codes between them go the usual way. Plain is no mask, nothing to fill, not V4-5, the data
  as it is or with the row added, no interrupt after: nearly all of them. A test runs every
  format, sign, place in a quadword, mode and cycle both ways and finds VU1's memory and VIF1
  the same. Every scene's frames are what they were in the realtime machine. SotC's graphics
  side goes from 1.22 host seconds a guest second to 1.12, 8% of its stage, and its run from
  1.47 to 1.40, 71.7% of real speed; FFX's ruins and film gain 3%; GT4 nothing.
- **And a DIRECT's data the same way, 2026-11-30** (`Vif::direct_run_to_gif`): in a span,
  whole quadwords of a DIRECT go from the FIFO to the GIF as a run, and an IMAGE packet's
  data among them on to the GS as one. A test has the GS given the same either way. SotC's
  graphics side goes from 1.10 to 1.06 and its run from 1.31 to 1.28 (speed.md, "The GIF's
  image data").
- **What was said against it then:** Done generally it's a recorder and a plan for each shape, a second
  way through every UNPACK that must leave VIF1's state as the first does, for about 5% in
  the two games with few shapes and little in GT4. What's left of the graphics side's cost in
  SotC, with VIF1's part bounded at 3 seconds of 24, is VU1's own code (a third of the
  thread), the GIF's packets and the GS's writes; and under all of it the floor the EE sets
  (above).

### C. A second path, held to the first as the JIT is to the interpreter

**C7. A bulk graphics executor.** In realtime, VIF1, VU1 and PATH1 take a DMA chain and run it
straight through: unpacked into memory, each program run to its end, whole packets to the GIF,
with no event between. It shares the unpackers, VU1's compiled code and the GIF's packet parser;
only the scheduling is its own. *Checked by:* the capture replays, extended to whole chains run
both ways; `~realtime`. *First:* its ceiling: a captured chain timed through the pieces alone, as
the bulk path would run them, against the 81% of SotC's run the graphics thread is busy.
*Ceiling, from the profile, 2026-11-26* (SotC threaded, the graphics domain's thread, at 1b64fbb):
the work a bulk path keeps, VU1's compiled code 26.7%, unpacking about 6%, the GIF's packets 1.8%,
VU1's arithmetic in C++ 1.0% and about half of sending the GS's writes, is about 37% of the
thread; the machinery it drops, VIF1's, PATH1's and the GIF's pumps, VU1's dispatch and catch-ups,
the scheduler, messages and their callbacks, about 46%; waiting 17%. Done in bulk, the thread
would be busy about 40% of today's time rather than 83%, and the EE, busy 65% in SotC and 61% in
GT4, would set the pace: SotC about 69% of real speed rather than 45%, GT4 about 77% rather than
47%. Real time beyond that is the EE's own work (D10, D11).

**C7's design, 2026-11-26.** Not one replacement of the chain but stages, each a realtime
licence measured for its gain and divergence as the steps were, each falling back to today's path
where its conditions don't hold. Realtime's coarser steps already leave most of a VU1 program to
one burst; what's left is paid by the item. In SotC's graphics thread, with realtime's steps:
PATH1 into the GIF, the two pumps, their events and the GIF's callback for each quadword, about
10%; a message to the GS for each register written, about 6%; VIF1's loop by the word, 6.4%
beside the unpacking itself.

1. **PATH1 straight into the GIF.** What an XGKICK sends goes to the GIF's packet parser as it's
   read, in the same call, with no channel, callback or event between, while the GIF is idle or
   already on PATH1 and nothing waits in PATH1's channel; otherwise as now. And the packet is read
   whole at the XGKICK: a PS2 reads each quadword before the program can write over it
   (vu-hardware.md, "XGKICK's pace"), so reading it all at once gives what PATH1 would have read,
   for any program that writes over its packet no sooner than the console allows. The GS's writes
   then carry VU1's time rather than the GIF's.
   *Built, 2026-11-26* (`RealtimeLicences::path1_direct`, `Gif::take_directly`,
   `VuCore::kick_directly`; a packet past 1,024 quadwords goes on at PATH1's pace): every one of
   SotC's 192 million kicked quadwords went straight in, and 97% of GT4's. Realtime SotC 50.6% to
   52.7% of real speed, FFX's ruins 103.5% to 106.9%, GT4 55.1% to 55.6%; GT4's and the ruins'
   frames the same as before, SotC's by 0.000; check-system's outcomes as they were. The GIF's pump
   fell from 3.6% of the graphics thread to 0.9% and PATH1's from 3.4% to 0.3%; the thread waits
   21.8% of its time rather than 17%, and VIF1 (18.5%) and the GS's messages (about 7%) are what's
   left of the chain.
2. **The GS's writes in batches.** What one call of the parser writes goes to the GS as one
   message of many writes rather than one each, in order, at one time.
   *Built, 2026-11-27, in every machine with the GS in a domain of its own* (`Gif::on_gs_writes`,
   `Gif::send_writes`, `MachineBuilder::link_many`, `Clock::post_many`): not a licence, as it's
   exact. The clock already joined a run of calls of one handler at one time into one message;
   what each write still paid was the post itself, finding the route, reading the time and the
   latency. The GIF now holds what it writes for the length of a call, the pump's burst or the
   quadwords an XGKICK hands it at once, all at one time, and posts them together, so the clock
   gets the same messages, items and sequence numbers. Frames, check-system and the tests the
   same. GT4 50.6% to 53.0% of real speed in playable and 55.7% to 58.6% in realtime, SotC 45.9%
   to 47.8% and 52.0% to 54.3% (two rounds each, from one build, with and without), GT4's graphics
   domain busy 72% of the time rather than 78%; the other scenes within noise.
3. **VIF1's UNPACKs whole.** An UNPACK whose data is all in VIF1's FIFO is unpacked in one call,
   with VU1 caught up once before it, rather than a quadword at a time through the pump's loop.
   *Built, 2026-11-27* (`RealtimeLicences::vif1_bulk_unpack`, `Vif::unpack_in_bulk`): an
   UNPACK's quadwords in the FIFO taken one after another in the pump's fast path, and the DMA's
   feed into the FIFO untimed. Realtime GT4 55.6% to 57.2%, FFX's ruins 106.9% to 109.2%, SotC
   as it was; frames the same, SotC's within 0.000. With stages 1 and 3 the two sides are near
   even in realtime: the EE busy 69% of the time and the graphics domain 76% in SotC, 64% and 69%
   in GT4, 63% and 58% in the ruins, so the graphics side alone won't reach C7's ceiling; the
   EE's own work (D10) comes next.
4. **VU1's program to its end at MSCAL,** where nothing outside writes its memory meanwhile, which
   with VIF1 running behind the program in realtime it doesn't.

*Where the time goes after stages 1 and 3, 2026-11-27* (`profile-scenes --emulator-args=--realtime`,
threaded, at 5d3f1ea, the EE's traces taken out). Both sides still wait: in SotC the EE's thread
30.5% of its time and the graphics domain's 24.5%; in GT4 42.2% and 28.0%, so graphics sets GT4's
pace and, barely, SotC's.

- **GT4's graphics thread:** VU1's compiled code 21%; the GS's writes a message each, about 12.5%
  (`Clock::post` 8.2%, the GS register handler 2.6%, routing 1.7%); quadwords through a channel
  into the GIF, PATH2's and PATH3's, about 14% (the channel's callback 7.0%, the GIF's pump 4.4%,
  its attach callback 1.3%, `Gif::transfer` 1.0%); VIF 5.6%. Stage 2 is larger here than the 5%
  it was bounded at in SotC, and the GIF's other paths are the next most.
- **SotC's graphics thread:** VU1's compiled code 31%, VIF 16%, messages 7.8%, GIF 4.3%, VU1's
  dispatch 4.2%.
- **SotC's EE thread:** its compiled code only 20.4%, against the interpreter 14.8% (2.6% more for
  the JIT) and the JIT's dispatch 10.3%: blocks call out for 50 million MFC0s, 42 million MTC0s,
  11.4 million ERETs and as many SYSCALLs in 20 guest seconds, and after each ERET or SYSCALL the
  next block is found and the fast pages chosen again (`choose_fast_pages` 1.5%, `remember_page`
  1.2%, `check_link_epoch` 0.9%). This is D11's ground. GT4's EE has a tenth of the call-outs.
- **Quadwords between domains, 2026-11-27, built:** after stage 2, the stream's callback that puts
  each quadword the EE's DMA sends into VIF1's or PATH3's channel was the largest function left on
  GT4's graphics thread (7.3%; SotC 3.3%), waking the reader and calling its `on_data` for each.
  Every reader across domains only schedules or waits on data, so now a message's quadwords go in
  quietly (`Channel::try_push_remote_quietly`) and the reader hears once after them
  (`Channel::tell_pushed`, from the stream's `accepted` in `Clock::add_stream`): exact, in every
  machine with domains. Realtime GT4 55.5% to 56.6%, SotC 51.8% to 52.6% (two rounds each, one
  build, with a per-item switch that slowed both alike): about 2% and 1.5%, small, as what's
  left on the graphics side now is spread thin, no one part above 5% besides VU1's own code and
  unpacking.
- **VU1's own code, 2026-11-27, built:** GT4's hottest region (`vu1 0x1c50`, 95 KB of host code)
  holds about 260 float operations among 10,000 of IR, its samples spread flat across it: each
  operand clamped to a finite value (five operations; mostly needed, as most come from LQ), each
  result's MAC built for the sticky status (about twelve), and every constant vector they use
  loaded again from its pool each time, 1,647 loads. The IR builder now loads each constant once
  until a label, a group or a call, which values can't outlive (`Builder::vconstant`), for VU1's
  and VU0's code alike: exact (every test, frame and captured program the same). Realtime SotC
  55.7% to 57.7%, GT4 58.2% to 58.9% (two rounds, one build); with the rest since stage 1,
  playable SotC 50.7%, GT4 54.1%, FFX's ruins 107.1%, the film 116.6%, Katamari 124.4%, and
  realtime SotC 57.6%, GT4 59.3%, the ruins 120.6%.
- **VU1's own code, tried and not taken, 2026-11-27:** the MAC kept in vector form until the
  status is written (about eight host instructions an operation fewer), and VF registers' values
  remembered from one instruction to the next rather than stored and loaded again, each exact and
  neither faster (diffs and numbers in `experiments/2026-11-27/`). Keeping the constants
  across groups whose fallbacks can't write the registers made SotC 5% slower: the code is held
  back by the registers the host has, not by the work around each operation, nor by results
  going through memory. What would pay there is fewer values live at once, or an allocator that
  spills better; the next look is at what the allocator spills in the hot regions.
- **The allocator, looked at, 2026-11-27:** it counted a group's end as a call, its fallback's,
  so anything living past a group went to a stack slot when made and was reloaded from there at
  each use, though the fallback rarely runs. That, not the registers' number, was what made the
  constants kept across groups cost SotC 5%. Keeping such values in registers, saved round the
  fallback's call on its way alone (x64), took the cost away but gave nothing: with it, keeping
  the constants and VF values across groups, and neither, all ran the same (realtime GT4 59%–60%,
  SotC 57%–58%). So VU1's compiled code is near what this way of compiling gives: the float
  operations, their flags and clamps, with the stores the state needs. Committed after all, as a
  fix rather than a gain, in both back ends (`Allocator::begin_group` and `end_group`), since it
  was a trap for whatever came to keep a value past a group; a group first frees five registers
  and four vector ones, on the way both take, so that what's pinned inside it never leaves it
  short. It brought to light that the IR's evaluator stored the PC where a guest has none (an
  offset of -1, four bytes before the state); it skips it now, as the back ends do.

**The ceiling again, 2026-11-28,** with stages 1 to 3 built (`profile-scenes
--emulator-args=--realtime`, threaded, at 7665038; the runs' times from `--stats`). Of the
graphics domain's thread, by what a bulk path would keep and what it would drop:

| | SotC | GT4 |
|---|---|---|
| Waiting for other domains | 24% | 35% |
| **Kept:** VU1's compiled code | 31.2% | 20.9% |
| VU1's arithmetic in C++ | 1.3% | 6.1% |
| Unpacking itself | 7.8% | 4.1% |
| The GIF's packets parsed and the GS's writes posted | 5.2% | 7.7% |
| **Dropped:** VIF1's pump, codes and FIFO | 10.3% | 2.1% |
| The GIF's pump and channels | 1.5% | 4.6% |
| VU1's dispatch | 4.6% | 4.7% |
| Messages, the scheduler and events, less what's kept | 8.0% | 9.2% |
| Allocation, the kernel and the rest | 6.0% | 5.7% |
| **Busy now, for 20 guest seconds** | **25.5 s** | **20.6 s** |
| **With everything dropped gone** | **15.3 s** | **12.3 s** |

- **What's dropped is paid by the program.** SotC runs 8.5 million VU1 programs in those 20
  seconds, 10,000 for each of its frames and each about 300 cycles long, so the graphics
  domain spends 3.0 microseconds on a program: 1.8 on what a bulk path keeps and 1.2, about
  5,000 of the host's cycles, on getting from one to the next. GT4 runs 1.1 million, at 18.6
  microseconds each, 7.5 of them between.
- **Alone, at its ceiling, it brings SotC to 81% of real speed and no further.** The game is
  serial (realtime-mode.md, "What comes back, counted"): the EE's 9.4 seconds and then the
  graphics side's, 15.3 at best, make 24.7 for 20 of the guest's. VU1's compiled code alone is
  41% of the graphics side's work, and real speed with the game serial needs that side 2.4
  times as fast.
- **GT4 would stop being held by the graphics side,** whose 12.3 seconds are well under the
  EE's 21.7; what's left is the EE's own, and the 81 stops a frame.
- **Real speed in SotC needs both this and overlap:** with the graphics side a frame behind,
  it has to be 1.3 times as fast, which is the half of what's dropped here.

**Stage 4, as these say it should be: the graphics side run as a program, not as events.**
Stages 1 to 3 each took one hop out of the chain. What's left isn't a hop but the form: VIF1 a
pump woken by an event for a few words, VU1 started by an event and caught up by another, each
finding its place in the scheduler again, 10,000 times a frame. The form that drops it is the
EE's: one loop that reads a VIF code, unpacks, runs the program to its end through the
dispatcher once, hands its packets to the GIF, adds the cycles all of it took to the domain's
time, and goes on to the next code, leaving the loop only for what the other path must do: a
stall, an interrupt, a FIFO that's empty, PATH3 wanting the GIF, a program that outlasts the
slice. It keeps VIF1's and VU1's guest times as they are, where the VU1-instant bound gave
them up; what it gives up is where, within a program's cycles, another domain's message
lands. *First:* count how many of the programs and codes such a loop would take without
leaving, and what the leaving costs; then the design.

**Stage 4, counted** (`experiments/2026-11-28/graphics-loop-probe.diff`; realtime, 20 guest
seconds). For each VU1 program:

| | SotC | GT4 |
|---|---|---|
| Programs | 8.54 million | 1.11 million |
| Its cycles | 391 | 1,268 |
| VIF1's codes before it | 7.6 | 16.7 |
| of them UNPACKs, and their vectors | 4.0, 23 | 6.4, 148 |
| XGKICKs, and quadwords straight to the GIF | 1.2, 22 | 1.7, 113 |
| **Events:** VIF1's pump woken | 2.6 | 3.1 |
| VU1's run event | 2.0 | 4.4 |
| The GIF's pump | 0.35 | 6.0 |
| **Why VIF1's pump stopped:** a program started | 1.00 | 1.00 |
| Waiting for VU1 to end | 1.29 | 1.57 |
| Stalled, by a code with the interrupt bit | none | 0.47 |
| Waiting for something else | 0.31 | 0.06 |
| Its FIFO empty | 0.002 | 0.001 |
| Its burst used up | 0.016 | 0.007 |
| **How VU1's run events ended:** the program ended in it | 1.00 | 1.00 |
| With no program running | 1.00 | 2.83 |
| Stalled on an XGKICK | none | 0.60 |
| The burst used up, or cut at a write to its memory | 0.020 | 0.013 |

- **In SotC the loop would take 98 programs in 100 without leaving.** Every program ends in
  the first event that runs it, VIF1's FIFO is empty 21 times a frame of 10,000 programs, and
  nothing stalls. For that the scheduler now fires 4.6 events a program, each finding its
  place again, to run seven codes and 391 cycles: the 1.2 microseconds between programs.
- **GT4's programs are bigger and its events are the GIF's.** Six wakings of the GIF's pump a
  program are PATH2's and PATH3's quadwords, which the loop doesn't touch; 0.6 of a program
  stalls on a second XGKICK while the first is still being read, and 2.8 of VU1's events run
  no program, which is PATH1 reading at its pace. The loop would need PATH1's pace inside it,
  and would leave for the 81 interrupts a frame.
- **So it's worth designing, for SotC first.** There it can take most of the 10 seconds the
  ceiling above gives, which is 57% of real speed to about 75%; GT4's gain depends on the
  GIF's other paths, which are stage 5 if they're anything.

**Stage 4 built and measured, 2026-11-28: a twentieth, not a third.** The span below is in
(`Vif::set_span`, `VuCore::start_whole`, `RealtimeLicences::vif1_span_cycles`), with 4b, PATH2
straight into the GIF inside a span, which the first try showed it needs: DIRECT's retries
were most of the pump's wakings left. It's a licence of realtime's, at 1,024 cycles, kept on 2026-11-28 (below).

| Realtime, of real speed | Without | Span 1,024 | Span 4,096 | Span 16,384 |
|---|---|---|---|---|
| SotC | 57.1% to 57.6% | 60.8% | 60.3% to 61.0% | 44.0% |
| GT4 | 59.1% | | 58.7% | |
| FFX's ruins | 121.8% | | 126.6% | |

- **It does what it was built to:** in SotC VIF1's pump is woken 4.6 million times in 20
  seconds where it was 22.4 million, 98.7% of programs run whole at their MSCAL, and the
  scheduler's share of the graphics thread falls from 4.0% to 2.5%. Frames differ from the
  playable machine's by 0.000 at most, as before; the ruins' worst frame is closer (0.008
  where it was 0.047).
- **And it's worth 6% in SotC, 4% in the ruins and nothing in GT4,** where the estimate was
  30%. The graphics side's 25.9 seconds became 23.6, not 17. So the ceiling above was wrong
  in what it called dropped: VIF1's 17% of the thread is still 17% with the events gone. It's
  the work for each code and each word, the pump's loop, an UNPACK set up for five vectors, a
  kick begun for 22 quadwords, which a loop does as an event did. An event costs about 70
  nanoseconds here, not 300.
- **A span as long as the lookahead is far slower** (44%); at 1,024 cycles it gives what it
  gives at 4,096. Explained the same day, below: the two sides stop working at once.

**Why a long span is slow, 2026-11-28.** SotC, realtime, 20 guest seconds, by the span's
length, with the lookahead at 16,384 cycles:

| Span | The run | The EE running | held | Graphics running | waiting for the EE |
|---|---|---|---|---|---|
| 256 | 33.0 s | 25.0 s | 7.5 s | 24.2 s | 8.2 s |
| 1,024 | 33.0 s | 25.2 s | 7.3 s | 23.9 s | 8.5 s |
| 4,096 | 33.5 s | 25.4 s | 7.6 s | 24.2 s | 8.8 s |
| 8,192 | 35.0 s | 25.3 s | 9.3 s | 23.6 s | 11.3 s |
| 12,288 | 37.9 s | 25.3 s | 12.2 s | 24.4 s | 13.5 s |
| 16,384 | 45.6 s | 25.1 s | 20.1 s | 23.3 s | 21.7 s |
| 32,768 | 50.3 s | 25.3 s | 24.7 s | 23.9 s | 26.4 s |
| 4,096, the lookahead 65,536 | 32.0 s | 25.1 s | 6.7 s | 23.7 s | 8.1 s |

- **Neither side does more work; they stop doing it at once.** Each thread runs as long
  whatever the span. What grows is each waiting for the other, and it's the span against the
  lookahead that decides it: 4,096 under a lookahead of 65,536 is as fast as any.
- **The EE has 16 seconds of work of its own while a frame is drawn,** which shows only when
  the two stop overlapping. A span does its cycles' work at the time it starts. The EE may run
  a lookahead past that and is then held; when the span's work is done, the graphics side's
  next event is a span on, and it can't fire until the EE has worked its way there. With the
  span under the lookahead the EE always has room to go on while the graphics side works; at
  the lookahead and past it they take turns, and the EE's 16 seconds are added to the
  graphics side's 24 where they had run beside them.
- **Six of the 16 are the spinning, and ten are not.** With SotC's wait skipped by hand
  (`experiments/2026-11-24/sotc-call-poll-experiment.patch`, which still applies: 2 million
  skips, the slow loads 98.8 million to 3.9 million), the EE's thread runs 19.4 seconds where
  it ran 25.2. The run is as long as before, 33.1 seconds, since the graphics side is the
  longer; and a span of 32,768 is still slow with it, 47.2 seconds where it was 50.3. What's
  left to the EE during the wait is the kernel and the game's other threads: the loop that
  waits calls a function to read CHCR and the game makes 11 million system calls in the 20
  seconds, most of them here (discoveries.md, "Shadow of the Colossus spins through the
  kernel").
- **Why the EE's poll skip doesn't take the loop:** it goes through that call, and the skip
  knows a loop only as a run of instructions with a branch back. Known since 2026-11-24, when
  skipping it by hand, and then any pass that repeats (`patches/repeating-pass-skip.patch`),
  gave nothing; they still give nothing, for the same reason.
- **So SotC's run is the EE's work alone, about 9 seconds, and then the longer of the
  graphics side's work and the EE's during it:** 9.4 + max(23.9, 16) = 33.3 seconds, which is
  what's measured.
- **Which puts a floor under everything on the graphics side:** 9.4 + 16 = 25.4 seconds for
  20 of the guest's, 79% of real speed, however fast that side gets. With the spinning
  skipped the floor is the EE's whole 19.4 seconds, about real speed. The skip is worth
  building, for loops through a call, when the graphics side's 24 seconds are under 16; not
  before.

**Stage 4's design, 2026-11-28: a span.**

*What it is.* VIF1's pump already runs ahead of the scheduler's time inside one event: it takes
up to 512 words, a cycle each, keeping the time it has reached in `word_time_`, and schedules
itself again where it stopped. A span is that, carried across programs. The pump keeps a
cursor, the guest time VIF1 has reached, and goes on while the cursor is within the span's
length of the event's time, where today it returns at each MSCAL and each wait:

1. *A code,* as now, at the cursor, which moves on a cycle a word.
2. *MSCAL, MSCALF and MSCNT.* The program runs to its end there and then, in the same call,
   from the cursor plus the three cycles a start takes, by what `VuCore::run()` does for a
   burst (`run_cycles`, with PATH1's packets straight into the GIF as stage 1 has them). VU1
   is left as a burst that ended its program leaves it today: `ending_`, still reading as
   running, with the guest time its program ends at. No event is scheduled for that end
   while the span goes on.
3. *A code that waits for the program* (the next MSCAL, FLUSH, FLUSHE, MPG): if the program's
   end is known and later than the cursor, the cursor moves to it, VU1 is made idle as its
   end's event would make it, and the code runs. No wait, no waking.
4. *The span's end.* The cursor has passed the span's length, or the loop met something only
   the other path does. The pump schedules itself at the cursor, and VU1's end, if it's still
   to come, gets the event it would have had. From there everything is as it is today.

*What ends a span early,* each falling back to today's path at the cursor: VIF1 stalled (a
code with the interrupt bit, STOP, an error); its FIFO empty, or the feed not due; DIRECT and
DIRECTHL, which are PATH2's and need the GIF's choice of path; a program that doesn't end
within its burst, or stalls on an XGKICK the GIF can't take straight; a write to VU1's memory
from the EE due inside the program (`next_write`). In SotC those are 2 programs in 100 by the
counts above, but for DIRECT, which may be the "something else" VIF1 waits for 0.31 times a
program: if so, PATH2 straight into the GIF while it's idle is stage 4b, and is counted first.

*What it keeps.* Every guest time VIF1 and VU1 compute: when each code is read, when each
program starts and ends, how long VIF1 waits for it. A chain takes the cycles it takes today,
so the transfer's end, which SotC spins on, comes when it did, give or take the span.

*What it gives up,* which is the licence: order within a span. Everything a span does is done
at its event's time as far as the rest of the machine can tell.

- What it sends is stamped with the event's time: the GS's writes arrive up to a span early,
  as a burst's do now by up to a burst, and VIF1 takes quadwords from its FIFO up to a span
  early, so the DMAC may end a transfer that much sooner.
- What's sent to it lands after the whole span: a register the EE reads sees VIF1 and VU1 up
  to a span ahead (SotC reads them three times a frame), and data arriving in a span's guest
  time is found when the span is over, at the time it came.
- VIF1's UNPACKs land after the whole of the program before them, where a console interleaves
  them. Realtime's steps already do this within a VIF1 event; games double-buffer for it.

So the span's length is the licence's one number, like the lookahead's: `RealtimeLicences::
vif1_span_cycles`, none in the other machines, `span` to `--licences`. The lookahead is 16,384
cycles and VU1's burst 4,096; the first try is 4,096, about ten of SotC's programs, and then
a sweep, as the lookahead had.

*Why not a process,* as the EE is one: a fiber's switch for each time it yields, and the
graphics domain has none today. The pump's event already has the form; what changes is where
it stops.

*Determinism and states.* A span starts at an event and ends by guest state alone, so runs
repeat. Between events the state is today's, with VU1's held end; nothing new is saved but
that a span is on.

*Held by:*

- **A test that runs chains both ways** in one domain, with and without spans: VU1's memory
  and registers, the GS's writes in order, and the guest time the chain ends at, all the
  same. Made from the kinds of chain the counts show (UNPACKs and a program; a program that
  outlasts its burst; a stall; DIRECT between programs; an empty FIFO in the middle).
- **`benchmark --each-licence`** with `span` in the list, for its gain alone and with the
  rest, and the frames each second.
- **The transfer-times probe** (`experiments/2026-11-28`): each frame's transfer with spans
  against without, which should differ by no more than a span.
- **`~realtime`** in the checks, as for every licence.

*Order:* (a) VU1's whole-program run split out of `run()`, exact, with the tests as they are;
(b) the cursor in VIF1's pump, exact with a span of nothing; (c) the span, behind the licence;
(d) measured on SotC: events a program, the graphics side's seconds, the score, the sweep;
(e) 4b, if DIRECT is what's left; (f) GT4's part, PATH1's pace and a second XGKICK inside the
span, only if (d) says the form pays.

*What it should give,* from the ceiling above: in SotC the graphics side's 25.5 seconds toward
17, the run from 57% of real speed toward 75%. If (d) shows under a third of that, the cost
isn't the events and the span is taken out again. *(It showed a fifth: above.)*

*Held by:* `~realtime` and `benchmark --realtime`'s scores, the census, and for 1 and 4 the capture
replays: a chain of captured programs run both ways, the GS's writes compared. *First:* stage 1,
the largest and simplest, built crude to bound it.

**C8. A shadow on spare cores.** A realtime session uses about five of a desktop's threads. A
shadow runs the playable machine from the realtime run's periodic states, on the same input, and
says where they part while it's played: which frame, which unit. Determinism lets it bisect to
the first difference itself. Divergence becomes something watched all the time rather than only
in tests. *Needs:* states carried from realtime to playable, at least as far as the shadow must
go (realtime-mode.md, "Saved states"). *First:* none needed; it's built when there's divergence
worth watching.

**C9. The graphics domain as a pipeline.** VIF1, VU1 and the GIF as three domains on three threads,
with the clock's queues between them. Bounded at 13% to 19% before (history/graphics-domain.md), when
every quadword was a message; with realtime's quanta the messages are few. The same code, another
layout, as `--one-thread` is now. *First:* after A1 and A2, the same bound again.

### D. The EE

**D10. Traces and registers across blocks.** Blocks average five instructions, the EE's own
problem of grain. The pass that keeps registers across blocks (`experiments/stage3-pass`, Sonic +5%)
waits for traces through branches (jit-ir.md). Exact; every machine with the JIT gains.

**D11. The kernel's paths compiled.** Interrupts, ERET, SYSCALL and COP0's moves go to the
interpreter tens of millions of times in SotC. The BIOS kernel's common handlers, recognised and
compiled as routines, held to the real code by comparing what each leaves. Exact if the routines
are; first, which handlers and how often.

*Counted, 2026-11-27* (SotC in realtime, 20 guest seconds): nearly all of it is three system
calls the game makes in a loop, about 3.8 million times each: 0x2F (GetThreadId), 0x44
(WaitSema) and 0x42 (SignalSema). The kernel's handler for each reads Cause, Status and EPC with
MFC0 (50 million in all), writes Status and EPC back with MTC0 (42 million), and ERETs.
*First piece, built:* MFC0 of a register that's only held (all but Random, Count and the debug
and performance groups) and MTC0 of EPC and ErrorEPC compiled, under a check that COP0 is usable
(the kernel's mode, or CU0), the interpreter taking them otherwise; MTC0 of EPC no longer ends
its block. Exact (the random programs gained COP0 moves, and a test runs them in each mode);
69 million call-outs gone. Realtime SotC 54.0% to 54.8%–55.3% and Tekken Tag 132.7% to
133.2%–134.3%, from one build, two rounds each: below the bar, kept for being small. What's left,
MTC0 of Status (23 million), SYSCALL and ERET (11.4 million each), each ends a block; SotC's EE
is no longer its limit in realtime (busy 70% of the time, the graphics domain 76%), so the rest
waits until the graphics side is lighter again.

## Order of work

Each starts with its measurement, and is built only if what it could give, against the
complexity it adds and, in realtime, the divergence, is worth it (realtime-mode.md, "Licences").

1. **B4's hit rate:** measured, closed (above).
2. **C7's ceiling:** from the profile, SotC about 69% and GT4 about 77%, the EE's then the limit
   (above). A1 and A2 go at the same machinery with one path; C7 if they can't reach it.
3. **A1:** built, a realtime licence. **A2 next:** what's paid by the item, the GS's register
   writes a message each, a callback for each quadword, VIF1's and the GIF's loops by the word;
   then which of A1's steps the playable machine can take, and A3 over the census.
4. **B5's predictability** and **B6's repeats:** cheap to log, and they say whether the ambitious
   ones are worth designing.
5. **D10** when traces come; **C8** and **C9** when the rest make them pay.

## Open

- Whether the playable machine can take any coarsening at all without a hash changing, or whether
  the dial's exact range is only the reference's grain and realtime's is everything past it.
- Where in each device the cycle of an event matters to what it does (A2 must keep those exact).
- How states cross between machines with different quanta (realtime-mode.md, "Saved states").
