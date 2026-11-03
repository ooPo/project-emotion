# Architecture

This records the design decisions behind the emulator. It's an educational
project, so clear structure comes before raw speed. See [plan.md](plan.md) for
the build order.

The clock and domains described below are the design as built through M7. M8 replaces them with
units that synchronise only through links; [starting-over.md](starting-over.md) explains why.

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
| **Main** | EE, VU0, DMAC, INTC, timers, GS timing | Tightly coupled, and shares EE RAM |
| **VU1** | VU1, possibly VIF1 | Heavy work with a channel-shaped boundary |
| **GS** | Rasterizer and its workers | The best parallel win |
| **IOP** | IOP, SPU2, CDVD | Modest load, so it's split last |

The topology is configuration. Chip code doesn't change when it moves between
domains. Development starts with a single domain.

The bus calls back into the running CPU before every device access. An engine
runs in batches, so the EE reports its elapsed cycles at that point, and may
suspend there mid-instruction. That keeps device time exact, and it's the one
place MMIO syncs belong.

Only channels and clocks cross domains. A cross-domain read is a timestamped
request, not a direct access.

### Clock

The clock is passive: domains publish their guest time, and nobody may run past
the horizon, which is the next window boundary after the slowest domain's time.
Domains are therefore never more than one window apart.

- The initial window is 1,024 EE cycles. This is a starting guess to tune
  against real games, and it can be overridden per game.
- Cross-domain messages are delivered at window boundaries, so threaded runs
  are reproducible.
- A cross-domain read stalls until the next boundary and gets its answer there.
- A domain blocked on a channel doesn't hold back the horizon. Its time jumps
  to the timestamp of the next message.
- Waits spin briefly, then back off to sleeping.
- The GS rasterizer isn't clocked. It only has a queue with backpressure.

A single-domain run is the strict regression baseline. Threaded runs should be
reproducible, but won't match it exactly, because signals can arrive up to one
window late.

### Events and processes

A device only needs to be a process if its logic is clearest as a blocking loop.
The DMAC and GIF move data in bursts from events, so they cost nothing when
idle, and the FIFO between them still applies backpressure.

### Separating timing from work

The GS has two parts. Its timing runs in the Main domain and models register
state, stalls and `FINISH`/`SIGNAL`. Its rasterizer drains a queue on other
cores, and only readbacks must wait for it. Guest timing therefore doesn't
depend on host rendering speed.

## M8's clock, as designed

M8 replaces the lockstep clock above. This is its design, to build against; see
[starting-over.md](starting-over.md) for why.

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

**Reads wait; writes don't.** The leader reading a follower's state, such as GIF_STAT, CSR,
`VPU_STAT`, the SIF registers or IOP RAM, publishes its time, waits until that follower has run
to exactly it, and reads. The answer is exact, with no view a window old, and once the follower
has caught up, reading again costs nothing until the leader moves on. Writes and doorbells are
messages, landing at the time they were made. The SIF registers keep one copy, the IOP's, since
the IOP always has every EE write up to its own time.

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
since they spend "the rest of the slice". They must instead skip to a time the guest decides: the
domain's own next event, or the earliest a message could arrive, once the domains that could
send one have run far enough to show there is none. Streams likewise deliver each item at its
own time, never in batches made per run: a stream between domains holds items marked "not
before", and wakes its reader only when it goes from empty to holding something.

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

### Machine composition

A machine is a function that adds and connects devices. Chips hold `Input` and
`Output` ports, `MachineBuilder` creates the channels between them, and
`Machine` owns everything and stops the scheduler before destroying it. `make_ps2()` is the
stock machine, and it must stay cycle-identical as extensions are added.

- The GIF takes a list of input paths and an arbitration rule.
- Devices register their address ranges with the bus.
- Devices raise interrupts through a line or port.

Extensions such as extra vector units need these things:

- New software, since existing games won't use them.
- A separate extension DMAC, leaving the stock DMAC unchanged.
- Enough bandwidth on the shared paths to be useful.

A replacement IOP must still run R3000 modules, or implement their services at
a high level, because games upload their own modules.

## Chips

- **Vector units:** one concrete core with non-virtual hot paths, configured by
  memory sizes, EFU presence and an XGKICK sink. VU0 and VU1 are thin wrappers.
  Macro mode runs on the EE's fiber and calls the shared core directly.
- **Exposed VU pipeline:** upper/lower pairs, Q latency and delayed flags are
  modelled from the start.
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
- Decoders are kept separate from execution so that a JIT can reuse them.
