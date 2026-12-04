# Hardware probes

The programs in this folder run on a real PlayStation 2 and measure what its hardware does, so
that the emulator can be held to it. `results/` keeps the console's answers, so the emulator can
be compared with them at any time, without the console.

This is an overview: what a probe is, the files it reads and writes, and what has been found. The
findings are written up in full in `docs/`: [gs-hardware.md](../../docs/hardware/gs-hardware.md),
[vu-hardware.md](../../docs/hardware/vu-hardware.md),
[ipu-hardware.md](../../docs/hardware/ipu-hardware.md),
[vif-hardware.md](../../docs/hardware/vif-hardware.md),
[iop-hardware.md](../../docs/hardware/iop-hardware.md),
[spu2-hardware.md](../../docs/hardware/spu2-hardware.md) and
[discoveries.md](../../docs/discoveries.md).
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

### ps2link for the record, ps2mcp for questions

The answers in `results/` are recorded with the console started by ps2link. ps2mcp
(`../ps2mcp`, an MCP server with its own loader on the console) reaches the same console and
is the better tool for a new question: a register read or a timed sequence with no program
built, a crash returned with its registers, a program held and stepped. It isn't what the
record is made with, because it leaves the console in a different state, tried on 2026-12-03:

- **The same answers:** `depth-ramps`, `bilinear-stq`, `gif-paths`, `gif-mfifo`,
  `ipu-bdec-intra-big` and `ipu-chains` byte for byte; `ee-timing`, `vif-vif-timing` and
  `vu_probe`'s cycle counts within what two runs under one loader differ by.
- **Registers nothing set** aren't the same: `D8_QWC` reads 0 where the record has `0x691B`,
  and `GIF_P3CNT`, read by `gif_dma_probe` with the GIF paused after each of its packets, read
  `0x41C0` in every test under ps2mcp 1.0.0 where ps2link's record has `0x200`. At a program's
  first instruction under ps2mcp 1.2.0 it has read `0x100` and `0x140` (2026-12-04), so it's
  a leftover in each case and no packet of the probe's sets it.
- **The SPU2 isn't on the bus after ps2mcp's reset of the IOP** before 1.1.0, so its registers
  raise bus errors ([iop-hardware.md](../../docs/hardware/iop-hardware.md#open)): `iop-timing`
  hung the console on its SPU2 read. From 1.1.0 ps2mcp's module makes the six writes that put
  it there (ps2mcp's account; not tried from here since).
- **The GS's display registers trap.** ps2mcp watches them through the TLB, so a write to
  PMODE, DISPFB or DISPLAY takes an exception first, and the kernel's mapping above
  `0x12002000` is gone.
- **A probe that takes the kernel's exception handlers** (`cause_probe.c`) runs, but ps2mcp
  can't get the EE back after it, even with its `reset`: the console needs its button.
- **What a program finds at its start** (ps2mcp's `state_test`, 2026-12-04, ps2mcp 1.2.0)
  is the emulator's too for the GIF's STAT, both VIFs' registers that the kernel sets, D_CTRL,
  D_STAT, D0_CHCR and the timers' modes. The console differed in what nothing had set
  (`D_STADR`, `0x7FFDFFF0` here and `0x7BFFFFF0` in ps2mcp's own runs; VIF0's ROW and COL; VIF1's
  ITOP and TOP), in `D2_CHCR` (1, the emulator 0) and in `I_MASK` (`0x1806`, the emulator
  `0x1802`). `I_MASK`'s bit 2 is ps2mcp's own: the same program under ps2link read `0x1802`.
  `D2_CHCR` read 1 under both.
- **ps2link leaves more of its own behind than ps2mcp does.** ps2mcp starts a program through
  the kernel, which resets the GIF and VIF1. Under ps2link the same program found `GIF_STAT`
  0 and not `0xE00`, ps2link's last GIFtag in the tag registers, `D_STAT` `0x00A00044`,
  `D2_MADR` `0x000F8A10` and `T1_MODE` `0xA82`. A probe sets what it reads under either.
- **A program that returns from `main` isn't run under ps2link.** After `state_test` had
  exited there (2026-12-04), the next run printed nothing and ps2link's reset didn't bring it
  back; the console wanted its button. It's so under 1.6.0 and under the build of 2026 alike:
  the IOP's side still answers ping and listens, and nothing asked of the EE happens. A
  ps2link started by `hand_over` resets as any other when nothing has exited under it. Our
  probes sleep at their end.

**Which ps2link.** The record up to 2026-12-04 was made under ps2link 1.6.0 (2020). The card
now holds ps2link's development build of 2026-11-24 (commit `b815f41a`, high-loading, as
1.6.0 was), with 1.6.0 beside it as `PS2LINK-160.ELF`. Tried on 2026-12-04 against the record:

- **The same answers:** `ipu-chains` byte for byte; the four `vif-timing` suites' memory and
  `ee-timing`'s counts within what two runs under one ps2link differ by.
- **Registers nothing set differ again:** `D1_TADR`, `D8_MADR` and `D8_QWC` in the
  `vif-timing` suites, and `GIF_P3CNT`, `0x340` where 1.6.0 left `0x200`. The scripts no
  longer hold the emulator to those: `vif-unpack-probe` leaves TADR out of a transfer that
  isn't a chain, and `gif-dma-probe` compares `GIF_P3CNT` as its difference from the first
  test's. Run on the console under the new build, `gif-dma` then has 0 of 56 differing and
  the `vif-timing` suites 32 of 34, 198 of 210, 241 of 336 and 131 of 198 the same, where the
  record gives 32, 200, 246 and 126: the console's own scatter. The record stays 1.6.0's.
- **It's quicker:** the four `vif-timing` suites took 29 seconds where they took about four
  minutes, since a write to `host:` is now one request.
- **It asks for a file's status** when a program opens one with `fopen`, and closes the
  connection at a reply of the wrong length. `scripts/ps2link` answers it now.

So a finding made with ps2mcp is written as a probe and recorded under ps2link.
`../ps2mcp/scripts/start-from-ps2link` starts ps2mcp on a console running ps2link, and from
1.2.0 ps2mcp's `hand_over` starts ps2link from the memory card in its place.

## The probes

| Script | Program | Measures | Input | Emulator side | Results |
|---|---|---|---|---|---|
| `scripts/gs-probe` | `gs_probe.c` | The GS: coverage, colour, depth, texturing, blending, fog, the tests, lines, mipmaps, texture formats; primitives one to a 32x32 cell, VRAM read back | `probe.cmd`, `GSPROBE1` | `gs-replay` | `<suite>.cmd.gz`, `<suite>.out.gz` |
| `scripts/gs-frame` | `gs_probe.c` | Whole frames that `ps2emu --record-gs` recorded, all of VRAM read back | `<name>.rec`, `GSPROBE1` | `gs-replay` | `frame-<name>.*` (free samples only) |
| `scripts/gif-packet-probe` | `gs_probe.c` | The GIF: packed formats, REGLIST, IMAGE, tags' NLOOP, NREG and PRE, through PATH1, PATH2 and PATH3; the GIF's channel in chain mode; the scratchpad's channels; packets drawing one to a cell, VRAM read back | `probe.cmd`, `GSPROBE1` | whole emulator | `gif-<suite>.cmd.gz`, `.out.gz` |
| `scripts/vu-probe` | `vu_probe.c` | VU1: Q's and P's latencies, flags, waits, hazards, random numbers, the EFU's results, integer loads with several fields | `probe.cmd`, `VUPROBE1` | `vu-replay` | `vu-<suite>.*` |
| `scripts/ipu-probe` | `ipu_probe.c` | The IPU: every command's registers and output, for bitstreams coded to order | `probe.in`, `IPUPROB1` | whole emulator | `ipu-<suite>.in.gz`, `.out.gz` |
| `scripts/vif-unpack-probe` | `vif_unpack_probe.c` | VIF1's UNPACK, starting VU1, DMA chains, the MFIFO; VU1 memory and registers read back | `probe.in`, `VIFPROB2` | whole emulator | `vif-<suite>.in.gz`, `.out.gz` |
| `scripts/iop-probe` | `iop/iop_probe.c`, `iop/iop_probe_loader.c` | The IOP's hardware: the pad and the memory card through SIO2, reply by reply, the CDVD's S commands, disc reads, timed, and the SPU2's voices, mixing, reverb, IRQ and AutoDMA, through its registers and sound RAM read back | `probe.in`, `IOPPROB1` | whole emulator | `iop-<suite>.in.gz`, `.out.gz` |
| `scripts/sif-probe` | `sif/sif_probe.c`, `sif/sif_probe_iop.c` | Round trips from the EE to the IOP, timed with Count: a SIF register read, the mailbox flags, a SIF command, an RPC call | none | whole emulator, at each `--lookahead` | `sif-latency.out.gz` (printed lines) |
| `scripts/ask` | `vu_probe.c`, `fpu_div_probe.c` | Not a suite: asks the console what an EFU instruction, the VUs' DIV, SQRT or RSQRT, or an FPU instruction gives for any list of inputs, and writes rows of inputs and answers for a search (`experiments/README.md`, "Tools for a search"). `--suite` writes a kept `values-` suite's rows without the console |
| `scripts/ee-timing` | `ee_timing.c` | The EE's core timed with Count: issue, the multiplier, divider and FPU, loads and stores cached, missing, uncached, accelerated and to the scratchpad, register reads, the instruction cache | none | whole emulator | `ee-timing.out.gz` (printed lines) |
| `scripts/iop-timing` | `iop_timing/iop_timing.c`, `iop_timing/iop_timing_loader.c` | The IOP's core timed with a 32-bit timer on its clock: issue, the multiplier and divider by operand, loads and stores through KSEG0, KSEG1 and the scratchpad, the data cache's size and line, register reads, the instruction cache's size | none | whole emulator | `iop-timing.out.gz` (printed lines) |
| `scripts/gif-dma-probe` | `gif_dma_probe.c` | DMA to the GIF, normal and chained, with TTE and without, packets ended and left open; GIF_STAT and the GIF's tag registers read after each | none | whole emulator | `gif-dma.out.gz` (printed lines) |
| `scripts/vpu-stat-probe` | `vpu_stat_probe.c` | VPU_STAT, VIF0_STAT and D0_CHCR polled, samples kept in the scratchpad, while VIF0 takes an UNPACK (six formats, three lengths), an MSCAL, both, or NOPs, and while VU0 runs from VCALLMS; and single reads timed | none | whole emulator | `vpu-stat.out.gz` (printed lines) |
| `scripts/fpu-probe` | `fpu_probe.c` | The EE FPU's ADD.S and SUB.S over 540 pairs of operands whose exponents differ by 0 to 26: the guard bit | none | whole emulator | `fpu.out.gz` (printed lines) |
| `scripts/console-id` | `console_id.c` | Which console this is: the EE's PRId and FCR0, the GS's revision and ID from CSR, the BIOS's version from `rom0:ROMVER`; with `scripts/iop-probe --only drive-model` for the model's name. In [docs/hardware/README.md](../../docs/hardware/README.md) |
| `scripts/fpu-probe --set cause` | `cause_probe.c` | Cause and Status as a handler finds them at each kind of EE exception: the codes, BD in a delay slot, and what of CE stays after a coprocessor was unusable | none | whole emulator | `ee-cause.out.gz` (printed lines) |
| `scripts/fpu-probe --set breakpoints` | `breakpoint_probe.c` | The EE's breakpoint registers: an instruction's address, a load's or a store's, and a value, in user and kernel mode, in a delay slot, with each enable bit off in turn; what Cause, Status, ErrorEPC and BPC hold in the handler | none | whole emulator | `ee-breakpoints.out.gz` (printed lines) |
| `scripts/ee-probe` | `ee_probe.c` | PRId, FCR0, INT0's and INT1's delays, unnamed registers, scratchpad transfers back to back and how long a DMAC access waits for one | none | by hand | printed |
| `scripts/gif-probe` | `gif_probe.c` | The GIF's arbitration when PATH3 stops mid-IMAGE | none | by hand | printed |
| `scripts/vif-probe` | `vif_probe.c` | What VIF1 takes of a DMA tag with TTE, mid-UNPACK | none | by hand | printed |

The last three print what they find to the console and have no saved answers; the same programs
run in the emulator with `ps2emu --bios <bios> --elf build/<name>probe/<name>_probe.elf <cycles>`.

All the probes' scripts take `--only <text>` to run the suites whose names contain it, `--host`
for the console's address (192.168.1.251 by default), and `--offline`. The ones with saved answers
run the reference by default, and also take `--jit` (the playable emulator, the EE and VUs through
the JIT), `--vulkan` (the playable emulator, the GS drawing on the GPU) and `--report <file>`, which adds a line of JSON per suite with how many values
matched, of how many. `scripts/accuracy-status` uses those to write
[docs/accuracy-status.md](../../docs/accuracy-status.md). They run the emulator's side of their
suites at once, `--jobs` of them (every thread by default), each in a folder of its own; the
console's side runs one suite at a time, as there's one console. The whole-emulator probes stop
the emulator when the probe program prints that it's finished (`ps2emu --stop-on`), keeping the
cycle count as a timeout.

## File formats

All are little-endian. Each program's source starts with a comment giving its format exactly;
this is a summary.

**GS, `GSPROBE1`** (`gs_probe.c`, `gs-replay`). 64-bit words: the magic, then commands, each a
kind and its operands, ending with 0. Kind 1, `register value`, writes a GS register, through
PATH3 as A+D. Kind 2, `bitbltbuf trxpos trxreg qwc`, reads `qwc` quadwords of VRAM back. Kind 3,
`path qwc quadwords...`, sends GIF packets as they are through PATH1 (copied to VU1's data
memory and kicked by a microprogram), PATH2 (behind VIF1's DIRECT) or PATH3. Path 4 is PATH3
as a DMA chain: a header quadword with CHCR's TTE and TIE, the number of tags to relocate and of
quadwords for the scratchpad, then those tags' indices, then the chain. Path 5 runs the same
chain into the scratchpad (SPR-to) and sends the scratchpad on to the GIF as an IMAGE, so it can
be read back; path 6 moves a packet out of the scratchpad (SPR-from) and sends it from memory;
path 7 sends a chain through the MFIFO, from a given place in its ring, for the GIF to drain;
path 9 sends to the scratchpad in normal mode, with TTE or without;
path 8 sends a packet in normal mode with CHCR's TTE set, which normal mode has no tags for. The
output is every read's data, one after another; most suites read the 512x256 frame once, as
32-bit words, so the output is a picture. `gs-frame`'s recordings use the same format and begin
by writing what VRAM held.

**VU1, `VUPROBE1`** (`vu_probe.c`, `vu-replay`). The magic, a count of cases, then each case's
start address, code and data sizes, code and data. The output has, for each case, the EE cycles
from starting VU1 to seeing it stop, as 64 bits, 64 bits of zero, then all 16 KB of data memory.

**IPU, `IPUPROB1`** (`ipu_probe.c`). 32-bit words: the magic, then commands ending with 0: 1
resets the IPU; 2 writes IPU_CTRL; 3 starts feeding a bitstream through DMA channel 4 (its
quadwords follow, from the next quadword of the file); 4 runs an IPU command and takes a given
number of quadwords of output through channel 3; 5 starts feeding a DMA chain on channel 4,
relocating the tags it lists; 6 stops channel 4 and starts it again with a given CHCR. The output has, for each kind 4, six words
(whether it finished, IPU_CMD as two words, IPU_CTRL, IPU_BP, and how far channel 4 has fed),
then the output quadwords, any not delivered left as `0xCDCDCDCD`.

**VIF1, `VIFPROB2`** (`vif_unpack_probe.c`). The magic, then tests, each four words (the
packet's quadwords, how much VU1 data memory to send back, how to send it, and how many words
need relocating), the relocations, then the packet. A packet goes in normal DMA, as a chain on
channel 1 (its tags relocated to where it landed), or through the MFIFO from the scratchpad.
Before each, VIF1 is reset and VU1's data memory filled with `0xA5000000 | address`, so a word
nothing wrote is obvious. The output has, for each test, 24 words (whether it went, then VIF1's
registers), 8 words of DMA registers (channel 1's CHCR, MADR, QWC, TADR, ASR0 and ASR1, and
channel 8's MADR and QWC), then the data memory. The second word's top bits choose VIF0, channel 0 and VU0 instead (bit
31), VU's code memory sent back instead of its data memory (bit 30), TTE for a chain (bit
29), and CHCR's DIR clear, as Katamari Damacy starts VIF0 (bit 28). ASR0 and ASR1 are offsets
from the packet unless they're 0.

**IOP, `IOPPROB1`** (`iop/iop_probe.c`). An IOP module, which `iop/iop_probe_loader.c` loads on
the EE, after the BIOS's SIO2MAN. 32-bit words: the magic, then tests ending with 0. Kind 1,
`port length ctrl1 ctrl2 bytes...`, is one SIO2 transfer through SIO2MAN, with SEND1 and SEND2
for each port set to ctrl1 and ctrl2, its bytes padded to a word. The
output has, for each, a word of 1, RECV1, RECV2, RECV3 and a word of 0, then the bytes that came
back, padded to a word. Kind 2 writes SIO2's registers as they stand, for finding out how a
driver set them. Kind 3, `command count params...`, is one CDVD S command; its output is whether
it finished, the S status before and after, the number of result bytes, and 32 bytes of results.
Kind 4, `sector count spindle pattern`, is a read through CDVDMAN's `sceCdRead`; its output is
what it returned, the error, the drive status after and before, the disc type, the time it took
in the IOP's clock as two words, and an FNV-1a hash of the sectors, never the sectors. Kind 5 is
the disc's size, kind 4's output with the size from the primary volume descriptor as its last
word. Kind 6, `media`, spins the drive up and waits for it: standby's result, the milliseconds
it took, the readiness, the drive status, the disc type and how long it waited for readiness, in
tenths of a second. Kind 10 is boot certification from `rom0:ROMVER`, with kind 3's output. Kinds
7, 8 and 9 are diagnostics: the CDVD's registers, a break, and an N command written straight to
the drive. Kind 11, `milliseconds`, pauses, with no output. Kind 12, `offset value`, writes an
SPU2 register, and kind 15, `address value`, a word at 0xBF80xxxx, for the SSBUS's settings;
neither has output. Kind 13, `address count halfwords...`, writes sound RAM through core 0's data
port; its output is whether it finished. Kind 14, `offset value count interval registers r0 r1
r2 r3`, writes one SPU2 register, then reads up to four `count` times, `interval` IOP cycles
apart; its output is the count, then each reading's time and its halfwords. Kind 18, `sector count speed`, is a DVD read as a game's CDVDMAN makes it: N command 0x08
written straight to the drive, 2064-byte sectors through DMA channel 3, with the CDVD's and the
channel's interrupts masked; its output is whether it finished, the error and N status
registers, the disc type register, the time, a hash of the data, and the first and last
sectors' headers and EDCs. Kind 19 is the table of contents through `sceCdGetToc`: what it returned, the
error, the time, and the 2064 bytes. Kind 20, `which sector`, is a seek (1), pause (2), stop (3)
or standby (4) through CDVDMAN: what it returned, the error, the drive status before and after,
the time, and the drive and sticky status registers. Kind 21, `address mask`, clears bits in an IOP register with interrupts off, and
outputs what it held. Kind 22, `blocks`, is an AutoDMA transfer to core 0 as libsd starts one,
of marked blocks; its output is whether it finished, the time, and when each block was taken. Kind 16, `address count`,
reads sound RAM back through core 0's DMA channel; its output is whether it finished, then the
halfwords. Kind 17, `address count value`, fills sound RAM with one halfword.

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
- A test of the IOP's hardware is a new kind in `iop/iop_probe.c`, and a new suite in
  `scripts/iop-probe`, rather than a new program.
- The console's memory card holds its owner's saves: only commands that read, transfers exactly as
  long as the reply, and no card data saved, as `scripts/iop-probe`'s card suite does.
- Never save a game's data here: a recording from a game holds its VRAM. Only what the scripts
  generate, or free samples.

## Findings

What each probe has found, by the document that writes it up. *Matches* means the emulator
already did as the console does; *fixed* that it didn't and now does; *measured* that the
console's behaviour is known and written down, but not modelled; *open* that it isn't understood
yet.

### The GS, in [gs-hardware.md](../../docs/hardware/gs-hardware.md)

| Area | Finding | Status |
|---|---|---|
| Coverage | Triangles and sprites cover pixels by their centres, top-left rule | Matches |
| Gouraud colour and fog | Blocks of 8x2 pixels, gradients through an 8-bit reciprocal, 10 and 4-bit steps, the anchor's two products each cut to 10 bits, nothing held to the vertices' range; mirrored for left-hand middle vertices but never for a flat top or bottom | Fixed; every pixel of every kept triangle suite |
| Depth | Groups of 4 pixels anchored at their third; gradients through the setup reciprocal's tangent line, in halves where a difference passes 16 bits | Fixed; every pixel but those of the row below |
| Depth's reciprocal | The area's 32-bit reciprocal follows a line with a whole-number slope in each bucket, with 1/d's curve added and the bucket's own offset; the slopes and offsets read off the console for all 256 | Fixed for 97% of 46,000 areas; the scatter left is open |
| Z under a 16-bit frame | A 32- or 24-bit Z buffer paged as the frame is, rows 16 apart sharing Z | Fixed |
| Lines | The pixel nearest the line at each step of the longer axis; ends decided by half-pixel diamonds, whose edges count by the line's longer axis | Fixed; every line |
| Line colour | The triangles' rule along the line, mirrored for leftward lines; the blocks count from the first pixel drawn, which a line starting inside a diamond doesn't reach; an exactly diagonal line is coloured along its row | Fixed; every pixel |
| Mipmaps | With REPEAT, bilinear filtering past level 0 wraps its second texel at level 0's size, reading past small levels | Fixed |
| Level of detail | K less 2^L levels for each of Q's exponents, less a step from a table by the top 7 bits of Q's mantissa; once for 4 pixels by 2 | Fixed; every pixel; where the steps for L of 0 and 1 come from open |
| Textures | Every format, palette layout, alpha expansion and texture function | Matches |
| Other modes | Strips, fans, points, 24-bit buffers, context 2, region clamping, blending, the tests, dithering | Matches |
| Bilinear filtering | 4-bit weights, across first and cut, then down; the second texel wraps at 8 on smaller textures | Fixed; every pixel |
| Sprites' texture coordinates | Step from the first vertex by a gradient through the setup reciprocal, cut to 15 bits, landing just short of a texel boundary | Fixed; every pixel |
| S, T and Q | 1/Q from a table of 128 lines; S, T and Q held at one exponent, cut to 15 bits, a sprite's first Q counted though nothing is divided by it | Fixed; 2 pixels of `st-q-ramps-floats` open, on Q's gradient where it's steep |
| Depth test off | ZTE 0 passes every pixel and writes no Z | Fixed |
| Z buffer layout | With the frame in a Z format, the Z buffer is laid out as a colour buffer | Fixed |
| Masks, FIX blending, Z formats | FBMSK, SCANMSK, (Cs - Cd) * FIX + Cd, PSMZ24 and PSMCT16S frames, PSMZ16S depth | Matches |
| Z formats as textures | Read as their colour twins, alpha expanded by TEXA | Matches |
| Texture format 0x09 | Sampled as PSMCT24 | Fixed |
| Transfer format 0x3F | Takes 32 bits of data a pixel and writes four | Fixed; `format-3f-transfers` exact |
| AA1 | Coverage a distance across the edge's minor axis; a fringe outside triangles, tested against Z but not written, each of a triangle's four kinds of edge stepped as measured; lines write no Z; points and sprites ignore it | Fixed in part; every suite within 1%; corners, ends and lines open |

### VU1, in [vu-hardware.md](../../docs/hardware/vu-hardware.md)

| Area | Finding | Status |
|---|---|---|
| Timing | Q's and P's latencies, flags' delay, WAITQ and WAITP, data hazards stalling four cycles | Fixed (WAITP was a cycle late; hazards added) |
| EFU sums and series | ESADD, ESUM in PS2 arithmetic; ESIN and EEXP by the manual's series, the constant added before the last term, each product with its operands the console's way round | Fixed; ESADD, ESUM and ESIN exact, EEXP 477 of 480 |
| The divider, EFU roots, EATAN | DIV, SQRT, RSQRT and the EFU's roots and reciprocals step by one table fitted to a console's quotients; EATAN by its series in the console's order | Fixed; DIV and the EATANs exact, the roots 1 to 4 of 480 off; the table's logic open |
| Integer loads | ILW and ILWR with several fields OR x, y and z, w only alone; the address read once | Fixed |

### The IPU, in [ipu-hardware.md](../../docs/hardware/ipu-hardware.md)

| Area | Finding | Status |
|---|---|---|
| VDEC, FDEC and DC decoding | As the manual's tables say | Matches |
| CSC | Luma below 16 isn't clamped; products cut toward zero | Fixed; every pixel |
| Skips | A skip passing the 64 bits from the stream's word takes 32 fewer | Fixed |
| After a macroblock | 8 zero bits start a search for a start code; anything else there is ECD; zeros forever keep it busy | Fixed |
| Errors | Planes decoded before an error are still sent; MPEG-1 DC sizes past 8 and escape level 0 are errors, the escape leaving the stream before it; some leave the IPU busy until a reset | Fixed; which errors stick is a fit, the rule open |
| Coefficients past the 64th | Not an error. A block's place is counted in 7 bits: 64 to 127 are dropped, 128 on are the next block's, and later blocks move one on; run on twice in a macroblock, the IPU stays busy | Fixed; every command of `bdec-overflow` |
| CBP | Cleared as any command starts | Fixed |
| Alternate scan | Coefficients weighted by their place in the block, as the standard says | Fixed; `libmpeg` decodes it exactly |
| Samples | The inverse DCT is distributed arithmetic, columns then rows; a sample far out of range wraps at 10 bits before saturating | Fixed; every sample |
| Emptied stream | After a reset or BCLR, IPU_CMD and IPU_TOP show the first word of the 64 bits two 64s past those read, held at the last fed; FDEC waits for data before it skips | Fixed |
| Empty macroblocks | A coded block pattern of 0 in MPEG-2 matches; in MPEG-1 it's an error that reads nothing | Fixed |
| IDEC | Slices read as the manual says, to RGB32 and RGB16, dithered, signed; CBP 0x3F after | Fixed; pixels as BDEC's last samples |
| Channel 4 chains | CNT, NEXT, REF, REFE feed as the manual says; resumed partway, it goes on to the next tag whatever CHCR's TAG says | Fixed |
| Channel 4 CALL and RET | The channel stops at the tag: read, nothing sent, MADR after it and TADR at it, its interrupt raised | Fixed |
| TADR during a CNT | Stays at the CNT's tag until its data has gone; started with no data in flight, the channel reads the tag at TADR whatever TAG says | Fixed |

### VIF1 and DMA, in [vif-hardware.md](../../docs/hardware/vif-hardware.md)

| Area | Finding | Status |
|---|---|---|
| VIF UNPACK | Elements of every format, skipping, masks, modes, TOPS | Matches |
| VIF missing fields | V2's Z is X and W is Y when in the same 64 bits; V3's W is the next element when in the same 64 bits | Fixed; all 52 format tests, and V2-32 from a quadword's start |
| VIF filling | Filled vectors hold the next vector's data as a V2, broadcast, or the next pixel, not the row; a look-ahead that finds the FIFO empty fills from the last data read | Fixed; every vector; whether a look-ahead starves is a fit, right for 882 of 916 measured |
| VIF mode 3 | Data as it is, kept in the row, even where protected | Fixed |
| VIF V4-5 with masks and modes | Row in x clears y, in z clears w; offset adds nothing; difference acts as mode 3 | Fixed |
| VIF starting VU1 | MPG, MSCAL, MSCNT, MSCALF, ITOP, the double buffer | Matches |
| VIF codes | MARK, MSKPATH3, DIRECT, DIRECTHL, flushes after MSCAL | Matches |
| VIF interrupt bit | A MARK's doesn't stall; stalled, VPS reads 2 and FQC leaves out two quadwords | Fixed |
| DMA chains | Every tag, CALL and RET, IRQ with TIE | Matches |
| DMA third CALL | A CALL with the address stack full stops the channel at the tag, raising its interrupt status | Fixed |
| VIF leftovers | Filling past an UNPACK's data reads the codes after; V4-5's column clears its pair; ME1 lets VIF0 pass VIF1's codes | Fixed |
| DMA MFIFO | Channel 8 into the ring from the scratchpad, VIF1 draining across its end | Matches |
| DMA MFIFO with TTE | VIF1 draining the ring with TTE, tags' codes taken, with TIE and without; channel 8 started with DIR set | Matches |
| DMA chain resumed | VIF1's chain started partway through a tag's data, by CHCR's TAG as written, with TTE and without | Matches |
| DMA normal mode with TTE | To the scratchpad, and VIF1 reading back from the GS with TTE and TIE: the bits change nothing | Matches |
| DMA GIF chains | Every tag, CALL and RET, empty tags, REF from the scratchpad, TIE, TTE | Matches |
| GIF registers after PATH3 | P3TAG holds the last tag's NLOOP and EOP; GIF_CNT's upper field counts PATH3's quadwords since power on; P3CNT reads 0x200 | Fixed; GIF_CNT inside a packet open |
| DMA scratchpad | SPR-to chains of every tag, TIE; SPR-from normal | Matches |
| DMA scratchpad bursts | A DMAC register access waits until a scratchpad transfer finishes; 2.5 cycles a quadword | Fixed; the EE's wait not charged |
| DMA MFIFO to the GIF | The GIF's channel draining chains round the ring, wrapping | Matches |
| VIF0 | STCYCL, STMASK, STMOD, ITOP, MPG, FLUSHE, UNPACK, chains with TTE, REF | Matches |
| VIF0 and VIF1's codes | OFFSET, BASE, MSKPATH3, FLUSH, FLUSHA, DIRECT, DIRECTHL stall VIF0 with ER1 | Fixed |
| DMA VIF1 in CALLs | REF, CNT, NEXT, empty CALLs, one and two deep; an empty END with IRQ and TIE | Matches |
| DMA SPR-to TTE | Each tag's whole quadword written into the scratchpad ahead of its data | Fixed |

### The IOP, in [iop-hardware.md](../../docs/hardware/iop-hardware.md)

| Area | Finding | Status |
|---|---|---|
| Pad replies | Every config-mode reply, VREF (0x40) and motor mapping (0x4D) included, and reads in every mode | Matches |
| Pad reply length | The pad answers only its reply's bytes; past them the line reads 0xFF, and RECV1 flags the transfer as short | Fixed |
| Pad outside config | A config command gets only the mode byte back | Fixed |
| Pad unknown commands | 0x48 and 0x4E answer in config mode | Fixed |
| SIO2 RECV3 | The transfer's length received, in the high half | Fixed |
| Memory card | Specs, probe, reads and their checksums, the end of a read | Matches |
| Memory card replies | 0xFF while the command goes out; the terminator's replies | Fixed |
| CDVD S commands | Version, clock, model, settings, the sticky flags' reset (0x05), power-off cancelled (0x1B): status bits and result lengths | Matches; values differ by console |
| CDVD boot certification | Without S command 0x1A, the drive never says it's ready, and every read fails | Measured; not required here |
| CDVD reads | Every read's data, by hash | Matches |
| CDVD DVD sectors | N 0x08's 2064-byte sectors: ECMA-267's ID, IED and EDC | Fixed |
| CDVD table of contents | A DVD's: PCSX2's layout, then an EDC | Fixed |
| CDVD seek, pause, stop | A seek is the read's curve less 45 ms; a stop leaves status 0 and costs a spin up | Seek modelled; stop measured |
| CDVD N 0x08 timing | Pauses every 64 sectors, by speed byte 0x02 or 0x83; slower 64-sector reads | Measured |
| CDVD read-ahead | A window of four ECC blocks from where a read began, moving on 32 sectors at a time | Modelled |
| CDVD read timing | 1.1 ms at least; streaming 8 to 13 MB/s on ECC blocks, 2.4 off them and for long reads; seeks of 47 to 201 ms by distance | Modelled; 84 of 108 within a quarter; spin up, speed changes and unaligned streaming open |
| EE to IOP round trips | Mailbox 284 cycles, SIF command 5,738, RPC 18,330 (medians) | Within 5% of the console once the IOP's timing was modelled; the reference's latency unfitted |
| IOP core timing | Multiplier early-out, a 1 KB data cache, an 8 KB instruction cache, uncached memory, ROM and register waits, the store buffer | Modelled; within 10% but one test |

### The SPU2, in [spu2-hardware.md](../../docs/hardware/spu2-hardware.md)

| Area | Finding | Status |
|---|---|---|
| Setting up | Voices don't run until the S/PDIF output register is reset | Matches |
| Envelope rates | Attack, decay, sustain and release, linear and exponential, at the documented rates | Matches |
| Envelope rounding | An exponential decrease rounds its step down | Fixed |
| Envelope phases | Each waits a whole period before its first step; an exponential attack past 0x6000 slows as two more of shift | Fixed |
| Release | A step can overshoot 0, and reads back negative for a sample | Fixed |
| Key on and off | On the next even sample; then six samples of fetching before the envelope starts | Fixed |
| NAX | The next halfword fetched, four ahead of the one decoded, never a header | Fixed |
| Flags | Taken as the voice fetches past a block; an end without repeat mutes and jumps to the loop | Fixed |
| Voices | Never stop once keyed on, even released or muted | Fixed |
| Sound RAM rings | Voices 1 and 3, each core's dry and wet mixes, and core 0's output, written each sample | Fixed |
| Decoding | Prediction and interpolation round down after summing; what's heard runs ahead of the fetching | Fixed; 5 of 971 samples one apart |
| Output mix | Voices in bits 8 to 11, input in 4 to 7, external in 0 to 3 | Fixed |
| Attribute bits | Bit 14 lets the voices into the output; bit 15 doesn't silence a running core | Fixed; bit 15 partly open |
| Input | A core plays its input buffer without AutoDMA | Fixed |
| Volumes | Multiply and shift right by 15, rounding down | Fixed |
| Reverb | Sides on alternate samples, right first; 39-tap filters including the current sample; always heard, bit 7 gating writes; a plain 16-bit effect volume | Fixed; within 1 by path, 3 together |
| IRQ | A voice reads a sample after NAX moves; a write raises it one past; the reverb's writes raise it, not its reads | Fixed |
| Core 1 | A voice's ENVX, NAX and ENDX, STATX, as on core 0 | Matches |
| AutoDMA | A block per half played, into the half just played; the position runs on; nothing cleared | Fixed |
| Pitch modulation | The voice before's output of two samples ago scales the step | Fixed; all 24 tests of `spu-modulation` |
| IRQ info bit 4 | Comes and goes by no rule found | Open |

### Elsewhere, in [discoveries.md](../../docs/discoveries.md)

| Area | Finding | Status |
|---|---|---|
| VIF and DMA tags | VIF1 takes only a tag's upper half with TTE, even mid-UNPACK | Fixed |
| GIF arbitration | PATH3 stopped mid-IMAGE holds the GIF, whatever IMT says | Matches |
| GIF packets | Every packed format and descriptor, REGLIST, IMAGE in formats 2 and 3, NLOOP 0, NREG 16, through all three paths | Matches |
| GIF PRE | The tag's PRIM is sent in PACKED mode only, not REGLIST | Fixed |
| EE Cause | Bits 28 to 30 are set from reset; CE changes only at a coprocessor unusable and stays; COP3's opcode is a reserved instruction | Fixed: the reset value |
| EE breakpoints | A second-level exception before the instruction or the access; the address is the instruction's own; a load's value is caught two instructions late, none after a delay slot; ITE and DTE change nothing | Fixed: they did nothing before |
| EE registers | PRId, FCR0, which IP bit INT0 raises; INT0 and INT1 reach the core 12 and 5 cycles late | Fixed |

Still unprobed, from the census: the CDVD's N commands other than reads; the memory card's
writes, erases and MagicGate, which would change a card; and the display registers, whose output
can't be read back over ps2link. The census of 2026-11-15, through Katamari Damacy, Disgaea and
Sonic, added 27 more: VU0's work through VIF0 (MSCAL, UNPACK V3-32, its DMA), drawing modes
Katamari uses, PATH3 tags with NLOOP 0, progressive scan, a 16-bit Z buffer with ZMSK and a
PSMT8 read back; `build/usage/report.txt` lists them, after `scripts/usage report`. The console answered
suites for most of them on 2026-11-16: `vif-unpack-probe`'s `vif0-programs` and `games-2`
(Katamari's VIF0 and VU0 work, its VIF1 UNPACK V2-32 with masks), `gs-probe`'s
`game-primitives-2`, `game-tests-2`, `game-filters-2`, `game-buffers-2` and `game-leftovers-2`
(Katamari's drawing modes and blend, Sonic's Z16 with ZMSK and PSMT8 read back, Gran Turismo
4's point), and `gif-packet-probe`'s `gif-games-2` (Disgaea's NLOOP 0 tags through PATH3,
REGLIST with TEX0_2, GIF chains' REF in a CALL and empty CNT and REFE, normal mode with TTE).
`vif-timing` followed, timing an UNPACK sent behind an MSCAL against the program it started.
The census of 2026-11-19 found one more, Tekken Tag Tournament's pixel test (alpha NEVER, failed
pixels writing only the frame, depth GREATER), which `gs-probe`'s `game-tests-3` covers.
The census of 2026-12-03 named five families' worth, and the console answered a suite for each
the same day, every one as the emulator already did: `ipu-probe`'s `bdec-game-settings` (the
nonlinear quantiser scale with the second intra table and no alternate scan, non-intra
macroblocks at DC precision 2, SETVQ), `vif-unpack-probe`'s `flush-interrupts` (the interrupt
bit on FLUSH, which Gran Turismo 4 sets half a million times) and `chains-without-tie` (VIF0's
and VIF1's chains started without TIE, as games start most), `gs-probe`'s `game-textures-2`
(Katamari Damacy's PSMCT16 texture with RGB alone) and `iop-probe`'s `spu-games-2` (three
key-ons), and then `mfifo-tte` (VIF1 draining the MFIFO with TTE, and the scratchpad's channel
started with DIR set, as Tekken Tag Tournament and Final Fantasy X do), `resumed` (VIF1's chain
resumed with TTE), and `gif-packet-probe`'s `gif-scratchpad-normal` and `gif-read-with-tte`
(normal mode with TTE, to the scratchpad and from the GS). Left from it: SIF1 resumed; the
second display circuit's registers; and the memory card in port 2.
`vif-timing-4` followed on 2026-12-04, for the VIFs' timing with nothing in its way: a stream
that writes a count to one cell of the VU's memory, and a program that loads the cell at a
chosen cycle, 8 cycles in a row or every other cycle (docs/hardware/vif-hardware.md, "How fast
the VIFs go").
`--offline` skips a suite the console hasn't run.
