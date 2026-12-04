# Architecture

This records the design decisions behind the emulator. It's an educational
project, so clear structure comes before raw speed. See [plan.md](plan.md) for
what's built and what's open. [layers.md](layers.md) sets the project's three layers (documentation, a
reference implementation, and a playable emulator held to it by outcomes), which this design
follows.

M8 replaced the lockstep clock of M6 and M7 with units that synchronise only through links;
[starting-over.md](history/starting-over.md) explains why. The playable machine is four domains: the
EE's, the IOP's, VU1 with VIF1 and the GIF, and the GS. The three followers have threads of
their own; with `--one-thread`, the EE's thread runs them all. Either way the results are the
same. `--reference` instead puts every device but the IOP's in the EE's domain, with the IOP's a
second, on one thread (`Ps2Layout::Reference`), as the reference of [layers.md](layers.md). The same devices, in the same order, make up both,
and a saved state moves between them (below).

## Principles

- The code should have the shape of the hardware: independent parts that
  communicate through channels.
- Communication is the sync point. Parts run freely between communications.
- Chips never name each other. They know only their ports.
- Abstractions need two real uses. The seams below are the exceptions, because
  they're the point of the design.

## Execution model

There are three layers, from the inside out:

| Layer | What it is | Purpose |
|---|---|---|
| **Process** | A fiber with a `main()` loop | Lets a chip read like a thread |
| **Domain** | One OS thread running one or more processes | Where real parallelism comes from |
| **Clock** | A limit on how far domains can drift apart | Keeps guest timing close to hardware |

### Processes

A process owns local guest time and loops forever. It suspends only at defined
points: `wait()`, blocking on a channel, or reaching its time limit.

```cpp
void Vif::main() {
    for (;;) {
        const VifCode code = input.pop();  // Suspends if the FIFO is empty
        execute(code);
    }
}
```

Fibers are used instead of C++20 coroutines because a chip may need to suspend
deep in a call stack, such as during an MMIO access. Boost.Context sits behind
a small `Fiber` class, so nothing else depends on it.

### Scheduling within a domain

1. Resume the runnable process with the lowest local time, breaking ties in a
   fixed order.
2. Yield at the time limit, so interrupts can't arrive too late. The limit is
   one slice past the next process's time, so processes in a domain stay
   within a slice of each other.
3. Sync before touching shared state, on writes as well as reads. A process
   may already be up to a slice ahead, so syncing only on reads would let a
   reader see a write from its own future.
4. Timestamp FIFO items. A consumer's time becomes `max(now, item.time)`.
5. Use events, not processes, for simple timing such as timers and vblank.
   Events run on the scheduler's stack, so they can't block. A process stops
   at the next event's time, and the event fires once the laggard reaches it.

If every process is blocked and no event is pending, report a deadlock with
each process's state.

`Scheduler::stop()` must run before processes are destroyed. A chip derives
from `Process`, so its members would otherwise be gone when `main()` unwinds.

### Domains

| Domain | Contains | Why |
|---|---|---|
| **EE** | EE, VU0, DMAC, INTC, timers, IPU, the blanks | Tightly coupled, and shares EE RAM |
| **IOP** | IOP, SPU2, CDVD, SIO2, SIF | Talks to the EE through the SIF |
| **Graphics** | VU1, VIF1, the GIF | Heavy work with a channel-shaped boundary |
| **GS** | The GS, and its drawing threads | Only hears from the GIF |

The topology is configuration. Chip code doesn't change when it moves between
domains. The blanks, and the GS's HSINT and VSINT, are worked out on the EE's
side from the same registers and time as the GS's own beam, by `GsBlanks`, so
that they need no messages, which would arrive a lookahead late.

The bus calls back into the running CPU before every device access. An engine
runs in batches, so the EE reports its elapsed cycles at that point, and may
suspend there mid-instruction. That keeps device time exact, and it's the one
place MMIO syncs belong.

Only channels, links and synchronised reads cross domains, all through the
clock.

### Clock

The clock has no boundaries. The EE's domain leads and the others follow, each
publishing how far it has run; [M8's clock](#m8s-clock-as-built) below has the
rules. In brief:

- A follower runs up to the leader's time; the leader runs up to the slowest
  follower plus a lookahead of 8,192 EE cycles. Each domain steps a quarter of
  that at a time, so the others see its progress while they still have room.
- Everything that crosses is a message carrying a time, delivered between run
  segments in a fixed order, so threaded runs repeat exactly.
- The leader reads another domain by waiting until it stands at exactly the
  leader's time.
- Messages between two followers can take less than the lookahead, set per
  pair: the GIF's writes reach the GS in 16 cycles, since the GS never speaks
  back. A pair that nothing was built to connect carries nothing, and doesn't
  bound the receiver at all.
- A follower that can't send the leader anything until the leader changes it
  is quiet, and doesn't bound the leader: the GS, while IMR masks every
  interrupt it raises. See [decoupling.md](history/decoupling.md).
- Any number of threads can run the followers, the leader's included, since
  which thread runs a step doesn't change what it does.
- Waits spin briefly, then back off to sleeping.
- The GS rasterizer isn't clocked. It only has a queue with backpressure.

Every run of the same machine gives the same results, on any number of threads.
A stream between domains hands each item to the clock as it's written, and the writer's
channel keeps it until the reader takes it out, which the reader's domain sends back as a
message, in batches of an eighth of the channel. So a writer fills the channel as it would the
reader's FIFO, only later: it can be no more than the channel's capacity, about a lookahead's
worth, ahead of its reader. A DMA channel whose peer is full sleeps until room wakes it. An item can be
marked, as a DMA tag for a VIF is, and keeps its mark across domains.

### Events and processes

A device only needs to be a process if its logic is clearest as a blocking loop.
The DMAC and GIF move data in bursts from events, so they cost nothing when
idle, and the FIFO between them still applies backpressure.

### Separating timing from work

The GS has two parts. Its timing runs in its domain and models register
state, stalls and `FINISH`/`SIGNAL`. Its rasterizer drains a queue on other
cores, or on the GPU, and only readbacks must wait for it. Guest timing therefore
doesn't depend on host rendering speed.

## M8's clock, as built

M8 replaced the lockstep clock of M6 and M7 with this one; see
[starting-over.md](history/starting-over.md) for why. It lives in `src/sim/clock.h`.

**A leader and followers.** The EE's domain leads. Every other domain follows it: the GS, VU1
with VIF1, and the IOP. Each domain publishes how far it has run, and none waits at a boundary.

- A follower may run up to the leader's published time, never past it. Everything the leader
  sends it is therefore already there when its time comes.
- The leader may run up to a lookahead, `L`, ahead of the slowest follower. A follower's messages
  to the leader take `L` to arrive, so the leader has them all before their time.
- Followers' messages to each other, such as the GS's blanks to the IOP's timers, take `L` too.

**Messages.** Every crossing is a message with a time: its sender's time, plus `L` from a
follower. A domain takes in each message as an event at that time, in a fixed order: by time,
then sender, then the order sent. Messages are plain data (a registered handler and its
arguments, or a stream's items), so a saved state includes those in flight.

**States across layouts.** A state is in two parts. The portable part holds the time, every
process and event by name, each device, and each channel as its reader sees it; any layout of
domains loads it. The native part holds what only this layout has: each scheduler's own record,
the clock's, its messages in flight, both halves of a channel between domains, and the polled
reads' answers. A machine of the same layout loads both and resumes exactly; another layout loads
the portable part and starts at the state's time. Saving looks for a point where nothing is in
flight between domains, and no channel between them holds more than it could in one domain,
which in games comes within a fraction of a millisecond. If none comes in 4,096 quarter
lookaheads, the state is saved with its messages, for its own layout only.

**Reads wait.** The leader reading a follower's state, such as GIF_STAT, CSR, `VPU_STAT`, the
SIF registers or IOP RAM, publishes its time, waits until that follower has run to exactly it,
and reads. The answer is exact, with no view a window old. Messages for the follower due at that
very time, such as the leader's own writes just before, land first. If the follower's thread
hasn't caught up, the leader steps it itself, which saves handing over between threads; which
thread runs a step doesn't change what it does. Doorbells and VU1's window writes are messages,
landing at the time they were made. Writes to a device on another domain's bus wait as reads do,
which is simpler than a message carrying an address, size and quadword, and rare enough not to
matter. The SIF registers keep one copy, the IOP's.

**Polled registers answer from a recent read.** Each synchronised read costs a step of the other
domain, and a polling loop that counts to a timeout, as gsKit's wait for PATH3 does, isn't one
the EE can skip. So the status registers software polls (GIF_STAT, CSR, VIF1's STAT and the SIF
registers) answer from the last synchronised read if it was at most 256 EE cycles ago and
nothing has been written to that device since. Whether a read waits depends only on guest time,
so runs still repeat exactly, and the reads in flight are saved in states. Everything else reads
exactly.

**Why it repeats exactly.** What a domain sees depends only on message times and the fixed order
among them. A domain only runs to a time once every message for it up to then exists, and a read
only happens once the follower stands exactly at the reader's time. Host threads can run in any
order without changing either.

**Why it can't deadlock.** A waiting leader has published its time, so every follower can run up
to it. A follower waiting for the leader only waits for a domain that's ahead of it, and the
leader only waits for followers that are behind it, which can always move.

**Nothing may depend on where a slice ends.** Without boundaries, how far a domain runs at a time
depends on how far the others have got, which the host decides. Results stay exact only if
nothing a domain does depends on where a run stops. Idle and polling loops break that today,
since they spent "the rest of the slice". An idle process now stays idle until something happens
in its domain, wherever runs stop. A loop polling another domain's register can't hear of a
change there, so it looks again after 1,024 cycles, a span the guest's time decides. The
scheduler finishes a slice that a run's target cut short before giving another process a turn,
and a process goes idle from the time it really reached, not the end of a slice. Streams
likewise deliver each item at its own time, never in batches made per run. Today that's one
message per quadword, delivered between run segments; a stream holding items marked "not
before" would avoid a segment per item.

**A compiled EE block isn't cut where the host stopped a run.** The JIT charges each block what
its instructions cost together (layers.md), so cutting one short, and running the rest as a
shorter block or one instruction at a time, would cost differently. Where the leader's run stops
depends on how far its followers have got, which the host decides; only events, slice ends and
messages fall where guest time puts them. So when the run's target alone stops it, the scheduler
lets the process pass the target, up to the next thing due and at most 256 cycles
(`Process::cycles_may_pass()`), and the JIT finishes the block it's in and stops after it. If
something is due within the block, it runs on to that, as any run would. The clock keeps the
leader those 256 cycles further from its followers, so it still has their messages in time.

**Choosing `L`.** It bounds how far the leader runs ahead, and delays the followers' messages to
it: interrupts, SIF0's data, GS downloads. A few thousand cycles keeps those delays where they
are today. Blanking needs no messages at all once both sides work it out from the time.

## Time

Time is counted in `Tick`s, with 16 ticks per EE cycle and a rate per chip.

| Chip | EE cycles per chip cycle | Clock |
|---|---|---|
| EE, VU0, VU1 | 1 | 294.912 MHz |
| Bus, GS | 2 | 147.456 MHz |
| IOP | 8 | 36.864 MHz |

PS1 mode uses a different IOP clock and would need a rational rate.

## Channels

- Most EE-side data paths transfer 128-bit quadwords.
- Pushes can fail or block when a channel is full, because backpressure
  affects behaviour. Bulk `try_push` can return the amount accepted when DMA
  needs it.
- A channel has one reader and one writer at a time.
- FIFO capacity is hardware-accurate wherever software can observe it.
- VIF1 and the GIF can reverse direction for GS readback, so channels aren't
  assumed to be one-way.
- A local ring buffer and a cross-domain queue share one interface.

## Extension seams

### Engines

Guest-visible state lives in plain structs. Engines execute that state, which
allows interpreter and JIT versions, differential testing and savestates.

```cpp
class EeEngine {
public:
    virtual ~EeEngine() = default;
    virtual u64 run(EeState& state, u64 max_cycles) = 0;
};
```

The virtual call happens once per run, never per instruction. The same pattern
covers the VUs, the IOP and the GS rasterizer.

The EE has two engines, which do the same work and charge time differently
([layers.md](layers.md)):

- **The interpreter** charges one cycle an instruction, plus the waits that don't depend on the
  caches (register reads, uncached loads and stores, HI and LO and the multiplier pipes, by
  `ee_timing.h`'s rules), or, in the reference, everything
  `src/ee/ee_timing.h` models: fetch, dual issue, the caches and the bus, as measured
  ([ee-hardware.md](hardware/ee-hardware.md)). The playable emulator runs it untimed, with
  `--interpreter` or for what the JIT hands it.
- **The JIT** charges each block a cost worked out once from `ee_timing.h`'s rules as it's
  compiled, and one cycle an instruction with `--unit-costs`, which lines its runs up with the
  untimed interpreter's for tests.
- **Poll skipping** (`EePollSkip`) is the playable layer's: a loop that only reads a status
  register spends the rest of its slice at once. A loop reading a timer's COUNT, which changes
  with time, is skipped only to the timer's next tick, which its device names
  (`IoDevice::next_change`), and the EE wakes there to run a pass. Idle skipping is in both
  layers.

The IOP has one engine, its interpreter, in both machines, and it charges what
`src/iop/iop_timing.h` models as measured
([iop-hardware.md](hardware/iop-hardware.md#the-cores-timing)):
the multiplier and divider, an instruction cache and a data cache, uncached memory, register reads
and a store buffer. Tests of what its instructions do turn that off (`use_timing(false)`).

### Machine composition

A machine is a function that adds and connects devices. Chips hold `Input` and
`Output` ports, `MachineBuilder` creates the channels between them, and
`Machine` owns everything and stops the scheduler before destroying it. `make_ps2()` is the
stock machine's devices, wired in either layout, and it must stay cycle-identical as extensions
are added. `make_reference()` and `make_playable()` in `src/machine/ps2.h` build the two machines
of [layers.md](layers.md) whole, engines and all, so that a test or a tool gets the same reference
as `ps2emu --reference`. The reference takes no settings; the playable emulator's are only the
diagnostic switches. `make_realtime()` builds the playable emulator and takes the realtime
machine's licences ([realtime-mode.md](realtime-mode.md)), which nothing else does, so that the
playable emulator's paths stay the ones held to the reference. One licence has a device of its own there, `Overlap` in `src/machine/overlap.h`, which stands between the EE's DMAC and the channels to the graphics side and the GS ([overlap.md](overlap.md)). Drawing on the GPU is the one part left to the program, as `ps2_machine`
doesn't link Vulkan.

- The GIF takes a list of input paths and an arbitration rule.
- Devices register their address ranges with the bus.
- Devices raise interrupts through a line or port.

Extensions such as extra vector units need these things:

- New software, since existing games won't use them.
- A separate extension DMAC, leaving the stock DMAC unchanged.
- Enough bandwidth on the shared paths to be useful.

A replacement IOP must still run R3000 modules, or implement their services at
a high level, because games upload their own modules.

## The target

`ps2emu --target <port>` makes the machine a target for ps2mcp, the tool that asks a console
for its memory, runs programs on it and debugs them ([ps2mcp-target.md](ps2mcp-target.md)).
It's `src/target`, outside the machine: it holds a saved state of the BIOS at the point a
program can start, makes a machine from it for each program, and answers requests between
slices of guest time, so a request costs the guest nothing. A sequence of register accesses
is translated into EE code and run by the EE, so that its timing is the machine's own.

## The GPU GS

M9 measured drawing as what limits the scenes: Katamari Damacy shades 1.3 million pixels a frame
at about 31 ns each, 70 ms of host time a frame over eight threads. Several times real speed
needs thousands of pixels drawn at once, so the GS's drawing moves to the GPU, through Vulkan.

### What moves and what stays

The GS splits in two, and only one half moves.

- **The GS as a device stays on the CPU,** in the GS domain: GIF packets, register writes,
  building primitives from vertex kicks, the privileged registers, SIGNAL, FINISH and the
  interrupts, and guest timing. It's control, tied to guest time, and cheap.
- **The drawing engine becomes compute shaders, whole:** rasterizing, texturing, CLUTs, fog, the
  alpha, destination alpha and depth tests, blending, dithering, and frame and Z writes, and the
  transfers into, within and out of VRAM. No pixel is decided on the CPU.

This isn't a hardware renderer of the usual kind, which turns GS triangles into GPU triangles,
PS2 textures into GPU textures and frame buffers into render targets. That is fast and can
upscale, but it loses VRAM as one thing, so formats that alias, drawing into a texture and reads
of VRAM all need a texture cache full of heuristics. Here VRAM stays one 4 MB storage buffer on
the GPU, in the PS2's own swizzled layout, and every shader reads and writes it through the same
page, block and column arrangement as `Vram`. Aliasing and drawing into a texture need nothing
special.

### A batch's way through the GPU

1. **Batching, on the CPU.** The GS builds `GsPrimitive`s as now and appends them, with uploads
   and CLUT loads, to a batch rather than drawing them. A primitive that reads pages an earlier
   one in the batch writes starts a new batch, the same test `GsDrawThread`'s segments make. A
   batch is submitted and the GS runs on without waiting.
2. **Setup.** One invocation per primitive works out its edges and its gradients in the GS's
   fixed point, and its bounds.
3. **Binning.** The screen is cut into tiles, of 32 by 32 pixels to start with. Each tile gets
   a list of the primitives that touch it, in the order they came.
4. **Shading.** One workgroup per tile, one invocation per pixel, walks its tile's list in
   order, so every pixel sees primitives in the order the PS2 drew them. Tiles share no pixels,
   so they all run at once with no atomics or locks.
5. **Transfers.** Uploads from the host and copies within VRAM are small shaders of their own,
   which do the swizzle, ordered with the draws around them.

### Back to the CPU

- **The display** composes each line from VRAM at its own moment in guest time. When the line
  shows pages with draws still queued, composing it is a task queued among the draws, on the
  GPU's thread or the CPU's drawing threads, which brings those pages back first; until the GS
  next finishes drawing, every line goes that way, so only one side writes the picture. The GS
  never waits for drawing to show a line, and the picture is the same. Reading the picture
  between runs waits for the queued lines. Showing it through a swapchain, without bringing it
  back to the CPU, is still to do.
- **Readbacks.** When the guest reads VRAM back to the host, or a snapshot or frame dump needs
  it, the CPU waits for the GPU and copies the buffer. These come at fixed points in guest time,
  so runs stay deterministic. Software that reads back often pays for each wait.
- **Guest time never depends on the GPU.** Each draw's cost in guest time is worked out on the
  CPU when it's batched, so nothing waits for the GPU to say how long a draw took.

### As built

`GpuDrawing` takes the GS's draws, uploads and CLUT loads in place of the CPU's drawing threads,
behind the same `GsDrawing` interface, and works through them on a thread of its own, the only
one that talks to Vulkan. Primitives are set up on that thread by the software renderer's own
code, collect into batches that the drawing threads' hazard rules cut short, and are binned into
16x16 tiles there, so that a tile's pixels walk only the primitives that touch it. Uploads and
draws are recorded into one command buffer, with their data in arenas the shaders find through
push constants. Each batch starts running as soon as it's recorded, with sixteen command buffers
taking turns, so the GPU works while the machine runs on, and the CPU waits only for what it
needs.

The GS's VRAM on the CPU holds everything except the pages the GPU has drawn since they last
came back. Uploads land in both, so a CLUT load waits for the GPU only when it reads a drawn page,
and `finish()` brings back only the drawn pages. While the GS holds its VRAM it may write it
directly, so before the GPU next works, any page that differs from a copy of what the GPU holds
is sent.

A primitive that samples its own targets reads its texture as VRAM was before it began, in both
renderers: from a copy of the pages it reads, made after everything before it. That agrees with
drawing pixel by pixel whenever no pixel reads a texel the same primitive wrote, as in every
scene measured, and it keeps the CPU's drawing threads from reading each other's rows. A
primitive whose frame and Z buffer alias is still drawn on the CPU.

### Exactness

Everything in the GS's pixel pipeline is integer, and integer arithmetic is exact on every GPU,
so the shaders give the same VRAM on any GPU, as long as nothing in them is a float. A float
division may be up to 2.5 ULP out in Vulkan, so dividing S and T by Q has to be done in integers
too.

The software renderer stays as the reference, and follows the same rules as the shaders: the
GS's fixed-point rasterizing and interpolation in place of the doubles it uses now. Its frames
change once, on purpose, when it does. A differential test replays recorded batches through both
renderers and compares the whole of VRAM. Without a GPU, the tests run on lavapipe, Mesa's
Vulkan on the CPU, so they need no GPU to pass.

### Decided

- **Integer only.** The shaders use no floats, the division by Q included, so VRAM comes out the
  same on every GPU and the differential test can ask for exact equality. A triangle's values
  vary by `gs/interpolation.h`: a small triangle's exactly, from its edge functions, and a large
  one's by a plane kept in 64-bit fixed point. S, T and Q share one exponent per primitive
  and vary as 31-bit integers at that scale; the division by Q is a multiplication by a
  reciprocal from the GS's own table, and the level of detail takes Q's exponent and the top
  seven bits of its mantissa, through a table of the GS's too. The software
  renderer and the shaders evaluate the same numbers, and set primitives up with the same code.
- **The rules come from a real PS2.** The GS User's Manual leaves the exact edge, interpolation
  and texture coordinate rules out, and paraLLEl-GS isn't a source for them: it interpolates
  with floats and doesn't aim for bit-accuracy. `scripts/gs-probe` measures them on a console
  instead, and [gs-hardware.md](hardware/gs-hardware.md) records what it finds.
- **Draws cost guest time by the pixels they cover,** counted on the CPU from each row's span,
  not by the pixels the tests let through, which only the GPU knows. Rejected pixels pass through
  the real GS's pipeline too.
- **Native resolution only.** Supersampling could come later, with extra samples beside an
  exact VRAM, without undoing anything.

### Platforms

Vulkan 1.2 compute, with shaders in GLSL compiled to SPIR-V at build time and built into the
executable. Linux and Windows run it natively, and macOS through MoltenVK, which translates it
to Metal. The emulator talks to the loader directly, with no wrapper libraries. With no Vulkan
device, or with `--software-gs`, it draws with the software renderer as before.

## Chips

- **Vector units:** one concrete core with non-virtual hot paths, configured by
  memory sizes, EFU presence and an XGKICK sink. VU0 and VU1 are thin wrappers.
  Macro mode runs on the EE's fiber and calls the shared core directly.
- **Exposed VU pipeline:** upper/lower pairs, Q and P latency, flags that the
  tests read four cycles late, and data hazards: each field of a float register,
  and a VI loaded from memory, is ready four cycles after it's written, and a pair
  that reads it sooner stalls. Stalls are guest time. All of it was measured on a
  PS2 ([vu-hardware.md](hardware/vu-hardware.md)), and the JIT checks hazards only where a
  stall can happen.
- **VU1's JIT** compiles a program a region at a time: the blocks its start reaches through
  branches, joined by branches inside the compiled code, each block an entry where a burst that
  stopped there goes on. Seen whole, a region makes the status, the flags' history and the check
  for Q and P landing only where something can see them ([vu-programs.md](vu-programs.md)).
- **XGKICK** sends what PATH1 reads at the console's pace, a quadword every three of VU1's
  cycles from the XGKICK's, by cycles while the program runs and by time once VU1 stops; every
  writer to VU1's data memory lets it read what's due first.
- **Interrupt lines:** INT0, from INTC, reaches the EE's core 12 cycles after it's
  raised, and INT1, from the DMAC, 5, so a loop polling I_STAT or D_STAT sees a
  request before the exception, as on a PS2; both drop at once.
- **The VIFs' time:** a VIF takes a code in a cycle and writes a vector in two, and a write
  to a VU's memory waits while that VU's program loads or stores, as measured
  ([vif-hardware.md](hardware/vif-hardware.md)).
- **The EE's breakpoint registers** (BPC and its address and value registers) raise the
  level 2 debug exception as a console's do, before an instruction or a store and after a
  load whose value matches ([ee-hardware.md](hardware/ee-hardware.md)).
- **Floating point:** PS2 floats aren't IEEE 754. One module serves the VUs and
  the EE FPU.
- **MIPS cores:** the EE and IOP are separate, sharing only small helpers.

## Code style

- C++23 with GCC 14 first, and Clang later if it's useful.
- Exceptions aren't thrown across fiber switches, except that `Fiber` carries
  a body's escaped exception to `resume()`.
- Bodies don't suspend inside catch blocks or destructors, and any
  `catch (...)` rethrows, because `Fiber` unwinds destroyed stacks with a
  private exception.
- Recoverable failures use `std::expected`.
- Decoders are kept separate from execution so that a JIT can reuse them: each instruction set
  has one table that its interpreter, its JIT and its timing or hazards all switch on
  (`ee_decoder.h`'s `EeOp`, `vu_arithmetic.h`'s upper instructions, `vu_lower.h`'s `VuLowerOp`),
  and an instruction is added or corrected there once.
