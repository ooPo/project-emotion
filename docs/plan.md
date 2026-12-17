# Plan

What the project is for, what's built, and what's open. Design reasoning is in
[architecture.md](architecture.md) and [layers.md](layers.md). The milestones' full lists, with
the measurements and decisions written into them as they went, are kept in
[history/milestones.md](history/milestones.md).

## The goal

A faithful reproduction of the PS2's hardware, held to a real console, and a record of what it
does where the manuals stop. Since November 2026 that comes first: the earlier aim of a PS2 that
runs several times faster than the real one is behind us, and M7 to M9 stand as they ended.

- **Accuracy**, measured on a PS2 through ps2link wherever a behaviour can be measured, and
  written up for homebrew and emulator authors, in [hardware/](hardware/README.md), a page for
  each part with the console it was measured on and its tables as data, and
  [discoveries.md](discoveries.md).
- **Speed and tooling** as far as they make testing iterate faster, without loosening guest
  timing; and, since 2026-11-28, real time as an experiment in the realtime machine, where each
  loosening is named, measured and written up ([speed.md](speed.md)).
- **Playable games** in the end, reached by getting the hardware right.

Since 2026-11-18 that takes three layers ([layers.md](layers.md)): the documentation, verified
on the console; a simple reference that does what it says, not at real speed; and a playable
emulator built on it, faster by shortcuts, held to the reference by what games do. A third
machine, realtime, is looser on purpose and measured against the exact two
([realtime-mode.md](realtime-mode.md)).

## Project structure

```text
src/
  common/    Shared types, bit helpers, logging, PS2 floats
  sim/       Fiber, Process, Scheduler, Clock, Channel
  machine/   MachineBuilder, make_reference(), make_playable(), make_realtime()
  bus/       Memory map and device registration
  ee/        EE state, interpreter, JIT, timing model, FPU, DMAC, INTC, timers
  jit/       The IR the JITs share, its evaluator, and the x86-64 and AArch64 back ends
  vu/        The vector unit core, VU0, VU1, their JIT
  vif/       VIF0 and VIF1
  gif/       GIF and path arbitration
  gs/        GS timing, registers, the software renderer, and the Vulkan one in vulkan/
  iop/       IOP state, engines, IOP DMA, SIF, SPU2, CDVD, SIO2
  ipu/       Image processing unit
  host/      Window, display and audio output
  app/       The program: its options, the run loop, what it watches for and writes
tests/       Mirrors src/; hardware/ holds the console probes and their kept answers
scripts/     The checks, the probes' drivers, the benchmark, the census
experiments/ Code tried and taken out again, and the scripts that fitted the hardware's rules
docs/        This, the hardware write-ups in hardware/, and finished designs in history/
```

Each directory under `src/` is its own library. `sim/` and `common/` know nothing about the
PS2, so they can be tested alone.

## Milestones

All are built as far as the table says; what each left undone is under "Open" below.

| | Milestone | What it came to |
|---|---|---|
| M0 | Simulation kernel | Fibers, processes, the scheduler, channels and `MachineBuilder`, tested with fake devices |
| M1 | EE core | The decoder, the interpreter with MMI, the FPU and COP0, PS2 floats, INTC and timers, and bare-metal test programs |
| M2 | First pixels | DMA, the GIF, the GS's timing, registers and software renderer, a window; then the kernel far enough for gsKit's samples, the pad and memory cards |
| M3 | Vector path | The VUs, macro and micro mode, VIF0 and VIF1, XGKICK and the three paths |
| M4 | BIOS boot | The IOP, its DMA, the SIF and enough CDVD for the BIOS to reach its menu |
| M5 | Games | Disc images, SPU2, the IPU, the MFIFO, saved states; ten games reach the scenes the README lists |
| M6 | Parallelism | Domains on threads, drawing on threads of its own, the same frames at any count |
| M7 | Speed and extensions | The EE JIT, held to the interpreter by differential tests |
| M8 | The PS2 as a network | Units on their own clocks that meet only at links, in place of a global clock ([history/starting-over.md](history/starting-over.md)) |
| M9 | Several times real speed | The VU JIT, the Vulkan GS, linked blocks, the IR and its AArch64 back end, VU1's programs compiled whole, the realtime machine and its ten licences ([speed.md](speed.md)) |
| M10 | Held to the hardware | Probes for the GS, GIF, VIF, VUs, IPU, IOP, SPU2 and the CPUs' timing, 299 suites of the console's answers kept, 260 matched fully ([accuracy-status.md](accuracy-status.md)) |
| M11 | Three layers | The reference, the playable emulator held to it by outcomes, and the EE's measured timing ([layers.md](layers.md)) |

## Open

Collected on 2026-11-27 from the milestones' unticked boxes and the designs' open sections, less
what has been done since; last gone over on 2026-12-04. Each part's unexplained behaviour is listed with what's known of it, in
the "Open" section of its page in `hardware/`.

**Accuracy, which comes first:**

- **What a write to the GS's registers costs.** Project Tabula's `gspage` probe timed 256
  writes of CSR in a loop on the console at 37 ticks of the bus clock each, where the emulator
  takes 1 ([discoveries.md](discoveries.md), 2026-12-12). One measurement, under ps2mcp;
  the loop's own cost and the timer's aren't separated yet.
- A display's time from the GS's clock: SMODE1's numbers and the ticks SYNCH1 and SYNCH2 give
  a line, in place of NTSC's frame for all but PAL. A console's 1080i and 720p run at 60.00
  fields a second and its NTSC line is 9371.65 bus cycles, not 9372
  ([discoveries.md](discoveries.md), 2026-12-07). It moves every recorded scene a little.
- The 39 suites that don't match the console fully: 12 of the GS's drawing, 11 of the VUs', 0
  of the IPU's, and the rest.
- Two places a second implementation showed this emulator behind the console
  ([pcsx2-compared.md](hardware/pcsx2-compared.md)): AA1's coverage, whose last step is still
  open after 2026-12-02's changes (`antialiased` 383 pixels off to 145, then to 76 with each
  kind of edge stepped as measured), and EATANxy's and
  EATANxz's last bits, which are the console's in every kept result since 2026-12-02
  ([vu-hardware.md](hardware/vu-hardware.md#the-efus-results)). And its IPU beside the console's, which the probe as it is can't score.
- The GS's antialiasing at corners and ends, and on lines; the scatter left in depth's 32-bit reciprocal, a measured rule since 2026-12-03 that gets 97% of areas
  (one ramp of `z-step-ramps`). Gouraud triangles' colour is the console's in every kept suite since 2026-12-02, and lines' since 2026-12-03. S / Q, the level of detail and
  bilinear filtering are the console's since 2026-11-28.
- The VU's divider, which DIV, SQRT, RSQRT and the EFU's divisions and roots all are. Division
  and the square root both run on one table fitted to a console's quotients since 2026-12-02,
  on the remainder's two words and the digit before: 99.8% of quotients and 99.6% of roots
  ([vu-hardware.md](hardware/vu-hardware.md#the-divider)). The logic behind the table is
  to find; the EFU's EEXP, 3 of 480 kept results a step off; the shared pipeline model, and VU stalls
  on data hazards, if a game turns out to need them; what VPU_STAT's bit 7 means.
- The IPU: the rule behind which BDEC errors leave it busy until a reset, fitted since
  2026-12-02; what it does after a macroblock's blocks ran on twice; B pictures; reading its
  output FIFO without DMA.
  Its inverse DCT is the console's to the last bit since 2026-11-28.
- The VIFs' timing, measured with nothing in its way since 2026-12-04 (`vif-timing-4`: two
  cycles a vector whatever its words, a write held while the VU's program loads or stores,
  bursts 48 cycles apart on VIF0 and 40 on VIF1), which joined the `vif-timing` loads and the
  look-aheads that starve. Left: what the EE's polling does to VIF0's channel, which is why
  `vpu-stat`'s end times don't match; when a channel stops and the VIF reads idle, which the
  emulator shows at the first poll and a PS2 about 100 cycles on (2026-12-04); the runs' differences; MPG's words, chain mode and the
  MFIFO ([vif-hardware.md](hardware/vif-hardware.md)).
- The SPU2's Gaussian table entry by entry, attribute bit 15 and core 1's attribute bit 0.
- The CDVD: N 0x08's pauses and slower reads, streaming reads, GetToc against a pressed CD, and
  the N commands the census says games use unchecked. 0x0C, the DNAS key, is left alone.
- The EE: the JIT's timing closer to the console's (cache misses, pairing across blocks; 65 of 97
  `ee_timing` tests within tolerance), DMA stall control, what `0x1000F1xx` and `0x1000F4xx` do,
  DMACINTEN's reset value; the IOP's timer gates.
- The display registers, whose output can't be read back over ps2link.
- What ps2autotests found on 2026-12-02 (`scripts/autotests`: of its 78 tests, 75 give the PS2's
  output in the reference and 2 more all but that console's revision number; none of the 23
  for the IOP differs):
  - The EE: ten of 120 measured cases of branches in each other's delay slots that three
    rules by position don't give ([ee-hardware.md](hardware/ee-hardware.md#instructions)),
    one of which is what's left of `cpu/ee_fpu/branchdelay`. A second look found they go
    by more than position, by the code's address and by any FPU instruction just before,
    and that asking further can hang the console: left as measured;
    the performance counters' mispredicted branch and event 4, their overflow exception, and the four instructions that issue past a stop (the reference counts the rest since 2026-12-02)
    ([ee-hardware.md](hardware/ee-hardware.md#the-performance-counters)); the multiplier's last bit, in the FPU and the VUs alike: the emulator multiplies by the Booth model of
    `experiments/models/fpu-mul-booth.py` since 2026-12-02, as a fit, 157 of
    `fpu-arithmetic`'s 59,250 results off where the exact product left 3,675, and
    `cpu/ee_fpu/muldiv` whole. What joins the rows' groups is still the part to find
    (`fpu-mul-rows.py`, and `experiments/2026-12-02/multiplier` for what didn't help).
  - VU0's control registers: a forced break of a running program; and what TPC holds
    after either
    ([vu-hardware.md](hardware/vu-hardware.md#the-control-registers-by-cfc2-and-ctc2)).
  - The EFU's and the divider's last bits, already listed above; the collection's console
    gives the same EATAN(0) as ours.
  - FCR0 reads `0x2E30` there and `0x2E20` on this project's console: a difference between
    consoles, and not a fault. `scripts/autotests` counts such lines apart, and
    `cpu/ee_fpu/fcr` is the same but for them.
  - In the playable machine alone, one result of `vu/games/triace` a step off, by its fast
    floats.
  - Done since: a branch in a taken branch's delay slot; the GIF's writes reaching the GS in
    16 cycles for 64; SA as a count of bytes; the FPU's control register numbers; PDIVBW's whole remainder; PHMADH's and
    PHMSBH's by-product in HI and LO; RSQRT.S by zero and SQRT.S of −0.

**Games and tools:**

- **The debug build fails two VU tests when every unit test runs.** Seen 2026-12-17 with
  `build/dev/tests/ps2_tests` and no arguments: "overflow and underflow clamp and set flags"
  (its overflow section: a product too large comes out as infinity, 0x7F800000, not the
  largest number, and neither MAC's nor the status's overflow bit is set) and "a
  multiply-add's product only reaches the sticky flags" (the sticky overflow bit isn't
  set), four assertions in all, in `tests/vu/vu_arithmetic_test.cpp`. Each passes run by
  its name alone, and the release build passes all 2,700,037 assertions, so the
  emulator's results aren't known to be wrong: something an earlier test leaves behind
  reaches these two in the debug build only. It was there before that day's changes. Not
  found yet: the host's float mode (`src/common/host_float.h`) and the process-wide
  switches of `src/vu/vu_arithmetic.h`, which several tests set and put back, are where to
  look first.
- More games in the census, each of which has found faults so far; Gran Turismo 4's menus,
  Ōkami's first area, Tekken Tag Tournament's PAL demo.
- The game recipes timed again for the drive's real read times, so they can drop
  `--instant-disc`.
- A report of where a stopped program is, and tracing of SIF, DMA and GIF traffic that needn't
  be added by hand.
- The emulator as a target for ps2mcp ([ps2mcp-target.md](ps2mcp-target.md)) is built, the
  debugger included. Left of it: modules and sequences on the IOP; why a machine moved after it's made hangs; the
  FPU's registers through a sequence's CALL.

**Speed** ([speed.md](speed.md) has where it stands and what was bounded):

- **The last three points of what the speed lost after 2026-12-01.** The fall of a tenth to a
  quarter found on 2026-12-04 was traced on 2026-12-06 to the vector units' divider, since cut
  in the playable machine, and the VIFs' timing, left as it is. The playable machine runs
  Shadow of the Colossus and Gran Turismo 4 at 49% and 57% and realtime at 83% and 76%, a few
  points under 2026-12-01's, and those points are spread over that day's other changes,
  untraced ([speed.md](speed.md#where-it-stands)). The figures in the next item are
  2026-12-01's.
- Shadow of the Colossus and Gran Turismo 4 ran at 51% and 62% of real speed in the playable
  machine, with no single lever left there. In the realtime machine, where reaching real time
  is an experiment of its own, licence by licence
  ([the plan](speed.md#the-plan-agreed-2026-11-28)), they ran at 85% and 79% on 2026-12-01,
  with every stage under 1.00 host seconds a guest second. What's left is the stages
  themselves in Shadow of the Colossus (the graphics side 0.88, drawing 0.91, the GPU about
  three quarters busy), and in Gran Turismo 4 the turns its EE and graphics side take, which
  need a second design ([overlap.md](overlap.md)).
- Real speed in the two heavy scenes, which by three bounds on 2026-12-01 no one change
  gives: drawing free is 96% and 86%, and with all of VU1's work free as well 135% and 124%,
  the EE then the limit. It needs cheaper drawing, a cheaper graphics side and VU1 beside
  the EE together, which is another machine and not a licence
  ([speed.md](speed.md), "The yardstick" and the two bounds after it).
- Gran Turismo 4's VU1 programs, which cost three times what PCSX2's whole VU1 thread does
  (0.44 host seconds a guest second against 0.13), where Shadow of the Colossus's are level.
  Looked into on 2026-12-01: its code is arithmetic and flag tests, 400 bytes of host code a
  pair; the history narrowed to what's read took 4% off. What's left is how many operations
  an arithmetic instruction with its flags takes, about forty
  ([speed.md](speed.md), "Gran Turismo 4's VU1 code").
- Gran Turismo 4's palettes loaded on the CPU when the GPU drew elsewhere on their pages, by
  tracking what was drawn by block and not by page: exact, two fifths of that scene's drawing
  thread, and not yet in its run ([speed.md](speed.md), "The stages again").
- Whether VU1's fast outer products and its flags made only where they're read belong in the
  playable machine; neither is exact.
- Watching the picture on the GPU costs 16% while a recipe's step waits on it.
- The display composed on the GPU and shown through a swapchain, which mostly saves CPU time.
- The reference's own speed, 8% to 17% of real speed in games, which bounds the checks' boots
  and the IPU's suites. Profiled on 2026-11-28: near what a simple machine can do; what's left
  is a cache of textures or of timings, each a second path ([speed.md](speed.md)).

**Hosts:**

- AArch64 on real hardware: the back end has passed its tests only under `qemu-aarch64`, which
  says nothing of its speed or of ARM's memory ordering.
- macOS on Apple silicon: code memory mapped with `MAP_JIT` and switched per thread, and its
  unwinder ([jit-ir.md](jit-ir.md)).

**Questions the designs left:**

- Whether realtime may differ from the playable machine in outcomes or only in pictures and
  timing, how states cross between machines, and whether it becomes the default for playing
  ([realtime-mode.md](realtime-mode.md)).
- Whether the playable machine can take any coarser steps without a hash changing
  ([granularity.md](granularity.md)).
- VU0's programs through the whole-program compiler, and JR's and JALR's targets as regions
  ([vu-programs.md](vu-programs.md)).

## Testing

[testing.md](testing.md) describes the harness and the tools: the unit and differential tests,
`scripts/check-system`, the benchmark scenes, the probes that hold the emulator to a real PS2,
and how to look into a game that stops or draws wrongly.

BIOS dumps and disc images are never committed, and nor is anything copyrighted, such as a game's
VRAM in a recording. The test suite must run without them, so its programs are homebrew built
with PS2SDK.

## Setup

Install the tools and libraries:

```sh
sudo apt install cmake ninja-build gdb ccache catch2 libboost-context-dev libsdl3-dev libasmjit-dev \
    libvulkan-dev glslc vulkan-validationlayers mesa-vulkan-drivers
```

Configure, build and test:

```sh
cmake --preset debug
cmake --build --preset debug
ctest --preset debug
```

`dev` builds release code without link-time optimization, for quick rebuilds while working;
`release` is what the benchmark times. Every preset compiles through ccache.

Guest test programs are built with the pinned
[ps2dev](https://github.com/ps2dev/ps2dev) Docker image. `scripts/ps2dev` runs
any command inside it, with the repository mounted, or opens a shell. The ELFs
in `tests/ee/programs` are committed, and `scripts/build-test-programs` rebuilds
them:

```sh
mkdir -p build/ee
scripts/ps2dev mips64r5900el-ps2-elf-gcc -nostdlib -T tests/ee/bare.ld \
    tests/ee/smoke.S -o build/ee/smoke.elf
```
