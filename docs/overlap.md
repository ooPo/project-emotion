# Overlap by a frame: the EE a frame ahead of the graphics side

Status, 2026-12-01: a design for a licence of the realtime machine
([realtime-mode.md](realtime-mode.md)), written 2026-11-29, with its work done for now.

- **Stage 1 is built,** as the `overlap` licence: a frame's list in flight. Shadow of the
  Colossus 1.22 to 1.19 host seconds a guest second, Katamari Damacy 0.56 to 0.47 ("Stage 1,
  built").
- **Stage 2 was built, measured and taken out:** the graphics side let ahead of the EE gave
  2.5%, because with the first stage in, Shadow of the Colossus's run is the graphics side's
  own work for five sixths of its length ("Stage 2").
- **Gran Turismo 4 was traced and its stops counted:** its two sides take turns, its 81 stops
  a field aren't the cost, and overlapping them needs a second design that isn't begun
  ("Gran Turismo 4").

The sections are in the order they were written, so those before "Bounded again" describe the
design and its first bounds before any of it existed.

## Why

Shadow of the Colossus is serial by its own code: it sends a frame's list to VIF1 and spins
until the list has been taken, so the EE and the graphics side never have work at once
([speed.md](speed.md), "What holds the two heavy scenes"). A run is the EE's own work, 9.4 host
seconds for 20 of the guest's, and then the longer of the graphics side's work (24) and what
the EE does while it waits (16): 33 seconds, 60% of real speed.

The game doesn't need the list finished to go on. It needs to be told when it finished, and
that can be told from the frame before: with the list's end read as the last list's length
after its start, not one of 832 frames changed its length in fields, and no frame's start
moved by more than 1,638 cycles (realtime-mode.md, "The guess tried on the game"). So the EE
can be told at once, and the graphics side can do the work a frame behind it in host time.
Then a run is the longer of the two sides' work, not their sum: about 25 seconds, 79%, and 24,
83%, if the EE's spinning is skipped too.

## A frame, as the EE sees the graphics side

From a probe of every read, write and message across domains, in thousands of cycles after a
vblank (`experiments/2026-11-28/guessed-end-switch.diff`, with reads and writes logged):

| When | What the EE does | Across domains |
|---|---|---|
| 21, 25, 35 | Reads VPU_STAT through COP2, VIF1_STAT and GIF_STAT, each 0 | Three sets of three reads, each waiting for the graphics side to reach the EE's time |
| 26 | Sends a short transfer to the GIF; writes PMODE, SMODE2, both DISPFBs and DISPLAYs, BGCOLOR and IMR | Eight writes to the GS, each waiting for it |
| 35 | Starts the list on channel 1 | Quadwords to VIF1, and what VIF1 has taken heard back |
| 1,170 | Takes the GS's interrupt, FINISH: masks it, reads CSR, writes CSR to clear it, unmasks | The interrupt from the GS; a read and three writes, each waiting for it |
| 35 to 2,830 | Reads channel 1's CHCR, 116,000 times | None: the DMAC is the EE's |
| 2,830 | The list ends | |
| 2,830 to 4,910 | The game's own work, then a wait for the vblank | None |

So there are three kinds of meeting.

- **The idle checks and the display's registers, just after a vblank.** By then the graphics
  side has had nothing to do for 2 million cycles. These stay as they are: they're where the
  two sides join, once a frame.
- **The list's end,** which the game watches CHCR for.
- **FINISH, a third of the way through the list,** and the four accesses to the GS's CSR and
  IMR that its handler makes.

The last two are what the EE must be given without the graphics side.

## The design

**1. The list goes to VIF1 whole.** Today the DMAC feeds VIF1's FIFO as it makes room, and
hears back what it took. With the licence, channel 1's quadwords go into a queue long enough
for a frame's list, at the DMAC's own pace, with nothing awaited from VIF1. VIF1 reads them in
its own guest time as it does now: in realtime the feed into its FIFO is already untimed, and
it's VU1 that paces it, not the data. So the graphics side's own timeline is today's.

**2. The list's end is told by rule.** Channel 1 reads as busy, and raises what it raises at
its end, when the transfer before it would have: its start plus the last list's length, as
the graphics side measured it, from the first quadword VIF1 took to the last. The first list
after a start or a load has no guess, and is waited for as now.

**3. FINISH is told by rule, and CSR and IMR are the EE's.** The interrupt is raised on the
EE's side at the list's start plus how long after the last list's start the GS raised it. The
EE keeps its own CSR and IMR for what the handler does: FINISH set by the rule and cleared by
the write, the masks as written. The GS still gets the writes, as messages, and still raises
its own FINISH, which is checked against the rule's and goes no further.

**4. The graphics side and the GS are quiet towards the EE within a frame.** The clock has
this already: a follower that says it will send the leader nothing doesn't hold it back
(`Clock::set_quiet`, which the GS uses while every interrupt is masked). With 1 to 3 they
send it nothing, so they say so, and the EE runs on to the next thing that waits for them:
the idle check after the next vblank.

**5. A guess that fails is counted, not undone.** When the graphics side reaches the list's
end, or the GS its FINISH, the time is compared with the rule's and kept for the next frame.
How far out each was goes in `--stats`. Nothing goes back: this is a licence, and what it
gives up is that a frame's length is the last one's.

## What it gives up

- **A frame's signals come when the last frame's did,** half the time within 13,000 cycles and
  once in a hundred frames 85,000 out. In the scene measured that changed no frame.
- **A picture's drawing may land after the flip that shows it,** if a list takes longer than
  the frame before's and longer than the game's own work covers. The game flips at a vblank,
  after the idle check, which waits for the graphics side: so within a frame's list the
  drawing is always done by the flip, and this shouldn't happen. It's the first thing the
  frames each second would show.
- **What the EE reads of the graphics side mid-frame is no longer its state.** SotC reads
  nothing there mid-frame. A game that does waits at the read, as now, and loses the overlap
  from there to the list's end, no more.

## What it should give, and what would stop it

| | Now | With 1 to 5 | And the wait skipped |
|---|---|---|---|
| The EE alone | 9.4 s | 9.4 s | 9.4 s |
| The EE during the list | 16 s | 16 s | 10 s |
| The graphics side | 24 s | 24 s | 24 s |
| **The run** | **33 s, 60%** | **25.4 s, 79%** | **24 s, 83%** |

From there every second off the graphics side is a second off the run, down to the EE's 19.4.

These are the model's figures, and the last three estimates here were high. What would make
this one wrong:

- The join after each vblank costing more than the idle check: the EE waiting there for the
  graphics side each frame is the design working, but a wait that's long is the graphics
  side still the limit.
- The EE's ten seconds during the list not being work that can run beside the graphics
  side's, for a reason not seen yet.
- Something the EE is sent mid-frame that the probe's 20 seconds didn't have.

## Order

Each step measured before the next, and the first two with no licence taken.

1. **Count what the DMAC raises at channel 1's end** in SotC (its interrupt, D_STAT), and
   whether the game reads any other of the channel's registers while it's busy. The probe
   says only CHCR.
2. **FINISH by rule, tried as the list's end was:** the handler run at the guessed time with
   the GS's own held back to it, to see that no frame changes. This needs the EE's own CSR
   first.
3. **The queue and the quiet,** which is where the speed is, behind a licence, `overlap`.
4. **The frames each second and the outcomes,** as for every licence; then other scenes of
   SotC, a fight among them.
5. **The wait skipped,** for loops through a call, once 3 shows the EE is the limit.

## Steps 1 and 2, done 2026-11-29

**1. What channel 1's end raises: nothing.** In SotC's 20 seconds the channel ends 832 times,
never with its interrupt unmasked in D_STAT nor its bit set in D_PCR. And the game reads CHCR
alone of its registers: 101.8 million reads, all but 3,551 while the channel is busy. Besides
them, while it's busy, it reads SIF1's channel a few hundred times and D_PCR twice a frame,
which are the EE's own. (The first count of these folded addresses together, and "CHCR" could
have been the scratchpad's channel; counted by whole address, it's channel 1's.)

**2. FINISH by rule changes no frame either**
(`experiments/2026-11-28/finish-by-rule-switch.diff`): the interrupt raised on the EE's side
as long after the list's start as the GS's own last came, CSR's FINISH bit kept by the EE,
and the GS's own taken as soon as it's told.

| | As it is | FINISH by rule | And the list's end |
|---|---|---|---|
| The game's frames | 833 | 833 | 833 |
| Of one field, and of two | 467, 365 | 467, 365 | 467, 365 |
| Frames whose length in fields differs | | none | none |
| The most a frame's start moves | | 1,515 cycles | 1,638 |
| Worst frame against the playable machine's | 0.000 | 0.000 | 0.002 |

The rule's FINISH is 23,000 cycles from the GS's own at the median, 59,000 nine times in ten,
478,000 at the worst, and before it 450 times of 831. With FINISH alone by rule the last frame
is the same to the bit as without.

So both things the EE must be given can be given by rule in this scene with nothing the game
does changing. What's left is step 3, where the speed is.

## Step 3, bounded before it's built, 2026-11-29: no faster

Done crudely first (`experiments/2026-11-28/crude-overlap.diff`): the long queue, the list's
end and FINISH by rule, CSR answered on the EE's side, and the graphics side quiet towards the
EE.

**It works.** The game makes its 833 frames, 467 of one field and 365 of two, 59.9 pictures a
second, every frame within 0.001 of the playable machine's. The EE is held by the graphics
side for 0.04 seconds in 20, where it was held 7.5.

**And the run takes what it took:** 32.5 to 33.0 seconds, 60.5% to 61.6% of real speed, with
SotC's wait skipped by hand or not. Marks of host and guest time on each side's events say
why.

| A frame | Of them | Host time | What happens |
|---|---|---|---|
| Of one field | 468 | 30 ms | The graphics side works 27 ms on the list; the EE is done in about 21 and waits at the idle check |
| Of two fields | 365 | 51 ms | The list takes the graphics side past the vblank in guest time; then the EE spins a field away |

- **The EE can be given the list's end; it can't be given the time.** In a frame of two
  fields the list really lasts 5 million cycles on the graphics side, past the vblank, where
  the EE sees it end at 2.6 to 3 million today: the last tenth of the list's data takes VIF1
  a third of its time. The game finds VIF1 busy at the vblank's idle check, which is true,
  and waits a field more. That check waits for the graphics side, and should.
- **The graphics side can't pass the EE either.** It may run to the EE's time and no further,
  as the EE may yet send it something. Between the list's end as the EE is told it and the
  vblank, the EE has its own work to do and then nothing, and its nothing is expensive:
  the game's idle loop is three system calls a turn, 55,000 turns a second (discoveries.md,
  "Shadow of the Colossus spins through the kernel when it has nothing to do"). So the EE
  crosses that guest time slowly, and the graphics side, with a list still to draw, is held
  to its pace: about 16 ms in each frame of two fields. And after the vblank the EE spins a
  whole field away, 12 ms, with the graphics side idle.
- **So the ten seconds the EE "works beside" the list are its idle loop,** and with overlap
  they stop being hidden. The EE's thread has 17.6 seconds of its own in the 20 with the wait
  skipped, of which the game's work is about 9.4.

**What this changes.** The model's 79% and 83% took the EE's time during the list for work
that could run beside the graphics side's. It's waiting that costs like work, and the two
sides' times are tied through it. The order is now the other way about:

1. **The EE's idle made cheap,** both kinds: the wait on CHCR through a call, and the idle
   thread's loop of system calls. Alone it gives nothing either, as the measurements of
   2026-11-24 and 28 showed, since without overlap the graphics side's 24 seconds are the
   longer.
2. **Then the overlap,** which with a cheap idle should give what the model said: a frame of
   one field in 27 ms and one of two in about 32, 24 seconds in all, 82%.

Neither is worth having without the other, and the first is the harder to do exactly: a turn
of the idle loop runs the BIOS's exception handler three times and leaves kernel state as it
found it. As a licence it could be less than exact: the idle thread's turns not run at all
while nothing can wake another thread. That's the next thing to bound, crudely, with the crude
overlap kept to hand.

## The idle skipped, and the graphics side let ahead, 2026-11-29

Bounded the same crude way, on top of the crude overlap
(`experiments/2026-11-28/crude-overlap.diff`).

**The idle thread, skipped by hand.** Its turn begins with GetThreadId from one place; with
the EE left idle at that call, but for one turn after each interrupt, so that it sees what the
interrupt left, the game runs as it did (59.9 pictures a second, frames within 0.001) on a
million system calls where it made eleven million. With the wait on CHCR skipped too:

| SotC, realtime, 20 guest seconds | The run | The EE's own work | The graphics side's |
|---|---|---|---|
| As it is | 33.0 s, 60.6% | 25.2 s | 24.1 s |
| The wait on CHCR skipped | 33.0 s | 19.3 s | 24.0 s |
| And the idle thread | 31.5 s, 63.5% | 13.7 s | 24.7 s |
| And the crude overlap | 31.6 s, 63.4% | 12.6 s | 24.4 s |
| And the graphics side let ahead of the EE | 29.1 s, 68.7% | 12.0 s | 23.4 s |

- **The two skips alone give 5%,** with nothing else: in a frame of two fields the EE no
  longer spins a field away while the graphics side has nothing to do.
- **Overlap still adds nothing to them,** and the marks say why: in a frame of two fields the
  list's heavy part is its end, in guest time, and the EE's own work comes before it. The
  graphics side may not pass the EE, so it has little to do while the EE works and the rest
  to do after. Quiet one way isn't enough; the two sides overlap only if the graphics side
  may also run ahead of the EE, which is sound while the EE has nothing to send it: in SotC,
  from the list's start to the next vblank.
- **Let ahead, crudely, the run is 29.1 seconds:** the graphics side then takes about 24 ms
  over any list. But done this crudely its guest times are wrong, since it runs on idle before
  its data has come, and the game makes 782 frames where it should make 833. Done properly
  the graphics side would run ahead only through data it holds, and would answer the idle
  check by the time it drained, not by where it has got to.
- **And then the next thing shows.** With the graphics side done in 24 ms, the EE waits
  another 17 to 19 ms at the vblank, at the writes to the display's registers, for the GS: its
  domain and the thread that draws, which has 23 seconds of work in the run, as much as the
  graphics side, and had been hidden beside it.

**Where that leaves it.** SotC's frame is four stages of about the same length, the EE, the
graphics side, the GS's registers and the drawing, and each place they meet makes two of them
take turns. Each relaxation here uncovered the next: the EE's hold on the graphics side, the
EE's idle, the graphics side's hold behind the EE, the GS behind the graphics side. The whole
run can't be shorter than the longest stage, about 24 seconds, 83%, and each step towards it
is a relaxation with its own rule to state and check.

*Built the same day, as two licences of realtime's that find their loops by shape and not by
address (realtime-mode.md, "The EE's waiting made cheap"): SotC 60.0% to 63.8%.*

What's cheap and stands alone is the first row but one: **the two skips, 5%, with no change to
how the machine keeps time.** The wait on CHCR needs the poll skip to follow a call; the idle
thread needs a turn shown to leave the machine as it found it, or a licence not to run it.

## Bounded again, 2026-11-30

Every stage of both heavy scenes is under 1.00 now, and each run is well over its longest:
what's left is the stages taking turns (speed.md, "Stages"). Who waits for whom, with the tool
that says so mended (`scripts/profile-phases`), over 12 guest seconds of the realtime machine:

| | The run | The EE working | The EE held | The graphics side working | Waiting for the EE |
|---|---|---|---|---|---|
| Shadow of the Colossus | 16.1 s | 9.6 s | 6.1 s | 12.5 s | 3.2 s |
| Gran Turismo 4 | 18.4 s | 12.0 s | 6.0 s | 11.4 s | 6.5 s |

If the two sides only overlapped, each run would be its longer side: 12.5 and 12.0 seconds,
22% and 35% less.

The crude overlap, carried to today's tree (`experiments/2026-11-30/crude-overlap-ported.diff`,
without its hand-made skips, which are licences now), on Shadow of the Colossus, two runs
each:

| Realtime, 20 guest seconds | The run | The EE | The graphics side | Drawing | The game's frames |
|---|---|---|---|---|---|
| As it is | 1.22, 81.7% of real speed | 0.67 | 0.93 | 0.92 | 833 |
| The crude overlap | 1.17 to 1.18, 85% | 0.49 | 0.92 to 0.95 | 0.93 | 833, within 0.000 |
| And the graphics side let ahead | 1.06 to 1.07, 94% | 0.47 | 0.84 to 0.85 | 0.88 to 0.90 | 742 and 746: wrong |

- **Overlap by itself is worth 4% now,** where it was worth nothing: the EE isn't held (0.9
  seconds in the run for 7), and its own stage is a quarter shorter, as it no longer crosses
  the list's guest time at the graphics side's pace. What it waits for instead is the idle
  check after the vblank, 12 seconds in all: the graphics side is still at work on the list,
  and that wait is the game's own.
- **The other 11% is the graphics side kept from passing the EE.** While the EE does the
  next frame's work its guest time moves slowly, and the graphics side, with the heavy end of
  the list still to do, may go no further than the EE has. Let past it, the run is 1.06. But
  the crude way lets it run on with nothing to do, so data arrives in its past and every
  list starts late: 742 frames, and not the same count twice.

**What letting it ahead properly would be.** Three rules, each a thing to state and check:

1. *Ahead through work it holds, and no further.* While a list is in flight, the graphics
   side's events may run past the EE's time, since they follow from data it already has. With
   no event left it stays where its last one put it, and doesn't move on with the EE's bound
   as an idle domain does now. So its time when it stops is when the list truly ended. This is
   a change to how the clock steps one domain, behind the licence.
2. *The EE reads it as busy until the EE's own time reaches that end.* A read of VIF1_STAT,
   GIF_STAT or VPU_STAT that finds the graphics side ahead of the reader is answered as that
   side stood when it went ahead, which is busy, and truly from when the reader's time has
   reached it. So the game's idle check passes at the guest time it would have, and its
   frames keep their lengths in fields. The values read meanwhile aren't the ones a console
   would give at that instant, only busy ones.
3. *What the EE sends it meanwhile lands when it arrives.* If the EE sends VIF1 or the GIF
   something while that side is ahead, it's taken at that side's time and not the EE's. In
   Shadow of the Colossus nothing is sent between a list's start and the idle check; each
   time it happens elsewhere is counted, as the measure of what the licence costs.

And the GS behind it the same way, or the wait moves to the display's registers at the
vblank, as it did on 2026-11-29.

**What it would cost and give.** The whole of it: the long queue and the count of what's
taken, the list's end and FINISH by rule, CSR answered on the EE's side, the clock's step for
a domain ahead, and the reads answered as busy. Several hundred lines in the DMAC, the clock
and the machine's wiring, the largest licence yet, for between 4% and 15% of Shadow of the
Colossus's run: 85% to 94% of real speed. Gran Turismo 4 gets nothing from it without the
second design below, though its figures in the table above say it has more to gain.

## Stage 1, built 2026-11-30

The overlap without the graphics side let ahead, as the `overlap` licence
(`machine/overlap.h`, `RealtimeLicences::overlap`). What was built, by the design's numbers:

1. *The list whole.* VIF1's channel and PATH3's can be flown (`MachineBuilder::
   ChannelFlight`): VIF1's stretched to half a million quadwords, and neither reader telling
   its writer what it takes, which is counted and told at once when the flight lands. Not
   flying, a channel is as long as it ever was (`Channel::stretch`).
2. *The list's end by rule.* The DMAC holds channel 1's end to its start plus the last list's
   length, from its start to VIF1 running dry (`EeDmac::ListFlight`, `Vif::drained_at`).
3. *FINISH by rule.* The EE's stand-in for the GS, which already kept the blanks' flags and
   its own IMR, keeps FINISH too while a list flies (`GsBlanks::keep_finish`): raised by the
   rule, cleared by the write, CSR read from this side's copies with no wait for the GS, and
   CSR and FINISH's mask written to the GS as messages. The GS counts and times its own and
   raises nothing (`Gs::keep_finish`). No new event: the DMAC's own for channel 1 wakes it,
   so states are as they were.
4. *Quiet.* The GS is quiet as it is when everything is masked. The graphics side is quiet by
   rule (`Clock::set_quiet_by_rule`): should it send the EE something after all, that comes
   late and is counted, where a broken promise otherwise stops the machine.
5. *Counted.* `--stats` has the lists flown, the flights landed early, and FINISH told, told
   before the GS's own, or raised by the GS untold.

**The joins.** At each list's start the EE waits for the graphics side and then the GS to
stand at its time, lands the last flight and reads what the last list did. A flight also
lands where the EE's side can't answer for the GS, a write of IMR that changes more than
FINISH's mask or a reset, and where a channel to the graphics side fills. Anything else the
EE reads or writes over there waits for that side as it always did, flight or no.

**Which lists fly.** One whose last two forerunners were seen whole, were at least 65,536
cycles long and as long as each other to a sixteenth; that sent the EE nothing but what the
rule tells; and with the GS able to interrupt for FINISH alone, raised once, or for nothing.
The length is what the first try of all eight scenes found missing: Final Fantasy X sends
several lists a frame of all lengths, each end was told as late as the longest, and its ruins
ran at 16 pictures a second. Consecutive lists' lengths, in 20 seconds:

| | Lists | Within a sixteenth of the last | Further |
|---|---|---|---|
| Shadow of the Colossus | 833 | 830 | 1 |
| Katamari Damacy | 599 | 597 | none |
| Final Fantasy X, the ruins and the film | 321 and 949 | none | all |
| Tekken Tag | 5,802 | 64 | 5,331 |

Gran Turismo 4's lists interrupt, and Disgaea's and Sonic's aren't long.

| Realtime, 20 guest seconds | The run before | With the licence | The EE | Lists flown | Frames |
|---|---|---|---|---|---|
| Shadow of the Colossus | 1.22, 81.7% | 1.19, 83.8% | 0.67 to 0.57 | 830 of 833 | within 0.000 |
| Katamari Damacy | 0.56, 178% | 0.47, 211% | 0.18 to 0.16 | 597 of 599 | the same |
| The other six | | as they were | | none | the same |

No flight landed early, nothing came late, and of Shadow of the Colossus's 830 FINISHes one
was raised by the GS before the rule told it. Katamari Damacy has no FINISH, and its frame is
the playable machine's to the bit.

**What a flight changes that the design didn't say.** The graphics side's own timeline isn't
quite today's: with the whole list in hand VIF1 never waits for word of what it took to cross
back to the DMAC, so a flying list runs up to a lookahead sooner than the same list fed as
now. From flight to flight it's the same, and the rule's guess is measured in flight.

**Not done.** A state can't be saved from a machine whose channels have been stretched, and
one loaded mid-flight isn't thought through: the benchmark loads before it runs. Tests: a
whole machine sent lists that end in FINISH, with the licence and without, flies the steady
ones with each FINISH told once and on time; uneven ones don't fly; and a write of IMR
mid-flight lands it, the GS raising that list's FINISH itself.

## Stage 2, built and measured 2026-11-30: not kept

The graphics side let ahead of the EE, by the first and third of the three rules of "Bounded
again" (`experiments/2026-11-30/overlap-ahead.diff`, `ahead` to `--licences`): a follower
that may run the events it holds past where the leader lets it, and stays where the last put
it (`Clock::set_ahead_by_events`); the GS held by the graphics side alone
(`Clock::set_past_leader`); what the leader sends them taken where they stand; and the
leader holding such a follower still itself while it does its part, where otherwise it
stands still because it can't pass.

| Realtime, 20 guest seconds | Stage 1 | With the graphics side ahead | Frames |
|---|---|---|---|
| Shadow of the Colossus | 1.19, 83.8% | 1.16 to 1.17, 86% | 833, the same frame to the bit |
| Katamari Damacy | 0.47 to 0.48 | 0.53 to 0.54, its EE 0.16 to 0.35 | the same |

**Where the bound's 94% went.** The crude way let the graphics side run on with nothing to
do, and that was the gain: its lists started early and its frames were the wrong ones. Done
by the rule, nothing in the game moves and there's little left to take. A trace of 8 guest
seconds with it in, each side's work set against the other's:

| Of the run | |
|---|---|
| The graphics side working | 83% |
| of that, the EE working beside it | 47% |
| The EE working, the graphics side idle | 10% |
| Neither | 7% |

The run is the graphics side's own work five sixths of the time. What looked like the EE
waiting for a graphics side kept back was the EE waiting for a list still being drawn: its
tail is thin, a little work for each stretch of guest time, and it's real. Three things tried
on the way say the same.

- The display's registers written as messages and not waited for, which is exact in every
  machine: the EE's waits for the GS go from 6,684 to 853 in the run, and the run takes what
  it took.
- A domain with no event and no message due crossing to the next of them in one step, also
  exact: no change in any scene.
- A flying domain's steps 4, 16 and 64 times as long: no change seen, but that build wasn't
  checked to have succeeded, so it's not a result. The two above were measured again on
  2026-12-01 on a build that was, and stand.

**Katamari Damacy is slower with it** for the reason the second rule was written: its EE
reads the graphics side's state while that side is ahead, sees it sooner than it would, and
takes a longer way round, as it did without VU0's sticky flags (discoveries.md). The second
rule, reads answered as busy until the reader's time reaches the list's end, would put that
right and add a history of three registers to keep; it wasn't built, as there's nothing for
it to protect.

So 2.5% of one scene's run, for a second way for the clock to step a domain and a hold in
every read and write across domains: under the bar by a long way, and out. What it leaves
behind is the knowledge that Shadow of the Colossus in the realtime machine is now bounded
by its stages: the graphics side at 0.93 and drawing at 0.91, with the run at 1.19.

## Gran Turismo 4

Its list stops VIF1 81 times a frame, at codes with the interrupt bit, and each time the EE's
handler sends the GIF a transfer and lets VIF1 go on. The times repeat from frame to frame
better than SotC's do, but the count of stops changes in a quarter of frames, and the
handler's answer has to meet the stop it's for: sent ahead by time, it would arrive before
VIF1 had stalled and be lost. It needs the answers queued by which stop they answer, not when.
That's a second design, after this one has shown what overlap is worth.

**Traced on 2026-12-01,** the way Shadow of the Colossus was for its second stage
(`scripts/profile-phases`, then `experiments/models/overlap_trace.py`), 8 guest seconds of the
realtime machine, where none of its lists fly:

| Of the run | Gran Turismo 4 | Shadow of the Colossus, its list flying and ahead |
|---|---|---|
| The EE and the graphics side both working | 31% | 47% |
| The graphics side alone | 34% | 36% |
| The EE alone | 30% | 10% |
| Neither | 5% | 7% |

Here the two sides do take turns: each works alone for a third of the run. All but a
thirtieth of the graphics side's time alone is the EE held behind it (33% of the run), and
the EE waits on nothing else to speak of: the IOP 2%, reads of the graphics side and the GS
1% each. Were the two only to overlap, the run would be the longer of them, the graphics
side's 65%: a third shorter, where the same sum for Shadow of the Colossus leaves a sixth.

**The stops, counted the same day** (`experiments/2026-12-01/gt4-stops-probe-and-near.diff`,
`PS2EMU_STOPS`): each stop of VIF1 and its restart by VIF1's clock, and every read, write and
DMA start the EE makes on the graphics side, in 20 guest seconds.

| | |
|---|---|
| Stops | 97,674: 81.4 a field, every one a stall |
| The code that stops it | FLUSH with the interrupt bit, as the last word of a DMA tag's quadword |
| A stall's length | 16,597 cycles, to within 14, nine times in ten: the lookahead's 16,384 and 213 of the handler's |
| VIF1 stalled, of all guest time | 27.7% |
| From a restart to the next stop | 2 cycles at the median; under 100 cycles for 62,706 of them |
| Stops in a row with nothing between | 868 runs of 30, 2,457 of 4, 15,156 of 2 |
| What the handler does there, 92% of the time | Reads VIF1_STAT, reads VIF1's CODE, writes FBRST to cancel the stall, and nothing else |
| The rest | The same, after one or more transfers on the GIF's channel |

So the EE's third of the run alone is this: at each stop the graphics side stands still for
a lookahead of guest time, which the EE has to work through before the interrupt reaches it,
and two stops in three come straight after the last, with two cycles of VIF1's work between.
A console's handler answers in a couple of hundred cycles. Here a field has 1.35 million
cycles of stall in its 4.9 million that a console doesn't have, and the playable machine half
as many: the list ends that much later in the frame than it should. It's a matter of what's
right as well as of speed.

**A shorter stall, tried three ways: it gives nothing, and the reason is in the sums.**

*Why the first two tries stopped the race.* Sent after a short time, the interrupt could be
stamped earlier than something the graphics side had sent the EE just before with a whole
lookahead on it. The clock takes a sender's messages in the order of their times and their
contents in the order sent, so the two changed places: a count of what the GIF's channel had
taken went to the wrong handler, the channel never finished, and the game waited for it. Not
the game's doing. With a sender's times kept from running backwards the race runs as it
should.

| Realtime, Gran Turismo 4, 20 guest seconds | The run | VIF1 stalled, of guest time | The last frame |
|---|---|---|---|
| As it is, the graphics side's word a lookahead (16,384 cycles) in reaching the EE | 1.32 | 27.7% | |
| The EE held close only once VIF1 says an interrupt is coming, the interrupt 512 cycles on (`Clock::set_near`) | 1.33 to 1.40 | 23.9% | the same |
| Everything the graphics side sends the EE 8,192 cycles on | 1.38 | | the same |
| 4,096 | 1.58 | | the same |
| 1,024 | 2.03 | | the same |

Every one of them shows the same last frame as today's, so the race doesn't care how long
the stalls are; and the shorter the latency the slower the run.

*Why.* The EE has work all through a field: e host seconds for each guest second. The
graphics side has W of work, which falls in the guest time it isn't stalled, T, and is
denser there than the EE's. While both have work they go in step, at the denser one's pace;
for the rest of the field the EE works alone. A field takes about W + e(F - T): the graphics
side's work, and the EE's for the guest time the graphics side has none. A stall moves none
of the graphics side's work to other guest time: shortened, the list ends sooner and the
graphics side stands idle at the field's end for as long as it stood stalled. What a shorter
latency does change is how far ahead the EE may get while the graphics side works, and that
slack is where the two overlap at all.

So the stalls aren't the cost; they're where the EE's time alone happens to sit. It is still
true that a console's stalls are far shorter than these, and no frame shows it.

**What would take Gran Turismo 4's turns away,** then, is only what the first stage does for
a list that sends the EE nothing: the EE far ahead of a graphics side that works behind it.
Its 81 interrupts a field would have to be told by rule, VIF1_STAT and the code answered on
the EE's side, and each handler's answer, the restart and one time in twelve a transfer on
the GIF's channel, held for the stop it answers, so that a texture doesn't land before the
draws that come ahead of it. With the count of stops changing in a quarter of frames. That's
the second design this section began with, and nothing measured here makes it smaller.

**What the sums say is cheaper.** A field is W + e(F - T): every second off the graphics
side's work comes off the run whole, and of each second off the EE's, the share of guest
time the graphics side stands idle, a quarter and more. The stages are still where Gran
Turismo 4's speed is.
