# Hardware probes

The programs in this folder run on a real PlayStation 2 and measure what its hardware does, so
that the emulator can be held to it. `results/` keeps the console's answers, so the emulator can
be compared with them at any time, without the console.

This is an overview: what a probe is, the files it reads and writes, and what has been found. The
findings are written up in full in `docs/`: [gs-hardware.md](../../docs/gs-hardware.md),
[vu-hardware.md](../../docs/vu-hardware.md), [ipu-hardware.md](../../docs/ipu-hardware.md),
[vif-hardware.md](../../docs/vif-hardware.md) and [discoveries.md](../../docs/discoveries.md).
[testing.md](../../docs/testing.md) says how probes fit with the other tests, and how
`scripts/usage` chooses what to probe next.

## How a probe works

```
  scripts/<name>-probe                       (Python: makes the tests, compares the answers)
        |
        |  probe.in / probe.cmd              (what to do: register writes, packets, bitstreams)
        v
  scripts/ps2link  --network-->  PS2 running ps2link  -->  tests/hardware/<name>_probe.c
        ^                                                           |
        |  probe.out                         (what the hardware did: memory, registers, output)
        +-----------------------------------------------------------+
        |
        +--> tests/hardware/results/<prefix><suite>.{cmd,in}.gz and .out.gz   (kept in git)

  the same input, run by the emulator  -->  its own probe.out  -->  compared, value by value
```

1. **A script makes the tests.** Each probe has a script in `scripts/` that writes a list of
   things to do into one binary file: GS register writes, VU microprograms, IPU commands with
   bitstreams coded to order, VIF packets or DMA chains. A *suite* is one such file, built
   deterministically from a seed, so the same suite always gives the same bytes.
2. **The console runs them.** A small C program built with PS2SDK (in the pinned ps2dev Docker
   image, `scripts/ps2dev`) is started on a networked PS2 by `scripts/ps2link`, which also serves
   its `host:` files. The program reads the input from `host:`, does each thing, captures what
   the hardware did, and writes it to `host:probe.out`. It prints a line containing
   `<name>_probe finished` when it's done.
3. **The answers are kept.** The script saves the input and the console's output, gzipped, in
   `results/`. They're small, deterministic, and made only from data the scripts generate, so
   they're free to share and are committed.
4. **The emulator runs the same input.** Either a small tool runs it on the one unit concerned
   (`gs-replay` for the GS, `vu-replay` for VU1), or the whole emulator runs the very same probe
   program after its BIOS, with `--host` serving the same files (the IPU and VIF probes). The
   emulator's `host:` device reads and writes like ps2link's, so the program needs no changes.
5. **The script compares.** Every value from the console against the emulator's, reporting each
   test that differs and how. `--offline` compares with the saved answers instead of asking the
   console, which makes every probe a regression test that needs no hardware.

Things that differ between runs on the console, such as how full a FIFO happens to be, are left
out of a comparison or worked into a quantity that doesn't vary (the IPU probe compares the stream
position worked out from the FIFO counts, not the counts). A probe that seems to give different
answers to the same input has a fault of its own: the IPU probe once fed DMA from a buffer still
in the data cache, so each suite's first test read whatever memory held before.

## The probes

| Script | Program | Measures | Input | Emulator side | Results |
|---|---|---|---|---|---|
| `scripts/gs-probe` | `gs_probe.c` | The GS: coverage, colour, depth, texturing, blending, fog, the tests, lines, mipmaps, texture formats; primitives one to a 32x32 cell, VRAM read back | `probe.cmd`, `GSPROBE1` | `gs-replay` | `<suite>.cmd.gz`, `<suite>.out.gz` |
| `scripts/gs-frame` | `gs_probe.c` | Whole frames that `ps2emu --record-gs` recorded, all of VRAM read back | `<name>.rec`, `GSPROBE1` | `gs-replay` | `frame-<name>.*` (free samples only) |
| `scripts/vu-probe` | `vu_probe.c` | VU1: Q's and P's latencies, flags, waits, hazards, random numbers | `probe.cmd`, `VUPROBE1` | `vu-replay` | `vu-<suite>.*` |
| `scripts/ipu-probe` | `ipu_probe.c` | The IPU: every command's registers and output, for bitstreams coded to order | `probe.in`, `IPUPROB1` | whole emulator | `ipu-<suite>.in.gz`, `.out.gz` |
| `scripts/vif-unpack-probe` | `vif_unpack_probe.c` | VIF1's UNPACK, starting VU1, DMA chains, the MFIFO; VU1 memory and registers read back | `probe.in`, `VIFPROB2` | whole emulator | `vif-<suite>.in.gz`, `.out.gz` |
| `scripts/ee-probe` | `ee_probe.c` | PRId, FCR0, INT0's and INT1's delays, unnamed registers | none | by hand | printed |
| `scripts/gif-probe` | `gif_probe.c` | The GIF's arbitration when PATH3 stops mid-IMAGE | none | by hand | printed |
| `scripts/vif-probe` | `vif_probe.c` | What VIF1 takes of a DMA tag with TTE, mid-UNPACK | none | by hand | printed |

The last three print what they find to the console and have no saved answers; the same programs
run in the emulator with `ps2emu --bios <bios> --elf build/<name>probe/<name>_probe.elf <cycles>`.

All the probes' scripts take `--only <text>` to run the suites whose names contain it, `--host`
for the console's address (192.168.1.251 by default), and `--offline`.

## File formats

All are little-endian. Each program's source starts with a comment giving its format exactly;
this is a summary.

**GS, `GSPROBE1`** (`gs_probe.c`, `gs-replay`). 64-bit words: the magic, then commands, each a
kind and its operands, ending with 0. Kind 1, `register value`, writes a GS register, through
PATH3 as A+D. Kind 2, `bitbltbuf trxpos trxreg qwc`, reads `qwc` quadwords of VRAM back. The
output is every read's data, one after another; most suites read the 512x256 frame once, as
32-bit words, so the output is a picture. `gs-frame`'s recordings use the same format and begin
by writing what VRAM held.

**VU1, `VUPROBE1`** (`vu_probe.c`, `vu-replay`). The magic, a count of cases, then each case's
start address, code and data sizes, code and data. The output has, for each case, the EE cycles
from starting VU1 to seeing it stop, as 64 bits, 64 bits of zero, then all 16 KB of data memory.

**IPU, `IPUPROB1`** (`ipu_probe.c`). 32-bit words: the magic, then commands ending with 0: 1
resets the IPU; 2 writes IPU_CTRL; 3 starts feeding a bitstream through DMA channel 4 (its
quadwords follow, from the next quadword of the file); 4 runs an IPU command and takes a given
number of quadwords of output through channel 3. The output has, for each kind 4, six words
(whether it finished, IPU_CMD as two words, IPU_CTRL, IPU_BP, and how far channel 4 has fed),
then the output quadwords, any not delivered left as `0xCDCDCDCD`.

**VIF1, `VIFPROB2`** (`vif_unpack_probe.c`). The magic, then tests, each four words (the
packet's quadwords, how much VU1 data memory to send back, how to send it, and how many words
need relocating), the relocations, then the packet. A packet goes in normal DMA, as a chain on
channel 1 (its tags relocated to where it landed), or through the MFIFO from the scratchpad.
Before each, VIF1 is reset and VU1's data memory filled with `0xA5000000 | address`, so a word
nothing wrote is obvious. The output has, for each test, 24 words (whether it went, then VIF1's
registers), 8 words of DMA registers (channel 1's CHCR, MADR, QWC, TADR, ASR0 and ASR1, and
channel 8's MADR and QWC), then the data memory.

To look inside a result:

```
python3 -c "import gzip,sys; sys.stdout.buffer.write(gzip.decompress(open(sys.argv[1],'rb').read()))" \
    tests/hardware/results/ipu-csc.out.gz | xxd | head
```

The scripts' `parse()` functions turn the output into records, which is easier: import the script
with `importlib` as the analyses in this project's history do, rebuild a suite with
`SUITES[name]()`, and parse the saved output against its commands.

## Adding a probe

- Write the program here, reading `host:probe.in` and writing `host:probe.out`, with its format
  in its opening comment. Flush the data cache before DMA reads what you've written, and reset
  the units you use first: earlier programs leave them in any state.
- Write `scripts/<name>-probe`: build the program with `scripts/ps2dev`, make suites, run them
  with `scripts/ps2link --marker "<name>_probe finished"`, save the answers in `results/`, run the
  emulator, compare, and support `--offline`.
- Add it to the table above, to [testing.md](../../docs/testing.md), and to `INPUT_PROBES` in
  `scripts/usage` if it reads saved input, so the census counts what it covers.
- Never save a game's data here: a recording from a game holds its VRAM. Only what the scripts
  generate, or free samples.

## Findings

What each probe has found. *Matches* means the emulator already did as the console does;
*fixed* that it didn't and now does; *measured* that the console's behaviour is known and written
down, but not modelled; *open* that it isn't understood yet.

| Area | Finding | Status | Written up |
|---|---|---|---|
| GS coverage | Triangles and sprites cover pixels by their centres, top-left rule | Matches | gs-hardware.md |
| GS Gouraud colour and fog | Blocks of 8x2 pixels, gradients through an 8-bit reciprocal, 10 and 4-bit steps, mirrored for left-hand middle vertices | Fixed; 95% of random triangles, ramps exact | gs-hardware.md |
| GS depth | Pairs of pixels, a precise reciprocal | Measured; 97.8% against the plane's 96.7%, not adopted | gs-hardware.md |
| GS lines | The pixel nearest the line at each step of the longer axis; ends decided by half-pixel diamonds | Fixed; 255 of 256 lines | gs-hardware.md |
| GS line colour | The triangles' rule along the line, mirrored for leftward lines | Fixed; 99.7–99.9% of values | gs-hardware.md |
| GS mipmaps | With REPEAT, bilinear filtering past level 0 wraps its second texel at level 0's size, reading past small levels | Fixed | gs-hardware.md |
| GS level of detail | K − log2\|Q\| · 2^L; log2 worked out to 10 bits | Fixed to 85% of pixels; Q's interpolation open | gs-hardware.md |
| GS textures | Every format, palette layout, alpha expansion and texture function | Matches | gs-hardware.md |
| GS other modes | Strips, fans, points, 24-bit buffers, context 2, region clamping, blending, the tests, dithering | Matches | gs-hardware.md |
| GS bilinear and texture coordinates | Off by one in a few pixels | Open | gs-hardware.md |
| VU1 timing | Q's and P's latencies, flags' delay, WAITQ and WAITP, data hazards stalling four cycles | Fixed (WAITP was a cycle late; hazards added) | vu-hardware.md |
| VU1 EFU | ELENG, ESIN, EEXP and the EATANs differ by a bit or two | Open | vu-hardware.md |
| IPU VDEC, FDEC, DC decoding | As the manual's tables say | Matches | ipu-hardware.md |
| IPU CSC | Luma below 16 isn't clamped; products cut toward zero | Fixed; every pixel | ipu-hardware.md |
| IPU skips | A skip passing the 64 bits from the stream's word takes 32 fewer | Fixed | ipu-hardware.md |
| IPU after a macroblock | 8 zero bits start a search for a start code; anything else there is ECD; zeros forever keep it busy | Fixed | ipu-hardware.md |
| IPU errors | Planes decoded before an error are still sent; MPEG-1 DC sizes past 8 and escape level 0 are errors | Fixed | ipu-hardware.md |
| IPU alternate scan | Coefficients weighted by their place in the block, as the standard says | Fixed; `libmpeg` decodes it exactly | ipu-hardware.md |
| IPU samples | The inverse DCT is exact, then wraps at 10 bits before saturating | Fixed; 98–99.9% of random samples | ipu-hardware.md |
| IPU last samples | Rounding at halves, overflow inside the transform | Open | ipu-hardware.md |
| VIF UNPACK | Elements of every format, skipping, masks, modes, TOPS | Matches | vif-hardware.md |
| VIF missing fields | V2's Z is X and W is Y; V3's W is the next element when in the same 64 bits | Fixed; all 52 format tests | vif-hardware.md |
| VIF filling | Filled vectors hold the next vector's data as a V2, not the row | Measured | vif-hardware.md |
| VIF V4-5 with modes, mode 3 | Modes don't apply to V4-5; mode 3 changes the row | Measured | vif-hardware.md |
| VIF starting VU1 | MPG, MSCAL, MSCNT, MSCALF, ITOP, the double buffer | Matches | vif-hardware.md |
| VIF and DMA tags | VIF1 takes only a tag's upper half with TTE, even mid-UNPACK | Fixed | discoveries.md |
| DMA chains | Every tag, CALL and RET, IRQ with TIE | Matches | vif-hardware.md |
| DMA third CALL | A CALL with the address stack full stops the channel at the tag | Fixed; whether it interrupts is open | vif-hardware.md |
| DMA MFIFO | Channel 8 into the ring from the scratchpad, VIF1 draining across its end | Matches | vif-hardware.md |
| GIF arbitration | PATH3 stopped mid-IMAGE holds the GIF, whatever IMT says | Matches | discoveries.md |
| EE registers | PRId, FCR0, which IP bit INT0 raises; INT0 and INT1 reach the core 12 and 5 cycles late | Fixed | discoveries.md |

Still unprobed, from the census: the pad and the CDVD (which need a program on the IOP), and the
display registers, whose output can't be read back over ps2link.
