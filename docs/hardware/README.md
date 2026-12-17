# Hardware

What this project has measured of a PlayStation 2, part by part, for anyone writing homebrew or
an emulator. Each page says how every fact is known, keeps what isn't understood in an "Open"
list, and names the script that repeats each measurement; the console's raw answers are in
[tests/hardware/results](../../tests/hardware/results).

| Page | What |
|---|---|
| [for-emulator-authors.md](for-emulator-authors.md) | Where to start: the twenty-one findings most likely to matter to another emulator, each with what it shows as and how to check it |
| [ee-hardware.md](ee-hardware.md) | The EE core, its FPU, interrupts and timing |
| [vu-hardware.md](vu-hardware.md) | The vector units |
| [vif-hardware.md](vif-hardware.md) | The VIFs, the GIF and DMA |
| [gs-hardware.md](gs-hardware.md) | The GS: which pixels are drawn, and with what. Each rule once, as it stands; how they were found is in [history/gs-notebook.md](../history/gs-notebook.md) |
| [ipu-hardware.md](ipu-hardware.md) | The IPU |
| [iop-hardware.md](iop-hardware.md) | The IOP, the SIF, SIO2 and the CDVD |
| [spu2-hardware.md](spu2-hardware.md) | The SPU2 |
| [tables](tables) | Tables read off the console, as data, and a program that computes from them |
| [findings.md](findings.md) | Every finding of these pages, a line each, with a link |
| [pcsx2-compared.md](pcsx2-compared.md) | What running the suites in a second emulator said about this one: where it was behind, where the console's answer was reached twice, and which rules stand on these measurements alone |

## The console

**Everything was measured on one console.** Nothing here has been checked on a second, so a
table or a constant may be this revision's and not every PS2's: where a page says "a PS2
does", read "this one does". The pages say so again where it matters most.

**A second console has answered one question only** (2026-12-17): a SCPH-70011, BIOS
`0200AC20040614`, drive controller 1.6.0, EE PRId `0x2E42`, GS revision `0x1C`. Three of its
drive's S commands were read, which the first console's drive hasn't got, and its model's
name, which it gives as the first does ([discoveries.md](../discoveries.md)). None of the
suites has been run on it.

| | |
|---|---|
| Model | SCPH-30001, from the drive controller (S command 0x17) |
| BIOS | v1.10 for America: `rom0:ROMVER` reads `0110AC20000727` |
| EE | PRId `0x2E20`; the FPU's FCR0 the same |
| GS | CSR reads `0x5515406C`: revision `0x15`, ID `0x55` |
| Drive controller | Version 1.2.4 (S command 0x03 answers `01 02 04 00`) |

`scripts/console-id` reads the BIOS's version and the EE's and GS's numbers
(`tests/hardware/console_id.c`), and `scripts/iop-probe --only drive-model` the model's name;
run both again before trusting answers from another console. Read on 2026-11-28.

The emulator boots another model's BIOS, a SCPH-39001's (v1.60), so what's *observed* of the
BIOS on the emulator is that one's, and what's *measured* is the SCPH-30001's.

## What was looked for elsewhere

On 2026-12-02 the GS's and the VUs' suites were run in PCSX2, to check this emulator against
a second implementation ([pcsx2-compared.md](pcsx2-compared.md)). It corrected two rows of
the table below: bilinear's rounding and fog's weight aren't new, and are marked there as
reached twice.

Whether a finding is new is a claim about everything else, and only a little of that was read.
On 2026-11-28 the GS's headline findings were set beside three things: the scanline code of
PCSX2's software renderer (`GSDrawScanline.cpp`), the author's account of paraLLEl-GS (a
Vulkan compute renderer for the GS, July 2024), and the two public collections of PS2 hardware
tests, PCSX2's HardwareTests and ps2autotests. Not read: PCSX2's vector helpers and its
rasteriser's set-up, any other emulator's source, and the community's wikis beyond what a search
turned up. So "not found" below means not in those, and nothing more.

**No public test of the GS's drawing arithmetic was found.** PCSX2's HardwareTests has five
tests, none of drawing; ps2autotests' GS folder tests signals and labels. paraLLEl-GS's author
writes that he knows of no bit-exact description of the GS's stepping, and doubts that PCSX2's
software renderer is exact to the hardware.

| Finding | Elsewhere |
|---|---|
| Pixels sampled at whole coordinates, top-left rule | Known: paraLLEl-GS's account says both |
| ST keeps 24 bits of each float | Known: the manual, and paraLLEl-GS's account |
| Bilinear filtering: 4-bit weights, across and then down | Known, rounding and all: reached twice on the console's suite (2026-12-02) |
| AA1 with ABE: coverage replaces an alpha of exactly 0x80 | Already in PCSX2, which replaces only alphas equal to 0x80; and its edge pass writes no Z |
| 1/Q from a table of 128 lines; S, T and Q on one exponent, cut to 15 bits | Not found. PCSX2 divides floats |
| A coordinate held at ±2,048 texels; S over a Q of zero | Not found |
| The level of detail from a table by the top 7 bits of Q's mantissa, once for 4 pixels by 2 | Not found. PCSX2 takes a logarithm for each pixel |
| Bilinear's second texel wrapping at 8 on smaller textures | Not found. PCSX2 wraps every size alike |
| Gouraud colour in blocks, through an 8-bit reciprocal | Not found. PCSX2 steps colour evenly |
| Depth's groups of 4, its halves, and the setup reciprocal's tangent line | Not found. PCSX2 steps Z in 64 bits |
| Fog weighing FOGCOL by 256 − F, rounded once | Known: reached twice on the console's suite (2026-12-02) |
| A line's pixels by the diamond rule | Not settled: paraLLEl-GS's account says lines are Bresenham's, without the ends |
| AA1 without ABE blending by ALPHA; a line's coverage of 127 | Not found |
| A PSMCT16 frame folding a 24-bit Z buffer | Not looked for |

The other parts' findings (the EE's, the VUs', the VIFs', the IPU's, the IOP's and the SPU2's)
weren't looked for elsewhere at all.

## The tables

[tables](tables) holds what the emulator would otherwise keep only as arrays in its source,
written by `scripts/hardware-tables` and held to the source by `scripts/gs-check`:

| File | What |
|---|---|
| [gs-reciprocal-lines.csv](tables/gs-reciprocal-lines.csv) | The 128 lines the GS takes 1/Q from |
| [gs-level-of-detail-steps.csv](tables/gs-level-of-detail-steps.csv) | The level of detail's step for each 1/128 of Q's mantissa, at each L |
| [gs-setup-reciprocal.csv](tables/gs-setup-reciprocal.csv) | Which of the 256 entries behind the GS's setup reciprocal are just under |
| [gs-depth-reciprocal.csv](tables/gs-depth-reciprocal.csv) | For each of the 256 buckets of depth's 32-bit reciprocal: whether its whole-number slope is the one above the true slope, and its offset |
| [gs_texturing.py](tables/gs_texturing.py) | S / Q, the level of detail and bilinear filtering computed from them: plain Python, none of it the emulator's code |

`python3 docs/hardware/tables/gs_texturing.py --check` draws 114,688 sprites of seven kept
suites and sets each beside what the console drew; all match.
