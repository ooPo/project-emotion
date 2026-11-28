# Project Emotion

An educational PlayStation 2 emulator in C++23, named after the PS2's Emotion Engine.

It aims to reproduce the hardware faithfully, held to a real console, and to record what the
hardware does where the manuals stop. Where they fall short, the GS's rules, VU1's timing, the
IPU's decoding, VIF1's unpacking, the GIF's packets, the EE's interrupts and registers, the pad,
the memory card, the DVD drive's timing, the SPU2's voices, mixing and reverb, and the EE's
timing were measured on a real PS2 over ps2link, and are written up in
[GS hardware](docs/hardware/gs-hardware.md), [VU1 hardware](docs/hardware/vu-hardware.md),
[IPU hardware](docs/hardware/ipu-hardware.md), [VIF hardware](docs/hardware/vif-hardware.md),
[IOP hardware](docs/hardware/iop-hardware.md), [SPU2 hardware](docs/hardware/spu2-hardware.md),
[EE hardware](docs/hardware/ee-hardware.md) and [Discoveries](docs/discoveries.md). The console's
answers are kept, and [Accuracy status](docs/accuracy-status.md) gives how closely the emulator
matches each of the 237 suites of them (144 exactly); [Accuracy testing](docs/accuracy-testing.md) says how
they're chosen and taken.

It's written to be read. Each chip is modelled on its own, knows only the ports it talks
through, and is shaped like the hardware it stands for. Every run is exactly repeatable, on any
number of threads, so frames can be compared hash for hash, saved states resume to the same
picture and sound, the JITs are tested against the interpreter result for result, and the GPU's
drawing against the CPU's pixel for pixel.

It comes in [three layers](docs/layers.md). The documentation is what the console showed. The
reference, `--reference`, does what the documentation says, simply, with every measured timing
and in one order of time, at a tenth of real speed or so. The playable emulator is the same
devices with faster engines and shortcuts: JITs, threads, the GPU. It's held to the reference by
what games do: the same milestones at about the same times, and the same scenes. A saved state
moves between the two, so the playable emulator can take a game to a scene and the reference
carry on from there.

Beside them, [a third machine](docs/realtime-mode.md), `--realtime`, is the playable emulator
with shortcuts for speed, each a named licence, bounded before it's built and measured once it
is for how far it moves a game from the playable emulator's run. The playable emulator stays the
default; the exact two are what realtime is measured against, and what pulls it back.

<table>
  <tr>
    <td width="50%" align="center" valign="top">
      <img src="docs/images/vu1-sample.png" alt="PS2SDK's VU1 sample: rows of textured cubes"><br>
      <sub>PS2SDK's VU1 sample, which leaves VRAM as a PS2 does, to the byte</sub>
    </td>
    <td width="50%" align="center" valign="top">
      <img src="docs/images/ipu-stream.png" alt="A test MPEG stream decoded on the IPU: colour bars over gradients"><br>
      <sub>A test stream, decoded on the IPU through <code>libmpeg</code></sub>
    </td>
  </tr>
  <tr>
    <td colspan="2" align="center">
      <img src="docs/images/gs-probe.png" alt="Flat triangles drawn by a PS2 and by the emulator, side by side and identical"><br>
      <sub>Flat triangles from <code>scripts/gs-probe</code>: a PS2's on the left, the emulator's on the right</sub>
    </td>
  </tr>
</table>

Games' pictures aren't ours to publish, so these are all homebrew or made here, and
`scripts/readme-images` makes them again.

## What runs

- The BIOS, from boot to its menus, with sound, settings and memory cards.
- Sega Genesis Collection, its menus and movies, and Sonic the Hedgehog in Green Hill Zone.
- Disgaea: Hour of Darkness, its title, opening and battles.
- Katamari Damacy, through its tutorial into its first level, rolling, with analog sticks.
- Final Fantasy X, from a new game through its opening, Zanarkand and the blitzball film, to
  Tidus in the ruins after it.
- Gran Turismo 4's opening to a race, Ōkami's opening and its title's demo, and Shadow of the
  Colossus's opening, slowly.
- Tekken Tag Tournament's demo through its character select into a fight, and Tekken 5's demo
  through its opening film.
- Jak and Daxter: The Lost Frontier through its legal screens and title into its opening film.
- Homebrew built with PS2SDK, including gsKit samples, `libmpeg` and the draw samples.

[The plan](docs/plan.md) keeps what's open.

The benchmark scenes (`scripts/benchmark`), on a 16-thread desktop with an RTX 4060 Ti, drawing
on the GPU, on 2026-11-27, in the playable emulator and in realtime (`--realtime`):

| Scene | Playable | Realtime |
|---|---|---|
| Disgaea, the title's demo battle | 498% | 560% |
| Sonic the Hedgehog, Green Hill Zone | 369% | 394% |
| Katamari Damacy, the first level | 128% | 148% |
| Tekken Tag Tournament, a fight | 127% | 132% |
| Final Fantasy X, the blitzball film | 117% | 130% |
| Final Fantasy X, the ruins | 108% | 122% |
| Gran Turismo 4, a race | 54% | 59% |
| Shadow of the Colossus, the opening | 51% | 58% |

Speed is guest time over host time, so 100% is real speed. [Speed](docs/speed.md) has what gave
it, what was measured and not taken, and where the rest has to come from.

## You supply the BIOS and the discs

Nothing copyrighted is in this repository, and nothing copyrighted should ever be committed to
it. Dump the BIOS from your own console and your discs from your own copies. `bios/`, `roms/`,
`manuals/`, `screenshots/` and disc images are ignored by git. `screenshots/` holds a folder for
each game, where every census run (`scripts/usage games`) leaves a contact sheet, to see progress
by.

Disc images can be an `.iso` of 2048-byte sectors, a `.bin` of raw 2352-byte sectors, or a `.cue`
sheet over one or more `.bin` files. Images too big for a CD are DVDs, dual-layer ones included.

## Building

```sh
sudo apt install cmake ninja-build gdb ccache catch2 libboost-context-dev libsdl3-dev libasmjit-dev \
    libvulkan-dev glslc vulkan-validationlayers mesa-vulkan-drivers
cmake --preset release
cmake --build --preset release
ctest --preset release
```

A clean build takes under a minute, and every preset compiles through ccache, so a rebuild after
a small change takes seconds.

The GS draws through Vulkan compute shaders when a Vulkan device is there, and on CPU threads
otherwise, or with `--software-gs`; both give the same pictures. Without the Vulkan packages it
builds with the CPU's drawing only.

The presets are `debug`, `release`, `dev` (release code without link-time optimization, for
quick rebuilds while working; the scripts run it with `PS2EMU_BUILD=dev`), `asan` (address and
undefined-behaviour sanitizers), `tsan` (the thread sanitizer) and `profile` (release code without link-time optimization, so
that `perf` attributes time to the right functions).

## Running

```sh
# The BIOS's menu, in a window
build/release/src/ps2emu --window --config build/checks/console.cfg \
    --bios bios/SCPH-39001.BIN 100000000000

# A game, in the playable emulator
build/release/src/ps2emu --window \
    --config build/checks/console.cfg --memcard build/card.ps2 \
    --disc "roms/discs/Katamari Damacy (USA).iso" --bios bios/SCPH-39001.BIN 1000000000000

# A homebrew program, through the BIOS's kernel
build/release/src/ps2emu --bios bios/SCPH-39001.BIN --elf roms/basic.elf --host roms 3000000000

# The BIOS's menu in the reference: slow, with every measured timing
build/release/src/ps2emu --reference --stats --config build/checks/console.cfg \
    --bios bios/SCPH-39001.BIN 4000000000
```

`scripts/check-system` makes `build/checks/console.cfg`, the console's settings with the
first-run screens done, the first time it runs. The last number is how many EE cycles to run; the EE runs at 294,912,000 a second. Without
`--reference`, the playable emulator runs: four domains on threads, the JITs and the GPU.
`ps2emu` with no arguments lists every option. The useful ones:

| Option | Does |
|---|---|
| `--reference` | The reference: on one thread, interpreted, with the EE's measured timing, exact floats, the CPU's drawing and a console's disc timing |
| `--realtime` | The realtime machine: the playable emulator with the licences [realtime-mode.md](docs/realtime-mode.md) lists, for speed |
| `--interpreter` | Interprets EE and VU code, a cycle an instruction, instead of compiling it, to find which a fault is in |
| `--one-thread` | Runs the playable emulator's four domains on one thread, which gives the same results more slowly |
| `--software-gs` | Draws on CPU threads instead of the GPU |
| `--exact-floats` | Rounds VU floats exactly as the PS2 does, more slowly |
| `--stats` | Reports the speed, where each thread's time went, and each console line and first read of a disc file with its guest time |
| `--save-state path@cycle`, `--load-state path` | Saves the machine partway, and resumes from it, in the same layout or the other |
| `--screenshots name@cycles` | Saves a picture to `screenshots/` every so many cycles |
| `--step "cross after file:SZ/SONIC.ELF +3"` | Scripts the controller in steps, each waiting for something the game does: a time, a file read, a console line, a word of RAM, the picture settling or changing |
| `--press button@cycle`, `--stick ...` | Scripts the controller at fixed times |
| `--milestone-frame text cycles path` | Saves the picture a set time after the first console line or file read holding the text |
| `--dump-frame path`, `--dump-ram path` | Writes the last frame, or EE and IOP RAM, at the end |
| `--record-gs path@frames` | Records GS register writes, to play on a PS2 with `scripts/gs-frame` |
| `--stop-on text` | Stops once the EE's or IOP's console prints a line holding the text |

In a window, the arrows are the D-pad, X, Z, A and S are Cross, Circle, Square and Triangle,
Return and Backspace are Start and Select, Q, W, 1 and 2 are L1, R1, L2 and R2, and IJKL and
TFGH push the left and right sticks.

## Testing

- `scripts/check` runs what a change should pass before it's committed: the build, the unit
  tests, the system checks and the benchmark scenes, in about 8 minutes. `--full` adds the
  sanitizers, the AArch64 build under qemu, the game outcomes and the VU1 captures, in about 34.
- `ctest --preset release` runs about 900 unit tests, which need no BIOS, discs or console.
- `scripts/check-system` boots the BIOS, discs made on the fly, gsKit samples and an MPEG stream
  in the reference, and compares frames with `tests/system/hashes.txt`; the playable
  emulator's runs with the reference's by what they did, and with each other exactly; and the
  realtime machine's with the playable emulator's by what they did.
- `scripts/benchmark` times scenes from real games and checks their last frames; with
  `--realtime`, it scores how far realtime's frames are from the playable emulator's.
- `scripts/vu-captures` captures games' VU1 programs as they start, replays them through the
  interpreter and the JIT, which must agree exactly, and deletes them.
- `scripts/outcomes` boots games in the reference and the playable emulator, which must reach the
  same milestones at about the same times and show the same scenes.
- `scripts/play <game>` plays a game to a moment from a recipe in `scripts/games.toml`, from boot
  or a saved checkpoint, and makes a contact sheet of what it showed; `--reference` carries a
  checkpoint on in the reference.
- `scripts/gs-probe`, `scripts/gif-packet-probe`, `scripts/vu-probe`, `scripts/ipu-probe`,
  `scripts/vif-unpack-probe`, `scripts/iop-probe` and `scripts/gs-frame` run measurements on a
  real PS2 over ps2link and keep its answers; with `--offline` they compare the emulator with
  those, no console needed. `scripts/ee-probe`, `scripts/gif-probe` and `scripts/vif-probe`
  print what they find, to compare by hand.
- `scripts/accuracy-status` runs every kept suite offline and writes
  [Accuracy status](docs/accuracy-status.md), in about three minutes.
- `scripts/usage` takes a census of what the games use that no probe has, to choose what to
  measure next.

<table>
  <tr>
    <td align="center">
      <img src="docs/images/ps2-hardware-testing.jpg" width="640" alt="A PS2 standing beside a monitor showing a frame it drew from a recording, with a DualShock 2 and a video scaler on the desk"><br>
      <sub>The PS2 that holds the emulator to account, running a probe over ps2link</sub>
    </td>
  </tr>
</table>

[Testing and tooling](docs/testing.md) explains each of these, how to look into a game that
stops or draws wrongly, and the traps found so far.

## Documents

What the project is and how it stands:

- [Three layers](docs/layers.md): the documentation, the reference and the playable emulator,
  the rules each follows, and what's open.
- [Architecture](docs/architecture.md): the design as built.
- [Plan](docs/plan.md): what's built, everything still open, and setup in more detail.
- [Speed](docs/speed.md): where it stands, what gave it, what was measured and not taken, and
  the choices left.
- [Testing and tooling](docs/testing.md): what holds the emulator to its references, the tools
  for the console, and how to look into a fault.

What the console does:

- [GS hardware](docs/hardware/gs-hardware.md), [VU1 hardware](docs/hardware/vu-hardware.md),
  [IPU hardware](docs/hardware/ipu-hardware.md), [VIF hardware](docs/hardware/vif-hardware.md),
  [IOP hardware](docs/hardware/iop-hardware.md), [SPU2 hardware](docs/hardware/spu2-hardware.md) and
  [EE hardware](docs/hardware/ee-hardware.md): what was measured on a real PS2, for anyone writing
  for it or emulating it.
- [Accuracy testing](docs/accuracy-testing.md): how the console's answers are chosen, taken and
  kept, and [Accuracy status](docs/accuracy-status.md): how closely the emulator matches them.
- [Discoveries](docs/discoveries.md): everything that turned out differently from expected,
  kept as the work goes.

Designs, each with its stages as built:

- [A third machine: realtime](docs/realtime-mode.md): a looser machine for real speed, its
  shortcuts licensed one by one and measured against the exact two, with the licences taken.
- [Granularity](docs/granularity.md): one machine at three grains, the reference finest, realtime
  coarsest, the playable emulator a tuned midpoint; and the ideas for getting there.
- [The JIT's IR](docs/jit-ir.md): one intermediate form for the EE's and the VUs' compilers,
  with x86-64 and AArch64 back ends; and [VU1's programs, compiled whole](docs/vu-programs.md).

What was tried, and how it got here:

- [Experiments](experiments/README.md): code tried and taken out again, as diffs with what each
  showed, and the scripts that fitted the hardware's rules to the console's answers.
- [History](docs/history/README.md): the milestones as they went, and the designs whose work is
  done or that later ones replaced: the PS2 as a network, the EE running ahead, the graphics
  domain's time, rethinking time, and the work towards real time.

## Licence

BSD 3-Clause; see [LICENSE](LICENSE).
