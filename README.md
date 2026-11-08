# Project Emotion

An educational PlayStation 2 emulator in C++23, named after the PS2's Emotion Engine.

It's written to be read. Each chip is modelled on its own, knows only the ports it talks
through, and is shaped like the hardware it stands for. Every run is exactly repeatable, on any
number of threads, so frames can be compared hash for hash, saved states resume to the same
picture and sound, the JIT is tested against the interpreter result for result, and the GPU's
drawing against the CPU's pixel for pixel. Where the manuals fall short, the GS's rules were
measured on a real PS2, and are written up in [GS hardware](docs/gs-hardware.md).

## What runs

- The BIOS, from boot to its menus, with sound, settings and memory cards.
- Sega Genesis Collection, its menus and movies, and Sonic the Hedgehog in Green Hill Zone.
- Disgaea: Hour of Darkness, its title, opening and battles.
- Katamari Damacy, through its tutorial, with analog sticks.
- Homebrew built with PS2SDK, including gsKit samples and `libmpeg`.

With `--jit --threaded` on a 16-thread desktop with an RTX 4060 Ti, the benchmark scenes run at
about 205% of real speed for Katamari Damacy, 210% for Disgaea and 280% for Sonic.

## You supply the BIOS and the discs

Nothing copyrighted is in this repository, and nothing copyrighted should ever be committed to
it. Dump the BIOS from your own console and your discs from your own copies. `bios/`, `roms/`,
`manuals/`, `screenshots/` and disc images are ignored by git.

Disc images can be an `.iso` of 2048-byte sectors, a `.bin` of raw 2352-byte sectors, or a `.cue`
sheet over one or more `.bin` files. Images too big for a CD are DVDs, dual-layer ones included.

## Building

```sh
sudo apt install cmake ninja-build gdb ccache catch2 libboost-context-dev libsdl3-dev \
    libvulkan-dev glslc vulkan-validationlayers mesa-vulkan-drivers
cmake --preset release
cmake --build --preset release
ctest --preset release
```

The GS draws through Vulkan compute shaders when a Vulkan device is there, and on CPU threads
otherwise, or with `--software-gs`; both give the same pictures. Without the Vulkan packages it
builds with the CPU's drawing only.

The presets are `debug`, `release`, `asan` (address and undefined-behaviour sanitizers) and
`profile` (release code without link-time optimization, so that `perf` attributes time to the
right functions).

## Running

```sh
# The BIOS's menu, in a window
build/release/src/ps2emu --window --config build/console.cfg \
    --bios bios/SCPH-39001.BIN 100000000000

# A game, with the fast paths on
build/release/src/ps2emu --window --jit --threaded \
    --config build/console.cfg --memcard build/card.ps2 \
    --disc "roms/discs/Katamari Damacy (USA).iso" --bios bios/SCPH-39001.BIN 1000000000000

# A homebrew program, through the BIOS's kernel
build/release/src/ps2emu --bios bios/SCPH-39001.BIN --elf roms/basic.elf --host roms 3000000000
```

The last number is how many EE cycles to run; the EE runs at 294,912,000 a second.
`ps2emu` with no arguments lists every option. The useful ones:

| Option | Does |
|---|---|
| `--jit` | Compiles EE and VU code to x86-64 instead of interpreting it |
| `--threaded` | Runs the IOP, the graphics side and the GS on threads of their own |
| `--software-gs` | Draws on CPU threads instead of the GPU |
| `--exact-floats` | Rounds VU floats exactly as the PS2 does, more slowly |
| `--stats` | Reports the speed, and where each thread's time went |
| `--save-state path@cycle`, `--load-state path` | Saves the machine partway, and resumes from it |
| `--screenshots name@cycles` | Saves a picture to `screenshots/` every so many cycles |
| `--press button@cycle`, `--stick ...` | Scripts the controller, for runs without a window |

In a window, the arrows are the D-pad, X, Z, A and S are Cross, Circle, Square and Triangle,
Return and Backspace are Start and Select, Q, W, 1 and 2 are L1, R1, L2 and R2, and IJKL and
TFGH push the left and right sticks.

## Testing

- `ctest --preset release` runs the unit tests, which need no BIOS or discs.
- `scripts/check-system` boots the BIOS, discs made on the fly, gsKit samples and an MPEG stream,
  and compares frame hashes with `tests/system/hashes.txt`. With `--jit`, it checks the JIT gives
  exactly the interpreter's frames.
- `scripts/benchmark --jit` times fixed scenes from real games, checks their frames against
  `tests/system/scenes.txt`, and reports where host time went.
- `build/release/tests/ps2_tests "[benchmark]"` times VU1 on its own.
- `scripts/gs-probe` runs measurements on a real PS2 over ps2link, through `scripts/ps2link`,
  and `scripts/gs-frame` compares whole frames that `--record-gs` recorded, such as PS2SDK's
  draw samples from `scripts/ps2sdk-samples`, with the PS2's.
- `PS2EMU_CLOCK_TRACE=<file>` records a timeline of the threads that Perfetto opens.

## Documents

- [Architecture](docs/architecture.md): the design as built.
- [Plan](docs/plan.md): the milestones, what's done and what's next, and setup in more detail.
- [Starting over](docs/starting-over.md): the PS2 as a network of units and links, and what
  we'd build again knowing what we know now.
- [Discoveries](docs/discoveries.md): everything that turned out differently from expected,
  kept as the work goes.
- [GS hardware](docs/gs-hardware.md): the GS's rules as measured on a real PS2, for anyone
  writing for it or emulating it.
- [Decoupling](docs/decoupling.md): how the threads were taken out of lockstep, and what held
  them back.

## Licence

BSD 3-Clause; see [LICENSE](LICENSE).
