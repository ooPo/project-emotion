# Plan

Each milestone ends with something that can be run and checked. Design
reasoning is in [architecture.md](architecture.md).

## Project structure

Directories are created when their milestone starts.

```text
src/
  common/    Shared types, bit helpers, logging
  sim/       Fiber, Process, Scheduler, Clock, Channel
  machine/   MachineBuilder, make_ps2()
  bus/       Memory map and device registration
  ee/        EE state, engines, FPU, DMAC, INTC, timers
  vu/        Shared vector unit core, VU0, VU1
  vif/       VIF0 and VIF1
  gif/       GIF and path arbitration
  gs/        GS timing, registers, rasterizers
  iop/       IOP state, engines, IOP DMA, SIF
  audio/     SPU2
  storage/   CDVD
  input/     SIO2 and controllers
  ipu/       Image processing unit
  host/      Window, display and audio output
  app/       Executable entry point
tests/       Mirrors src/
docs/        Architecture and plan
```

Each directory under `src/` becomes its own library as it gains code. `sim/`
and `common/` know nothing about the PS2, so they can be tested alone.

## Milestones

### M0: Simulation kernel

Build the foundations and test them with fake devices.

- [x] Project skeleton, presets and a first test
- [x] Bit helpers and logging
- [x] `Fiber` over Boost.Context, with ASan annotations
- [x] `Process`, `wait()` and the lowest-time-first scheduler
- [x] Event queue
- [x] `Channel` with timestamps, blocking and backpressure
- [x] Deadlock report
- [x] Ports and `MachineBuilder`

**Done when:** a test machine with a fake producer and consumer gives identical
traces on every run, and a new test device needs no changes to existing code.

### M1: EE core

- [x] `EeState` and the `EeEngine` interface, tested with a stub engine
- [x] Physical bus, RAM and BIOS ROM
- [x] ELF loader and `make_ps2()`
- [ ] Virtual address translation, scratchpad and memory mirrors
- [ ] Decoder, then the interpreter: core, then MMI, COP0 and FPU
- [ ] PS2 float module
- [ ] INTC and timers
- [ ] Trace log

**Done when:** small bare-metal test ELFs pass, with output checked through the
EE's debug output or memory contents. These ELFs must avoid BIOS syscalls, and
hand-encoded tests can stand in until the ps2dev Docker image is set up.

### M2: First pixels

- [ ] DMAC channels and tags
- [ ] GIF with generic paths
- [ ] GS timing and privileged registers
- [ ] Software rasterizer: flat, Gouraud, then textured
- [ ] Host window with SDL3

**Done when:** PS2SDK homebrew shows a textured image in a window.

The gsKit samples in `roms/` make BIOS kernel syscalls and link SIF code, so
they need the real kernel running first. Decide how far to boot the BIOS, and
whether SIF needs a stub, once traces show what they actually call. Until then,
use bare-metal programs for this milestone.

### M3: Vector path

- [ ] Shared VU core and pipeline model
- [ ] VU0 macro and micro modes
- [ ] VIF0, VIF1 and VU1
- [ ] XGKICK and PATH1, then PATH2 and PATH3 arbitration

**Done when:** a homebrew 3D demo using VU1 renders correctly.

### M4: BIOS boot

- [ ] IOP interpreter, memory and DMA
- [ ] SIF
- [ ] CDVD enough to reach the browser
- [ ] Remaining EE and IOP timers and registers that the BIOS touches

**Done when:** a BIOS dumped from your own console reaches its menu.

### M5: Games

- [ ] CDVD reads from disc images
- [ ] SIO2 and controllers
- [ ] SPU2 with output
- [ ] IPU

**Done when:** a first commercial game is playable from your own disc image.

### M6: Parallelism

- [ ] `Clock` and boundary message delivery
- [ ] Cross-domain channels and timestamped requests
- [ ] Move the GS rasterizer to its own domain, then parallelize it
- [ ] Move VU1 to its own domain
- [ ] Move the IOP to its own domain
- [ ] Tune the window against real games

**Done when:** each split produces reproducible frame hashes, and any changes
from the single-domain baseline are understood.

### M7: Speed and extensions

- [ ] EE JIT with differential testing against the interpreter
- [ ] VU JIT
- [ ] Vulkan GS rasterizer
- [ ] `make_super_ps2()` experiments

## Testing

- **Unit tests:** Catch2, mirroring `src/`.
- **Differential tests:** compare engines from the same starting state.
- **Regression tests:** compare frame hashes and traces for homebrew programs.
- **Sanitizers:** the `asan` preset runs throughout. TSan joins at M6.

BIOS dumps and disc images are never committed. The test suite must run without
them, so its programs need to be homebrew built with PS2SDK.

## Setup

Install the tools and libraries:

```sh
sudo apt install cmake ninja-build gdb ccache catch2 libboost-context-dev libsdl3-dev
```

Configure, build and test:

```sh
cmake --preset debug
cmake --build --preset debug
ctest --preset debug
```

Guest test programs are built with the pinned
[ps2dev](https://github.com/ps2dev/ps2dev) Docker image. `scripts/ps2dev` runs
any command inside it, with the repository mounted, or opens a shell:

```sh
mkdir -p build/ee
scripts/ps2dev mips64r5900el-ps2-elf-gcc -nostdlib -T tests/ee/bare.ld \
    tests/ee/smoke.S -o build/ee/smoke.elf
```
