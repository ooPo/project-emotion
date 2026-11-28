# Starting over

What we'd build if we started again, knowing what we know now. It was written after M6 and the
first speed work in M7, when the emulator ran its benchmark scenes at roughly real speed on a
16-thread host and mostly sat waiting. It records why, and the idea that should shape what
comes next: the PS2 is a network, and the emulator should be one too.

See [architecture.md](../architecture.md) for the design as built, [plan.md](../plan.md) for the
milestone that follows from this, and [discoveries.md](../discoveries.md) for the measurements
behind it. [rethinking-time.md](rethinking-time.md) takes the next step back, after M8 and M9.

## Where we stood

With the EE JIT and every domain on a thread of its own, the benchmark scenes ran at about:

| Scene | Speed | Where the time went |
|---|---|---|
| Katamari Damacy's tutorial | 105% of real speed | Graphics thread running 71% of the time, mostly interpreting VU1 |
| Disgaea's battle demo | 91% | EE and graphics threads each running about half the time |
| Sonic, in Genesis Collection | 170% | EE running 57% of the time |

The telling number is the waiting. In Disgaea, neither the EE's thread nor the graphics thread
was busy even two thirds of the time, the IOP's thread ran 4% of the time, and eight drawing
threads were each idle about half the time. A capable host spent most of its time waiting.
Nothing was slow on its own; the parts were waiting for each other.

## What held us back

The parts of the design were sound: devices that only know their ports, channels between them,
domains on threads, and runs that repeat exactly. What held us back was how time moved.

**Lockstep.** Every 4,096 EE cycles, every domain stopped at a barrier and met. Each window cost
as much as the slowest domain in it, plus the meeting. Most windows, the EE and VU1 exchanged
nothing at all, yet each waited for the other. That capped what threads could give at about
twice the speed of one.

**Dense events.** Time moved by events that were small and frequent: VU1 in bursts of 128
instruction pairs, the GS one scanline at a time, SPU2 one sample at a time, 48,000 times a
second. Each event ended the EE's slice of time, so the IOP ran in about 100,000 slices for
each second of guest time, and skipping a polling loop on one thread only reached the end of a short slice: Sonic
ran at 59% on one thread but 156% on three.

**Precision we didn't use.** Time ran at 16 ticks to an EE cycle, every device access brought
the CPU's time up to date, and the JIT kept the interpreter's cycle count exactly. Yet every EE
instruction cost one cycle, and nothing modelled pipelines, caches or the bus. The machinery of
cycle accuracy bought determinism, which mattered, but not accuracy, which it was shaped for.

**A JIT tied to the timeline.** Because the JIT had to match the interpreter cycle for cycle at
every slice boundary, blocks stayed short, handed cycles over before every call out, and left
whenever the budget changed. Matching the interpreter was right; matching it at such fine
grain was the cost of the dense timeline.

**Measuring late.** The benchmark harness and `--stats` arrived in M7. Before them, profiles
pointed at the IOP, at the window size and at the rasterizer, and each time the real limit was
somewhere else. Costs that came from the architecture looked like a string of local hot spots.

## The PS2 as a network

The PS2 was designed as separate processors that each own their state and cooperate only by
communicating. Its chips run on their own clocks, and nothing in the hardware keeps them in
step: DMA arbitration, memory refresh, cache state and the disc's seek times all vary from one
run to the next. So games can't rely on fine timing between the chips, and they don't. They
keep control through explicit handshakes: interrupts, DMA completion, status registers,
semaphores in the SIF's registers, and vblank. What a game depends on is the order of those
handshakes, not the cycles between them.

| Unit | Owns | Communicates through |
|---|---|---|
| EE, with VU0, the DMAC, main RAM, the scratchpad, the INTC and the timers | Main memory and the EE's state. These share a bus, so they're one unit. VU0 is the EE's coprocessor. | DMA streams out and in, mailboxes, interrupts in |
| VIF1 with VU1 | VU1's memories and registers | A DMA stream in, PATH1 and PATH2 out, interrupts and status out |
| GIF | Its arbitration between paths | PATH1, PATH2 and PATH3 in, one stream out to the GS |
| GS | Local memory and the display | A command stream in; the picture, interrupts, CSR and readback out |
| IOP, with SPU2, the CDVD drive and SIO2 | IOP RAM and its devices: a second computer | SIF: two DMA streams and four mailbox registers |

Units are where state lives; links are the only way between them. Where one unit reaches into
another's state, as the EE does when it reads VU1's memory or IOP RAM, that's the exception,
and rare: mostly at boot and when uploading microprograms.

## The four kinds of links

Every link between units is one of four kinds, each with its own rule for time.

**Streams.** A FIFO from one unit to another, with back-pressure: DMA channels, PATH1, PATH2 and
PATH3, SIF0 and SIF1. Each item carries the time it was sent. The reader can be anywhere behind
the writer, and only waits when the stream is empty; the writer only waits when it's full. The
hardware's FIFOs hold 16 quadwords, but ours can hold far more, since a game only sees the
difference through a fill count it almost never reads.

**Mailboxes.** A register one side writes and the other reads: the SIF's MSCOM, SMCOM and flags,
the GS's CSR, VIF and GIF status. The value a reader sees must be the one at the reader's own
time. If the writer is behind the reader, the reader waits for it to catch up; if the writer is
ahead, the reader looks up what the register held at its own time, so the writer keeps a short
history. Polling a mailbox is the most common handshake there is.

**Interrupts.** A line raised at a moment: vblank, DMA completion, VIF and GIF interrupts, the
GS's SIGNAL and FINISH. It reaches the receiver at the time it was raised. The receiver checks
for them at points in its own time, and only waits there if a sender is still running and the
interrupt isn't masked, which is rarely.

**Doorbells.** A write that starts something in another unit: starting a microprogram with MSCAL
or VCALLMS, starting a DMA channel, starting a transfer with TRXDIR. Like an item in a stream,
it carries its time, and the receiver acts on it when its own time arrives.

Taken together, the rule is: **each unit runs on its own clock until it needs something from
another, and only then synchronises, at a handshake the hardware itself defines.** Results stay
exactly repeatable, because what a unit sees depends only on the times its messages carry,
never on which host thread got there first.

## If we started over

**Set a speed target early.** "The BIOS menu at real speed by M2", with the benchmark harness and
`--stats` built in M1, so that every design choice met a number.

**Build units and links, not a shared clock.** The four kinds of links as first-class types.
Each unit keeps its own time, and synchronises only through links: waiting on an empty stream or
a full one, reading a mailbox, taking an interrupt. Pure consumers, like the GS and the GIF, run
whenever they have input and never think about time at all. CPUs follow the leader they take
input from, and never run past the newest input they have.

**Make time coarse and lazy.** CPUs count cycles a block at a time. Devices work out their state
from elapsed time when something reads it: a timer's count, SPU2's samples a batch at a time. The
event queue is a small heap of plain records, not callbacks in a tree.

**Design the CPUs for a JIT from the start.** Interpreters stay as the reference every JIT is
tested against, but the state is laid out for generated code, and timing is kept per block.

**Make the vector units four lanes wide from the start.** Registers as vector types, arithmetic
that does four lanes at once exactly as one would, and microprograms compiled whole.

**Decide the GS's renderer early.** A GPU renderer for speed, or a software renderer built on
pipelines specialised for each primitive's state and a cache of decoded textures. Not a
renderer that works out every register for every pixel.

## What we'd keep

- Repeatable runs, checked by frame hashes and resumed snapshots. They found more bugs than
  anything else, and every speed change was checked against them.
- Interpreters as the reference, and JITs tested against them result for result.
- Devices that know only their ports, and channels between them.
- `docs/discoveries.md`, kept as we go.

## The lesson

[architecture.md](../architecture.md) said it from the first day: *the code should have the shape
of the hardware*, and *communication is the sync point; parts run freely between
communications.* The principles were right. The implementation drifted from them: the shared
clock grew into lockstep, and events grew dense, one reasonable step at a time, with nothing to
show what each step cost. Holding the implementation to its principles needs measuring all along,
not only once something is slow.

## What building it taught us

M8 built the network, and three things turned out differently from what this document expected.

**Threads were the smaller win.** Units do rarely interact, but in the benchmark scenes they
take turns: the EE kicks VU1 and waits for it, and waits for the GS when its bursts fall behind.
Threads give about 1.1 to 1.4 times the speed of one thread. The larger gains came from doing
less on each thread: skipping poll loops without running them took Sonic from 80% to 127% on
one thread, where the whole of threading adds about 15%. Most of what's left is in each unit's
own work, and in the messages between them.

**Latency is guest-visible, and frames aren't enough to see it.** A follower's signals arriving
a lookahead late broke gsKit's coverflow sample for weeks, in threaded runs only, which no check
covered. Signals that follow from guest time, such as the blanks, belong to whoever needs them,
worked out locally. Everything else needs checking for what the game does in guest time: the
pictures it shows per second, how long it takes to load, and whether its output changes when
the lookahead does.

**Measuring has to be built in.** Every turn of this work came from a count we didn't have:
who held the EE back, how many reads waited, why the JIT fell back. Each was written as a
throwaway census, then again. They're now part of `--stats`, alongside the guest's pictures per
second, and the benchmark records each scene's frame.

**The accuracy contract sets the ceiling.** After all of that, Katamari Damacy's compiled EE code
was about 1% of one thread's time. The rest went on keeping timing exact at every instruction,
which made each 8-instruction block check Count, interrupts and page tables, and on emulating
the PS2's floats bit for bit, which made one VU instruction cost what a host does in a twentieth
of the time. Both were good choices for learning the machine, and both found real bugs. Neither
is what the guest needs to run correctly: it needs determinism, and floats that clamp and round
as the PS2's do, and fast emulators keep both at the granularity of blocks and handshakes. M9
moves the contract there, and keeps the exact paths as references to test against.

