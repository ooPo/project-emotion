# Hardware

What this project has measured of a PlayStation 2, part by part, for anyone writing homebrew or
an emulator. Each page says how every fact is known, keeps what isn't understood in an "Open"
list, and names the script that repeats each measurement; the console's raw answers are in
[tests/hardware/results](../../tests/hardware/results).

| Page | What |
|---|---|
| [ee-hardware.md](ee-hardware.md) | The EE core, its FPU, interrupts and timing |
| [vu-hardware.md](vu-hardware.md) | The vector units |
| [vif-hardware.md](vif-hardware.md) | The VIFs, the GIF and DMA |
| [gs-hardware.md](gs-hardware.md) | The GS: which pixels are drawn, and with what. Each rule once, as it stands; how they were found is in [history/gs-notebook.md](../history/gs-notebook.md) |
| [ipu-hardware.md](ipu-hardware.md) | The IPU |
| [iop-hardware.md](iop-hardware.md) | The IOP, the SIF, SIO2 and the CDVD |
| [spu2-hardware.md](spu2-hardware.md) | The SPU2 |
| [tables](tables) | Tables read off the console, as data, and a program that computes from them |

## The console

**Everything was measured on one console.** Nothing here has been checked on a second, so a
table or a constant may be this revision's and not every PS2's: where a page says "a PS2
does", read "this one does". The pages say so again where it matters most.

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

## The tables

[tables](tables) holds what the emulator would otherwise keep only as arrays in its source,
written by `scripts/hardware-tables` and held to the source by `scripts/gs-check`:

| File | What |
|---|---|
| [gs-reciprocal-lines.csv](tables/gs-reciprocal-lines.csv) | The 128 lines the GS takes 1/Q from |
| [gs-level-of-detail-steps.csv](tables/gs-level-of-detail-steps.csv) | The level of detail's step for each 1/128 of Q's mantissa, at each L |
| [gs-setup-reciprocal.csv](tables/gs-setup-reciprocal.csv) | Which of the 256 entries behind the GS's setup reciprocal are just under |
| [gs_texturing.py](tables/gs_texturing.py) | S / Q, the level of detail and bilinear filtering computed from them: plain Python, none of it the emulator's code |

`python3 docs/hardware/tables/gs_texturing.py --check` draws 114,688 sprites of seven kept
suites and sets each beside what the console drew; all match.
