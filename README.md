# Project Emotion

An educational PlayStation 2 emulator in C++23, named after the PS2's Emotion Engine.

It aims to reproduce the hardware faithfully, held to a real console, and to record what the
hardware does where the manuals stop. Where they fall short, the GS's rules, VU1's timing, the
IPU's decoding, VIF1's unpacking, the GIF's packets, the EE's interrupts and registers, the pad,
the memory card, the DVD drive's timing, and the SPU2's voices, mixing and reverb were measured
on a real PS2 over ps2link, and are written up in [GS hardware](docs/gs-hardware.md),
[VU1 hardware](docs/vu-hardware.md), [IPU hardware](docs/ipu-hardware.md),
[VIF hardware](docs/vif-hardware.md), [IOP hardware](docs/iop-hardware.md),
[SPU2 hardware](docs/spu2-hardware.md) and [Discoveries](docs/discoveries.md).

It's written to be read. Each chip is modelled on its own, knows only the ports it talks
through, and is shaped like the hardware it stands for. Every run is exactly repeatable, on any
number of threads, so frames can be compared hash for hash, saved states resume to the same
picture and sound, the JITs are tested against the interpreter result for result, and the GPU's
drawing against the CPU's pixel for pixel.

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
- Katamari Damacy, through its tutorial, with analog sticks.
- Final Fantasy X, from a new game through its opening, Zanarkand and the blitzball film, to
  Tidus in the ruins after it.
- Gran Turismo 4's opening to a race, Ōkami's opening, and Shadow of the Colossus's, slowly.
- Jak and Daxter: The Lost Frontier to its first screen, Tekken Tag Tournament's demo through
  its character select into a fight, and Tekken 5's demo through its opening film.
- Homebrew built with PS2SDK, including gsKit samples, `libmpeg` and the draw samples.

[The plan](docs/plan.md) keeps what's open.

With `--jit --threaded` on a 16-thread desktop with an RTX 4060 Ti, the benchmark scenes run at
about 230% of real speed for Katamari Damacy, 180% for Disgaea and 285% for Sonic. Final Fantasy
X's heaviest scenes ran at 40% to 55% before the SPU2 was held to a console, which cost the
benchmark scenes 7% to 8%. The heavier games now in reach run at a quarter to a half of real speed;
the plan's M9 has how that's to be made faster without changing a result.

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
| `--instant-disc` | Reads a DVD in a fixed 0.54 ms a read, not the time a console's drive takes, for game recipes timed against that |
| `--stats` | Reports the speed, and where each thread's time went |
| `--save-state path@cycle`, `--load-state path` | Saves the machine partway, and resumes from it |
| `--screenshots name@cycles` | Saves a picture to `screenshots/` every so many cycles |
| `--press button@cycle`, `--stick ...` | Scripts the controller, for runs without a window |
| `--dump-frame path`, `--dump-ram path` | Writes the last frame, or EE and IOP RAM, at the end |
| `--record-gs path@frames` | Records GS register writes, to play on a PS2 with `scripts/gs-frame` |

In a window, the arrows are the D-pad, X, Z, A and S are Cross, Circle, Square and Triangle,
Return and Backspace are Start and Select, Q, W, 1 and 2 are L1, R1, L2 and R2, and IJKL and
TFGH push the left and right sticks.

## Testing

- `ctest --preset release` runs about 800 unit tests, which need no BIOS, discs or console.
- `scripts/check-system` boots the BIOS, discs made on the fly, gsKit samples and an MPEG stream,
  and compares frames with `tests/system/hashes.txt`.
- `scripts/benchmark --jit` times scenes from real games and checks their last frames.
- `scripts/play <game>` plays a game to a moment from a recipe in `scripts/games.toml`, from boot
  or a saved checkpoint, and makes a contact sheet of what it showed.
- `scripts/gs-probe`, `scripts/vu-probe`, `scripts/ee-probe`, `scripts/gif-probe`,
  `scripts/vif-probe` and `scripts/gs-frame` run measurements on a real PS2 over ps2link and
  compare the emulator with it.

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

- [Architecture](docs/architecture.md): the design as built.
- [Plan](docs/plan.md): the milestones, what's done and what's next, and setup in more detail.
- [Starting over](docs/starting-over.md): the PS2 as a network of units and links, and what
  we'd build again knowing what we know now.
- [Discoveries](docs/discoveries.md): everything that turned out differently from expected,
  kept as the work goes.
- [Testing and tooling](docs/testing.md): what holds the emulator to its references, the tools
  for the console, and how to look into a fault.
- [GS hardware](docs/gs-hardware.md), [VU1 hardware](docs/vu-hardware.md),
  [IPU hardware](docs/ipu-hardware.md), [VIF hardware](docs/vif-hardware.md),
  [IOP hardware](docs/iop-hardware.md) and [SPU2 hardware](docs/spu2-hardware.md): what was
  measured on a real PS2, for anyone writing for it or emulating it.
- [Decoupling](docs/decoupling.md): how the threads were taken out of lockstep, and what held
  them back.
- [The graphics domain](docs/graphics-domain.md): where VIF1's, VU1's and the GIF's time goes,
  and what each change to it was worth.

## Licence

BSD 3-Clause; see [LICENSE](LICENSE).
