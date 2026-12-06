# Experiments

Code tried and taken out again, kept so the measurements behind decisions can be repeated and
built on. None of it is built or run by the emulator or its checks. Each diff applies with `git apply` to the commit named, possibly
with fuzz to later ones. The numbers are in the docs and commits named; this is where the code
behind them lives.

"Bound" means a part was switched off, wrongly, to see the most a correct change there could give.
Profiles kept by `scripts/profile-scenes` are in `build/profile-scenes/history/`, and every
benchmark run is a row of `build/bench/results.csv`.

## Tools for a search (`common/`, `scripts/ask`, `scripts/experiment`)

Written on 2026-12-02 after a day of searches for the multiplier's and the divider's rules,
each of which wrote these again. A search for an arithmetic rule now goes:

1. `scripts/ask <instruction> --random 20000 --output build/experiments/rows.txt` asks the
   console (or `--suite` writes a kept `values-` suite's rows without it, and `--misses` only
   the rows the emulator gets wrong). A row is the input words and the answer, in hexadecimal.
2. A program of a few lines includes `search.h` (rows loaded, a model or a list of models
   scored on every core, the best printed) and, for the divider, `srt.h` (the stepping as
   measured, with the choice of digit passed in), and the emulator's own `common/ps2_float.h`.
3. `scripts/experiment <source.cpp> <arguments>` builds it against the emulator's library when
   either is newer, and runs it. Programs built by hand went stale: one scored a model against
   the arithmetic of the day before.
4. `scripts/accuracy-status --only vu --diff` after a build says what moved in every suite of
   the family, against the committed page.

| File | What it is |
|---|---|
| `common/search.h` | `load` (rows of text), `right` (how many rows a model answers as the console), `rank` (a list of models scored and the best printed) |
| `common/srt.h` | The divider and the square root stepped as measured, the digit's choice a parameter: `quotient`, `root`, the `plain` rule, and `Table` for a learnt table's file |
| `common/check.cpp` | Checks the two against what's recorded: the kept table gives 143,730 of 144,000 quotients and 127,424 of 128,000 roots through `srt.h`, and the emulator's `divide` and `square_root` the same word in every row |

## 2026-12-02 (docs/hardware/gs-hardware.md, "Gouraud colour")

| File | What it is | What it showed |
|---|---|---|
| `2026-12-02/gouraud/misses.py` | Classes the measured Gouraud rule's misses in a suite: which way off, the gradients' signs, the place in the block, mirrored or not, how near the rule's value was to a whole number | Every miss of the two worst ramp suites on a triangle whose leftmost vertex is its lowest, with the console one below the smallest vertex |
| `2026-12-02/gouraud/clamp.py` | Scores each Gouraud suite with the rule's value held to the vertices' range and held to a byte alone | Outside the vertices' range in 885 pixels, and the console has the unheld value in every one |
| `2026-12-02/gouraud/anchor.py` | Scores the rule with the anchor's two products cut to some number of bits in several ways (`--y` for roundings of the product down, `--pick` for the rule as it was beside the two that did best) | Across, toward zero at 10 bits: 1,216 misses to 597. Down, away from zero from an even row and toward zero from an odd one: 26, which the plain form of it, to the nearest anchor row and toward zero, makes none (`scripts/gs-interpolation` has that) |
| `2026-12-02/gouraud/yproduct.py` | For each triangle, channel and pair of rows, the range the product down must lie in for the console's values; `--tight` lists the pairs that pin it, `--buckets` tallies which roundings each kind of pair allows | The rounding goes by whether the leftmost vertex's row of pixels is even or odd |
| `2026-12-02/gouraud/lines.py` | The line colour rule's misses in `gouraud-lines`, with the lines made again from the suite's seed; `tz` cuts the anchor's product | 46 misses whole, 44 cut; most of the rest on one line that crosses rows, off by up to 0.14 |
| `2026-12-02/gouraud/cells.py` | For any gs-probe suite, the cells the emulator draws differently from the console, each with its label where the suite has a list of them, and a few of its pixels | All 16 cells `game-primitives` differs in are AA1's: its 190 pixels are the fringe's coverage, a step off, and nothing else of what games draw with |

## 2026-12-03 (the console reached through ps2mcp, not ps2link)

| File | What it is | What it showed |
|---|---|---|
| `2026-12-03/ps2mcp/vu_start_timing.c` | A program for the console that times VU1 from its start to seeing it stop, as `tests/hardware/vu_probe.c` does, 16 times back to back, after rewriting VU1's memory, after a `host:` write, and after 17 ms | Under ps2mcp: 44 cycles every time but the first after a `printf`, which is 30 to 36 more, one instruction cache miss; a `host:` write and a vertical blank add nothing. The very first start is never seen busy: the program ends before the cold loop's first poll. Under ps2link the same, number for number. And `vu_probe` itself, run again under ps2link, counts what it counts under ps2mcp: the 50 to 100 cycles more than `vu-hazards`' record are the probe's, whose loop grew on 2026-11-21 and 11-25 after that record was made on 11-10, and not the loader's |

## 2026-12-03 (docs/hardware/gs-hardware.md, "Lines")

| File | What it is | What it showed |
|---|---|---|
| `2026-12-03/prims.py` | The primitives a gs-probe suite sends inside one cell, vertices in pixels and sixteenths | Which line a differing pixel belongs to |
| `2026-12-02/gouraud/lines.py ... drawn` | The line colour rule with its blocks started from the pixel whose diamond the line starts in | 0 misses of 21,924 (44 from the first pixel reached) |
| `2026-12-03/line-ends/edges.py` | Every line of the lines suites with an end exactly on a pixel's diamond's edge, where on it, the line's direction and whether the console drew the pixel | The edges outside are the far two across the line's longer axis: lower for lines longer across, right-hand for lines longer down |

## 2026-12-03 (docs/hardware/gs-hardware.md, "S, T and Q")

| File | What it is | What it showed |
|---|---|---|
| `2026-12-03/sprite-q/row.py` | `game-primitives-2`'s one differing sprite by the documented rule, row by row, at the exponent its second vertex's values give and at the one its first vertex's Q gives | V lands on texel 30 exactly at the first and on 29, the console's, at the second; the suite `sprite-first-q` then asked the console outright |

## 2026-12-03 (docs/hardware/gs-hardware.md, "Depth")

| File | What it is | What it showed |
|---|---|---|
| `2026-12-03/depth-reciprocal/zoff.py` | The ramps of a kept depth suite whose step is off `experiments/models/depth-products.py`'s rule, with the step the console's pixels want | One ramp each in `z-step-ramps` and `z-step-ramps-2`, a step one off in its last place |
| `2026-12-03/depth-reciprocal/points.py` | Every area whose 32-bit reciprocal is known to be the one under or the one over 1/d: the table's 256, 119 from the 2026-11-28 ramps (`build/gs-ask`), the suites' three | No threshold on the fraction fits (358 of 378 at best); the same fraction goes both ways |
| `2026-12-03/depth-reciprocal/newton.py`, `short-entry.py`, `newton-search.py`, `series-search.py`, `correct-search.py` | Ways of working the 32-bit reciprocal out from the setup table's entry, scored on the areas known then: Newton's steps exact and with every cut, a short entry refined once, a series, two corrections | None beats 115 of 122; Newton's steps can't keep the entry's error at the centre, as the console does |
| `2026-12-03/depth-reciprocal/areas.py`, `near.py`, `local.py`, `scan-all.py` | Ask the console which side an area's reciprocal is on, six ramps an area, six areas a second: any areas, those within a bucket, an area at three scales, every measurable area near one, and 144 in each of the 256 buckets. Answers in `build/gs-ask/depth-areas.pkl` | 46,000 areas; an area and its double agree; the centres are the setup table's entries |
| `2026-12-03/depth-reciprocal/ramp.py`, `buckets.py`, `slopes.py`, `curves.py` | The turning point's drift across a bucket: against smooth functions of the area, as a line a bucket, against whole-number slopes, and with the square's and cube's coefficients free | The slope is a whole number of last places a bucket; the curve is exact to the cube |
| `2026-12-03/depth-reciprocal/table.py`, `model.py`, `suites.py` | Each bucket's whole number and offset read from its areas (`docs/hardware/tables/gs-depth-reciprocal.csv`), the rule in whole numbers as the emulator has it, and the kept suites' own triangles against it | 97% of areas, rounding 89%; `depth-ramps` and `z-step-ramps-2` exact |
| `2026-12-04/vif-joint/model.py` | One event model of the DMA, a VIF's FIFO and the VIF, scored at once on everything a PS2 had said of their timing: the `vif-timing` suites' loads, the starved and fed look-aheads of `2026-12-02/vif-fill/pace.py` and `vpu-stat`'s end times | A word a cycle fits none of the three with the others: 79 and 546 loads wrong of 4,398 on VIF0 and VIF1, 43 look-aheads of 1,383, the ends 631 cycles out |
| `2026-12-04/vif-joint/lands.py`, `lands2.py` | The windows B's vectors land in, in `vif-timing-3` and `-2`, with no model | Bursts are 8 quadwords from the transfer's start; VIF0 waits about 28 cycles at a burst's end, VIF1 about 17 and not the same twice |
| `2026-12-04/vif-joint/trace.py` | A sampler in the VU that loads one cell on every cycle while a stream of UNPACKs writes counts to it | On a PS2 nothing lands while it runs: a VIF's write waits for a cycle the VU's program isn't loading or storing in |
| `2026-12-04/vif-joint/scan.py` | The same streams with one group of loads at a chosen cycle, a cycle a run; loads every 2, 3, 4 and 6 cycles; each code and form of UNPACK; every vector of a long UNPACK; later bursts | Two cycles a vector whatever its words, two for the code; VIF0's bursts 48 cycles apart and VIF1's 40. Kept as the suite `vif-timing-4` |
| `2026-12-04/vif-joint/model2.py`, `search.py` | `model.py` with those rules, and a search of its numbers a VIF at a time | 55 and 144 loads wrong, 18 look-aheads; without the wait for the VU's loads, 333 and 499 |
| `2026-12-04/vif-joint/timing4.py` | `vif-timing-4`'s answers as counts by cycle, the console's and with `--emulator` the emulator's beside them | 3,244 of the 3,644 loads as the console's; the rest are the second burst a cycle or two off and VIF1's runs differing |

## 2026-12-02 (docs/hardware/vif-hardware.md, "Filling")

| File | What it is | What it showed |
|---|---|---|
| `2026-12-02/vif-fill/edge.py` | UNPACKs with CL 1 of WL 2 in seven formats behind 0 to 15 NOPs, every element numbered, each filled vector printed as where its fields came from; `--emulator`, `--all`, `--offline` | A look-ahead at a quadword the FIFO hasn't got fills from the last data read: z and 0 behind a V3-32, z and w behind a V4-32 |
| `2026-12-02/vif-fill/pace.py` | The same with WL 2 to 6, one line a test: S or . for each quadword whose start a look-ahead met, starved or fed; `--emulator`, `--offline` | V4-32 with one fill a vector starves at every eighth quadword; with two, once or twice; slower, never: the DMA's bursts of 8 seen from the VIF |
| `2026-12-02/vif-fill/starve.py` | Which of those look-aheads starved, and a search for costs per code word, data word and vector that part them from the fed, from `edge.py --all > build/vif-fill/all.txt` | 7 of 15 starve at the first burst's end; 163 cost sets part them, all with a code word dearer than a data word |

## 2026-12-02 (docs/hardware/ipu-hardware.md, "A block whose coefficients run past the 64th")

| File | What it is | What it showed |
|---|---|---|
| `2026-12-02/ipu-past/past.py` | BDECs of a non-intra macroblock with coefficients at chosen places up to 257 past a block's start, under several block patterns, on the console or with `--emulator` | Places 64 to 127 are dropped and 128 on are the next block's; later blocks move one place on; two such in a macroblock leave the IPU busy for good |

## 2026-12-02 (docs/hardware/ipu-hardware.md, "Channel 4 in chain mode")

| File | What it is | What it showed |
|---|---|---|
| `2026-12-02/ipu-chain/words.py` | The words FDEC reads in each case of `chain-interludes`, on the console and here, as runs of mark and quadword | The one case that differed: a CNT of 24 started again as a REF sends the CNT's data again on a console |
| `2026-12-02/ipu-chain/call.c`, `call.py` | Channel 4's registers a while after a chain whose first tag, or the tag after a CNT, is a CALL, a RET or an END | The channel stops at a CALL or RET with the tag read, MADR after it, TADR at it, the interrupt flagged and nothing sent |
| `2026-12-02/ipu-chain/stale.c`, `stale.py` | IPU_CMD and IPU_TOP after *n* numbered words are read and the stream emptied by a reset, a BCLR or both, with 2, 4 and 12 quadwords fed | Both show word 2⌊(n−1)/2⌋+4, held at the data's last 64 bits: the stream is taken 64 bits at a time, two ahead |
| `2026-12-02/ipu-chain/restart.py` | A chain run to its END and started again with QWC 0 and TAG written as each kind of tag, on the console or with `--emulator` | The tag at TADR is read whatever TAG says: the END's data comes a second time in all five |

## 2026-12-02 (docs/hardware/vif-hardware.md, "The GIF")

| File | What it is | What it showed |
|---|---|---|
| `2026-12-02/gif-cnt/gif_cnt.c`, `run.py` | A probe of GIF_CNT after packets of NOP registers by DMA to PATH3: the same again and again, after a wait, after resets alone, without resets, longer, and left open; `run.py` builds it and runs it on the console or with `--emulator` in the reference | Bits 20 to 29 count the quadwords taken from PATH3 since power on, one ahead while a packet is open; resets, pauses and waits don't touch them |

## 2026-12-02 (docs/hardware/pcsx2-compared.md)

| File | Applies to | What it is | What it showed |
|---|---|---|---|
| `pcsx2/run_suites.py`, `pcsx2/results/` | No commit: PCSX2 2.8.2 in `build/yardstick`, as for the yardstick | Runs a probe family's suites (`gs`, `vu`, `ipu`) in a second emulator: the console's own probe ELF started with `-elf` on `Xvfb :99`, its host filesystem serving the commands, and the probe script's comparison setting its answer beside the console's. `results/` keeps each run's raw scores, a line a suite, as data for finding where to look | docs/hardware/pcsx2-compared.md: where this emulator was behind the console (AA1's fringe, EATANxy's last bits), where the console's answer is reached by both, and which of this project's rules have no second implementation behind them. The IPU's suites can't be compared this way yet |

## 2026-12-01 (docs/overlap.md, "Gran Turismo 4")

| File | Applies to | What it is | What it showed |
|---|---|---|---|
| `no-vu1-bound.diff` | 7719dc6, with `no-draws-bound.diff` | `PS2EMU_NO_PATH1` drops what VU1 kicks before the GIF reads it; `PS2EMU_NO_VU1` leaves VU1's programs unrun, VIF1 going on as it does | docs/speed.md, "The graphics side's work switched off": with drawing off, Shadow of the Colossus 95.5% to 103.5% and 135.1%, Gran Turismo 4 85.8% to 93.7% and 123.6%, the EE then the longest stage. VU1's programs are 0.44 host seconds a guest second in both, against PCSX2's 0.41 and 0.13 |
| `no-draws-bound.diff` | 87ab984 | `PS2EMU_NO_DRAWS=1` drops every primitive as the GS hands it to the GPU's drawing; `2` drops uploads and CLUT loads as well | docs/speed.md, "A renderer that costs nothing": Shadow of the Colossus 84.3% to 92.3% and 95.5%, Gran Turismo 4 76.4% to 81.2% and 85.8%, the graphics side then the longest stage in both. No renderer could give more |
| `yardstick/` | No commit: PCSX2 2.8.2's AppImage, unpacked in `build/yardstick` | `run.sh` runs a disc in PCSX2 uncapped on a virtual display (`Xvfb :99`) with settings given as `Section/Key=value`, from a saved state if `STATE` is set, and keeps pictures of its speed overlay and its threads' CPU; `key.py` presses a key there through XTest; `walk.sh` and `step.sh` press and take pictures, to walk a game's menus | docs/speed.md, "The yardstick": Shadow of the Colossus 213% and Gran Turismo 4 512% with its Vulkan renderer, 66% and 177% with its software one; our CPUs' side does 2.7 and 5.7 times its work. The BIOS, the discs, its memory card and its saved state stay in `build/` |
| `drawing-probes.diff` | fb42c00 | The drawing thread's wall time by kind of job, its waits for the GPU and its submits (`DRAWPROBE` lines at exit); what cuts each batch, by line; Gran Turismo 4's CLUT loads by path, the pages they read and which targets draw on those pages; and pages the GPU drew long ago read back for a CLUT load (`PS2EMU_CLUT_SETTLE=<batches>`) | speed.md, "The stages again": the GPU three quarters busy, GT4's 1.15 million CLUT loads a run on the GPU because it draws on the palettes' pages |
| `gt4-stops-probe-and-near.diff` | 0064f5e | A log of each stop of VIF1, its restart, and what the EE does on the graphics side (`PS2EMU_STOPS`, read by a script like the table's in overlap.md); and `Clock::set_near`, the EE held close behind a VIF1 that says an interrupt is coming, so the interrupt can be stamped a short way on (`PS2EMU_NEAR=<cycles>`) | GT4 stalls 81 times a field for a lookahead each, 27.7% of guest time. The diff also has the stall shortened three ways (`PS2EMU_NEAR`, `PS2EMU_GRAPHICS_LATENCY=<cycles>`): the same frame every time, and the run no faster or slower. A sender's times must not run backwards, which is what stopped the race at first |

## 2026-11-30 (docs/realtime-mode.md, "VU1's flags only where a test reads them")

| File | Applies to | What it is | What it showed |
|---|---|---|---|
| `vu-flags-bound.diff` | 5ae70af | No flags at all from a VU program's compiled arithmetic (`PS2EMU_NO_VU_FLAGS`), and a first cut of making them only where read (`PS2EMU_LAZY_VU_FLAGS`, with a mistake in it: other instructions taken as writers) | SotC's graphics side 1.07 to 0.86 with none, frames within 0.002; GT4's 0.81 to 0.71, drawn wrongly. Built properly as the `flags` licence |
| `crude-overlap-ported.diff` | 7b5cf25 | `2026-11-28/crude-overlap.diff` carried to this tree, without its hand-made skips of SotC's wait and idle thread, which are licences now (`PS2EMU_OVERLAP=1`, and `PS2EMU_AHEAD=<cycles>`) | SotC 1.22 to 1.17 with every frame right; 1.06 with the graphics side let ahead, the frames' count wrong. overlap.md, "Bounded again" |
| `overlap-ahead.diff` | 6542f91 | The overlap's second stage: the graphics side ahead of the EE through the events it holds, the GS held by the graphics side alone (`ahead` to `--licences`); and two exact changes tried with it, the display's registers written as messages and an idle domain crossing to its next event in one step | SotC 1.19 to 1.16, the same frame; Katamari 0.48 to 0.54. The exact two change nothing in any scene. overlap.md, "Stage 2" |
| `ee-unwatched-stores.diff` | 06c9a90 | Bound: the EE JIT's stores to a page that holds compiled code go straight in, unseen by the watch (`PS2EMU_UNWATCHED_STORES`) | GT4's 7.4 million slow SQs and SDs a run are the kernel's register saves at 0x80001000, beside its code. EE's stage 0.836 to 0.816, about the noise: not built |

## 2026-11-28 (docs/realtime-mode.md, "Bounds taken")

`back-to-the-ee-probe.diff` (on 7497c52): counts, printed as `probe:` lines when a run ends, of
what the EE reads, starts and is told across domains: each DMAC register read, each channel's
starts and ends, INTC's raises by line, remote reads and writes by address, the GS's interrupt by
its flags, VIF1's interrupt. The two heavy scenes, realtime, 20 guest seconds: the tables in
realtime-mode.md.

`transfer-times-probe.diff` (on 946acdf): the EE's time at each start and end of DMA channels 1
and 2, and at each of VIF1's and the GS's interrupts, as `probe:` lines.
`experiments/models/transfer_lengths.py <run.log>` reads them: each frame's transfer against
the frame before's. The figures are in realtime-mode.md, "A time guessed from the frame before".

`graphics-loop-probe.diff` (on 09a0f2c): VIF1's codes by kind, why its pump stops each time it
does, VU1's run events by how they ended, XGKICKs and the GIF's pump, as `probe:` lines. The
counts for each VU1 program are in granularity.md, C7, "Stage 4, counted".

`code-shapes-probe.diff` (on 531eaa4): the VIF codes VIF1 runs up to each MSCAL, MSCALF or
MSCNT, hashed without their data, and how often each such shape comes: granularity.md, B6.

`sotc-shapes-by-hand.diff` (on 1820125, `PS2EMU_SHAPES=1`, realtime): SotC's commonest family
of shapes, a vertex list's four or five UNPACKs before an MSCNT, recognised by its code words
and unpacked straight from the FIFO in one call. Takes 6.36 million of 8.54 million programs'
codes; the frames are the same to the bit; 59.8% to 62.2% of real speed (two rounds each, one
build), the graphics side's 24.4 seconds to 22.1. Not built generally: granularity.md, B6.

`guessed-end-switch.diff` (on 28622a4; holds the transfer-times probe, with vblanks, and a
count of DMAC reads): with `PS2EMU_GUESS=0`, channel 1's CHCR reads as if each transfer took
as long as the one before. SotC, realtime: realtime-mode.md, "The guess tried on the game".
A number in the variable is cycles taken off the length seen, for runs with a long lookahead,
which turned out not to stand in for overlap.

`finish-by-rule-switch.diff` (on dd96d66; the guessed-end switch and its probes, and more):
with `PS2EMU_GUESS_FINISH=1` the GS's interrupt is raised on the EE's side as long after the
list's start as the GS's own last came, the EE keeps CSR's FINISH bit itself, and the GS's own
FINISH is taken as soon as it's told. overlap.md, "Steps 1 and 2".

`crude-overlap.diff` (on d374ee0; `PS2EMU_OVERLAP=<file of list lengths, or any text>`,
realtime): overlap.md's design done crudely, to bound it before building it. VIF1's queue made
half a million quadwords, with what's taken counted and not sent back; channel 1's end held to
a guess; FINISH raised by the EE and kept from the GS, CSR answered without it; the graphics
side quiet towards the EE from the second list on. Holds the hand-made skip of SotC's wait
(`2026-11-24`) and marks of host and guest time at each side's events. The game runs as it
should and no faster: overlap.md, "Step 3, bounded". Since then it also holds
`PS2EMU_IDLE=1`, SotC's idle thread not run but for one turn after each interrupt, by the
address of its first system call, and `PS2EMU_AHEAD=<cycles>`, the graphics side and the GS let
that far past the EE from a list's start: overlap.md, "The idle skipped, and the graphics side
let ahead".

`draw-setup-on-gs-thread.diff` (on 3459492; it also has the drawing threads' clock read
cheaply, which was kept): each draw made ready for the GPU by the GS's thread as it submits,
not by the drawing thread. Exact. Drawing's stage falls from 1.30 to 0.78 in SotC and 1.17 to
0.84 in GT4, and the GS's rises from 0.46 to 1.49 and 0.72 to 1.37; the runs are a quarter
slower. speed.md, "The thread that draws".

`gt4-whole-list-quiet.diff` (on dc28a4e, `PS2EMU_WHOLE_LIST=1`, realtime): the queues to VIF1
and PATH3 made long and nothing sent back about what's taken; channel 1's data walked for VIF
codes with the interrupt bit as it's sent; and the graphics side taken to be quiet towards the
EE while VIF1 has raised every interrupt it's been sent a code for. GT4 runs as it should and
no faster: speed.md, "What still holds Gran Turismo 4's EE".

## 2026-11-27 (docs/jit-ir.md, traces)

`vu-mac-deferred.diff` (on 9cec914): VU arithmetic's MAC kept as two narrowed vectors, the sticky
flags ORed in vector form, the scalar MAC made only where the status is written. Exact; realtime
GT4 59.1%/59.9% before, 58.9%/59.2% after; SotC 57.8%/57.1%, 57.2%/57.2%. No gain.

`vu-vf-held.diff` (on 9cec914, `TMP_NOVF`, `TMP_NOKEEP`): VF and ACC values remembered between
instructions (every store still made), and what's held kept across groups whose fallbacks can't
write the registers. Exact. Realtime GT4/SotC: neither 59.6%/57.5%; VF remembered alone
59.4%/57.2%; constants kept across groups alone 58.8%/54.3%, register pressure.

`ir-fallback-keeps-registers.diff` (on b72bc39): on x64, a group's end no longer counts as a call
in liveness; what lives past a group stays in its register (not evicted inside the group), and
the fallback keeps those registers in free slots round its call. Exact (tests, check-system,
frames, VU captures). Alone, speeds as before. With `vu-vf-held.diff` on top, constants kept
across groups no longer cost SotC 5% (54.3% became 57.4%–57.8%), but no variant gained: realtime
GT4 59.1%–60.2%, SotC 57.2%–57.8% for all four. ARM64 not done. Committed later as a fix, in both
back ends, with registers freed before each group (see git log).

`t1-traces.diff` (applies reversed from 5d3f1ea, i.e. it is db98f2f's source change): the EE JIT's
traces through fixed targets, with the `Rebase` IR operation. Exact, no gain; taken out.

`t2-traces.diff` (on db98f2f): traces through conditional branches too, guessed static, with the
switches that measured it (`TMP_TRACE=<blocks>`, `TMP_NOCOND`, `TMP_NOFLIP`, `TMP_FRESH`,
`TMP_NOCHECK`, the last inexact). 2% to 5% slower; the table is in jit-ir.md, "T2, measured and
not taken".

## 2026-11-26 (after the VU1 stages)

`vu1-memo-probe.diff` (cdb909d; run with `PS2EMU_JIT=ee,vu0`): each VU1 program's run keyed on the
memory, VF and VI it read, and ACC, Q, I and P as it started, against the last 64K. SotC 6.7%
repeat on memory alone, 6.5% with VF/VI, 0.3% with all; GT4 56.7%, 5.2%, 2.1%; FFX's film 0;
Katamari 35%. Remembering programs closed (granularity.md, B4).

`graphics-lag-switch.diff` (ed3d66d, `PROBE_GFX_LAG=<cycles>`): the graphics domain's messages to
the EE that many cycles late, and the channels into it that much longer. SotC 44.0% at none,
44.1% at 65,536, 55.5% at 262,144 with 47.8 pictures a second rather than 59.9, 72.8% at 1,048,576
with 18.7; GT4 46.6%, 64.7% (57.2 pictures), 164% (16.3), 347% (4.2). The games wait each frame
for what the graphics side signals, so a lag on its signals slows them in guest time.

`vu1-instant-switch.diff` (e66e65b, `PROBE_VU1_INSTANT`): VU1's programs taking no guest time, a
bound for realtime-mode.md's licence 1. SotC 44.6% to 29.8% of real speed, GT4 unchanged; with
lookaheads of 65,536 and 262,144 too, the table in realtime-mode.md, "Bounds taken".

`data-movement-switches.diff` (bcf4460): `PROBE_VIF_BURST`, `PROBE_CATCHUP_BURST` (VU1 caught up
once a VIF1 burst), `PROBE_KICK_BURST`, `PROBE_GIF_BURST`. SotC's graphics work on one thread:
36.45 s; VIF1 bursts of 512 words 35.98; catch-up once a burst 35.75; PATH1 64 quadwords an event
35.97; the GIF 128 an event 36.34; all four 34.17 (6.3%), speed 24.5% to 25.3%. Frames change.

`inline-now-and-catch-up.diff` (bcf4460): `Scheduler::now()` inline, and `VuCore::catch_up`'s
test for nothing to do inline, as VIF1 asks for each word. SotC's graphics work on one thread
36.43 and 36.86 s with it, 36.64 and 36.70 s without: no difference, taken out.

## 2026-11-27 (docs/hardware/ipu-hardware.md, the inverse DCT)

`ipu-dump.diff` (the commit that put the IPU's transform in): `PS2EMU_IPU_DUMP=<file>` writes
each decoded block's coefficients and samples, for `experiments/models/ipu-blocks.py`, which sets
the older BDEC suites' samples beside the coefficients that made them. The `idct-` suites need
none of it: they know their own blocks (`ipu-idct-data.py`).

## 2026-11-26 (docs/vu-programs.md, stages 3 and 4)

Switches for VU1's flag work (`PROBE_NO_UNDERFLOW`, `PROBE_NO_STATUS`, `PROBE_NO_MAC`,
`PROBE_NO_FLAGS`, `PROBE_NO_HISTORY` in vu_ir.h and vu_jit.cpp at ad5179f, not kept), SotC's
graphics work on one thread: 39.3 s; 38.9 without underflow lanes; 36.9 without the status too;
35.1 without MAC; 33.5 without any flag store. Without the history SotC went another way (398 s
of host time), so its number isn't comparable. `vu-status-carried-whole.diff`: pending sticky bits
carried between blocks in the frame, the status made only where code leaves: 39.8 s against 38.2.

## 2026-11-26 (docs/vu-programs.md, stage 1)

Regions with a switch, `PROBE_NO_REGIONS` (two lines, not kept): compiled one per start a burst
asked for, GT4's 20 s made 15.2 MB of VU1 code for 267 regions of 4,607 blocks, against 0.95 MB
for 275 blocks; on one thread GT4 77.7 s without against 81.2 s with, SotC 84.4 s against 86.2 s.
With each block of a region an entry into it, both 83.3 s / 83.4 s (SotC) and 77.9 s (GT4).

## 2026-11-25 (docs/history/realtime.md)

| File | Applies to | What it is | What it showed |
|---|---|---|---|
| `vu-latest-block.diff` | a3013d1 | A flat cache of the last block found at each VU1 address, before `block_at()`'s hash map | Lookup 7.9% → 4.8% of SotC's graphics thread, speed +2%, within noise: taken out |
| `message-probe.diff` | a3013d1 | Counts of messages and envelopes by route, stream and handler (`PROBE` lines on exit) | SotC, 20 guest s: 177M VIF1 quadwords EE→graphics in 13.1M envelopes, 281M GS writes graphics→GS in 23.2M |
| `message-fastpath.diff` | a3013d1 | No route check for an item joining an open envelope; no modulo in channel slots | No change in SotC or GT4: taken out |
| `segment-probe.diff` | c1c295c | Steps and segments per domain, how many under 64 EE cycles, host time a segment | Graphics side cut into 14M (SotC) and 21.7M (GT4) segments, 79% and 87% under 64 cycles |
| `drawing-probe-and-setup.diff` | 4eab738 | Primitive setup on three helper threads, and timing of the drawing thread's jobs by kind | Setup moved off, drawing work unchanged; the timing found the waits: GT4's CLUT loads 23.8 s, SotC's display 13.4 s |
| `async-display.diff` | 92bffab | The display read back without waiting, first version | Took a copy for nearly every line (314,000); fixed and committed as a2d09c8 |
| `vu-lazy-flags.diff` | aa52e25 (applies to 15ce552 too) | VU1's MAC and status kept as vector masks, written only where something can see them | 0.6%, then 1.1% with linking: the cost is each instruction's own flags, which the sticky bits need |
| `pollfix.diff` | 58bcb4b | GT4's run-to-run variation: limiting how far a poll-skip pass may run | No difference; the cause was elsewhere (668865f) |
| `probes-clock.diff` | 58bcb4b | Rolling hashes of what each domain is handed (`PS2EMU_DET_LOG`, `PS2EMU_DET_WIN_*`) | Found where GT4's runs first differed; the hunt is in docs/discoveries.md |

Bounds taken by switches that aren't kept as diffs, as they're a line or two each, on SotC with
`scripts/benchmark --only sotc --layout one`, graphics work for 20 guest seconds:

| Switched off | Commit | Graphics work | Normal |
|---|---|---|---|
| VU1's flags | aa52e25 | 39.6 s | 44.9 s |
| VU1's check for Q and P landing, each pair | aa52e25 | 42.4 s | 44.9 s |
| Both | aa52e25 | 38.3 s | 44.9 s |
| VU1's flags | 15ce552 | 35.0 s | 41.5 s |
| The check for Q and P | 15ce552 | 38.9 s | 41.5 s |
| Flags' history at blocks' ends (frame changed: they're read) | 15ce552 + lazy flags | 41.5 s | 41.0 s |
| VU1 caught up to VIF1 once a burst, not each word | 7286b1f | 40.1 s | 41.5 s |
| VU1 never caught up | 7286b1f | 40.7 s | 41.5 s |
| Never caught up, bursts not stopped at VIF1's events | 7286b1f | 39.5 s | 41.5 s |

`vu1-bookkeeping-switches.diff` (applies to 9685e7c) has the switches for this bound, by
environment variable, on SotC's graphics work for 20 guest seconds:

| Switched off | Graphics work | Frame |
|---|---|---|
| Nothing | 39.43 s | the same |
| `PROBE_NO_FLAGS`: MAC, status and their history | 36.02 s | changed |
| `PROBE_NO_SETTLE`: each pair's check for Q and P landing | 37.62 s | changed |
| `PROBE_NO_HAZARD`: stall checks and ready cycles | 39.16 s | changed |
| `PROBE_DEFER_CYCLE`: the cycle stored only where read (exact) | 39.40 s | the same |
| All four | 34.01 s | changed |
| `PROBE_NO_CONVERT`: operands taken as in host form already | 37.63 s | |
| `PROBE_NO_UNDERFLOW`: no test for underflow | 38.10 s | |

The same run's recording (build/profiles/2026-11-25-ed6e181) puts VU1's compiled blocks at 40.1% of
the graphics thread, going in and out of them 7.7%, and XGKICK's sending 6.9%; the six commonest
blocks are two thirds of the compiled time, 0x1248 alone 9.6% of the thread.

`vif-burst-switch.diff` (9685e7c): VIF1's words a pump event, `PROBE_VIF_BURST`, 32 as it is:
SotC's graphics work 38.47 s at 512 and 38.58 s at 4,096, against 39.43 s; frames changed. The
recording's graphics thread (ed6e181): VU1 compiled 40.1%, VU1 in and out 8.4%, VIF's unpacking
10.3%, VIF a word and an event at a time 11.1%, XGKICK's sending 6.9%, messages 6.2%, the
scheduler 6.0%, the clock's steps 3.7%, VU1's DIV in C++ 2.3%.

`vu1-vif1-overlap-probe.diff` (9685e7c): VU1's programs and VIF1's waits for them, one thread,
20 guest seconds (SotC's total program cycles overflowed: its first program began before the
count did):

| | SotC | GT4 |
|---|---|---|
| VU1 programs | 8,519,596 | 1,106,820 |
| under 100 / 300 / 1,000 / 3,000 / 10,000 cycles, and over | 0.70M / 5.14M / 2.15M / 0.43M / 81k / 14k | 38k / 72k / 270k / 692k / 29k / 5.6k |
| VIF1's waits for VU1 | 8,220,886, 372 cycles each | 1,043,910, 1,525 cycles each |
| Cycles waited | 3.06 billion of 5.9 | 1.59 billion of 5.9 |
| VIF1's words with VU1 running / idle | 167M / 271M | 37M / 11M |

Lookahead, threaded (`--lookahead`), speed: SotC 38.6%, 39.1%, 39.5% and GT4 41.6%, 43.4%, 56.9%
(fewer pictures) at 16,384, 32,768 and 65,536, against 8,192's 38.1% and 43.6%, frames changing;
FFX film 94.1% and 94.6%, ruins 83.0% and 82.3% at 16,384 and 32,768, frames the same, the EE's
held time unchanged.

## 2026-11-24 (docs/jit-ir.md, stages 3 to 5)

| File | What it is |
|---|---|
| `epoch-with-probe.diff` | Links kept across translation contexts, with counting; committed without the probe as 2880eaf |
| `find-probe.diff` | Counts of `find_block()` lookups and misses |
| `cop2-moves.patch` | COP2's moves compiled; committed in 614c3be |
| `gif-image-messages.patch` | IMAGE quadwords to the GS as one call rather than two HWREG writes |
| `gswait-probe.patch`, `gsw-probe.patch`, `self-probe.patch`, `probes.patch` | Probes of the GS's drawing and the GIF's writes |
| `sched-probe.patch` | Scheduler event counts |
| `slow-probe.patch` | The EE JIT's slow memory accesses, by address |
| `sotc-call-poll-experiment.patch` | SotC's DMA wait skipped by hand, through a call |
| `stage0-probe.patch` | Block-to-block transitions, before the IR |

COP0's moves compiled, under 1% in SotC then, are in `stage5-cop0/cop0.patch`. The pass that keeps
the state's registers in values across blocks (Sonic +5%, others flat), held for traces, is in
`stage3-pass/` with the patch that wires it in.

## Older

| File | What it is |
|---|---|
| `logo-debug.patch` | 2026-11-17: the EE interpreter's waits, by mask (`PS2EMU_WAITS`) |

## Patches (docs/history/milestones.md, M9; docs/history/decoupling.md)

`patches/timer-wait-skip.patch` and `patches/repeating-pass-skip.patch`: the cheap wins of
2026-11-13, exact and no faster. `patches/vif-expectations.patch`: built, exact, no faster.

## The EE's cost model (docs/layers.md)

`ee-cost-model/`: the cost model of c53cecd that `ee_timing.h` replaced, as its header and the
patch that wired it in, with `check.py` and `eetiming.py`, which compared its counts with the
console's `ee-timing` answers. Both take the folder of a run's counts as their first argument.

## Models

`models/` has the searches that fitted the hardware's rules to the console's kept answers
(`tests/hardware/results`). They're one-off scripts, run from the repository's root, and most
load a probe script (`scripts/gs-probe`, `vu-probe`, `ipu-probe`, `gs-interpolation`, `gs-depth`)
as a module and replay its suites with `PS2EMU_BUILD=dev`; they may need small fixes as the
probes change. What they found is in the hardware documents and docs/discoveries.md. Some keep
what they gathered as pickles in `build/` (`aa.pkl`, `aa2.pkl`, `aa-rows.pkl`, `efu.pkl`,
`ipu-pairs.pkl`, `zfit.pkl`), which the script of the same name, or `aa-data.py` and `aa-tri.py`,
makes again.

| Scripts | What they search |
|---|---|
| `zshort.py`, `zfit*.py`, `zround.py`, `zblr*.py`, `zmap.py`, `depth-variants.py` | Depth's reciprocal (`z-reciprocal-sweep`, `z-bottom-left-ramps`); `zsweep.txt` is the sweep `zfit.py` reads |
| `lod-*.py`, `q-*.py`, `filter-lod.py` | Level of detail: `lod-analysis.py` is the shared loader, `q-parity.py` found the 2x2 blocks, `lod-final.py` scores sample points |
| `aa-*.py`, `aa2*.py`, `cube-diff.py` | AA1's coverage, fringe and lines, and the cube frame |
| `efu.py` | Each EFU instruction's differences, in units in the last place |
| `gs-diff.py`, `gs-cell.py`, `aa1-blend.py` | Where a gs-probe suite differs from the console's answers, by cell and one cell close up; and what AA1 without ABE writes inside a triangle, which is ALPHA's formula with the coverage as alpha (2026-11-28) |
| `sprite-st-floats.py`, `st_ramps.py`, `q_ramps.py`, `q-division.py`, `stq_grid.py`, `q-table.py`, `stq_model.py` | S, T and Q, 2026-11-28: sprites with any float S (values cut to 15 bits), triangle ramps of S and of Q alone, a frame of 16,384 sprites each with its own S and Q, the 128 entries of the table behind 1/Q read one by one, and the model the renderers took from them |
| `q-slopes.py`, `q-lines.py`, `q-gradient.py`, `stq-negative.py`, `far-coordinates.py`, `zero-q.py` | The rest of S / Q, 2026-11-28: the table's lines read to a unit with S 16 times Q and then over a texture 1,024 texels wide; the bits of Q the division takes, from the kept ramps; negative S and Q; coordinates past 2,048 texels; a Q of zero |
| `wide-rows.py`, `wide-wrap.py`, `small-wrap.py`, `mip-wrap.py` | Bilinear filtering's second texel on textures and levels under 8 texels across, 2026-11-28: why the wide texture came back at half red, which row was read, every size from 1 to 16 with REPEAT and CLAMP, and the edges of levels 1 to 3 |
| `trilinear-order.py` | The same question of filtering between mip levels, 2026-11-28: seven levels of random colours, each row of sprites with a filter and a fixed level of detail of its own; the emulator matched all 16,384, so nothing changed |
| `aa_ends.py`, `aa-coverage.py` | AA1 lines' coverage, 2026-11-28, open: frames of 512 flat lines whose alpha is their coverage, at any slope and exactly level, and candidate rules for coverage from the distance across the line. None fits to the last step |
| `bilinear-order.py` | Bilinear filtering with four texels that all differ, 2026-11-28: a texture of random colours and 16,384 sprites, scored against seven orders of filtering and rounding; across, cut, then down fits them all |
| `lod_grid.py`, `lod_k.py`, `lod_ramps.py`, `lod_columns.py`, `lod_edges.py` | The level of detail, 2026-11-28: a sprite for every 15-bit mantissa of Q over the marked levels, blended so blue is the level of detail in sixteenths; 64 values of K against each 1/128 of the mantissa; and ramps of Q across and down triangles, which show the block a triangle's level is taken once for; and triangles whose plane for Q is exact and rises one table entry a pixel, which show the pixel a block's Q is taken at where its own point isn't drawn |
| `sprite-st.py`, `depth-suite-fit.py` | S and T on sprites against U and V, at one exact width in all four directions; and each ramp of gs-probe's kept depth ramps fitted against the rule, which showed the differences are from the third vertex (2026-11-28) |
| `depth-multiplier-sweep.py`, `depth-two-edges.py`, `depth-products.py` | Depth's gradient put together, 2026-11-28: each half's multiplier over 32 consecutive areas, triangles with a Z difference on each edge, and the candidate rules scored on all 1,365 ramps; `step_x()` in the last is the rule |
| `depth_steps.py`, `depth-ten-bit.py`, `depth-halves.py`, `depth-multiplier.py` | Depth's step read to its last place from long ramps on the console, 2026-11-28: the six-bit cut before the in-group steps, all 256 ten-bit areas' reciprocals, the two halves of the Z difference, and each area's multiplier being under or over |
| `fog-alone.py`, `fog-ramps.py`, `fog-blocks.py`, `fog-fraction.py` | Fog and colour each on their own on the console, 2026-11-28: a fogged or textured triangle steps colour in blocks of 4 |
| `sprite-uv.py`, `sprite_steps.py`, `sprite-reciprocal.py`, `sprite-reciprocal-by-width.py` | Sprites' U and V, 2026-11-28: the kept suites scored by each rule, the gradient read from long bilinear sprites, and the reciprocal's shortfall bracketed width by width, which is a tangent line's |
| `depth-*.py`, `fog-*.py` | Depth and fog, 2026-11-28: `depth-reciprocal.py` (which areas' reciprocals fall short: only 10-bit ones can avoid it), `depth-ramps-gradient.py` and `depth-reciprocal-bits.py` (the full-range ramps' real steps, and that no reciprocal width explains them); `fog-residual.py`, `fog-blend.py` and `fog-rule.py` (fog steps by colour's blocks, in whole numbers, and what its misses would need) |
| `gs_ask.py`, `gouraud-*.py` | Gouraud colour, 2026-11-28: `gs_ask.py` has a console draw any triangles and read the frame back, several frames to a run, keeping answers in `build/gs-ask`; `gouraud-residual.py` (the rule's misses by a triangle's shape) and `gouraud-grid.py` (where the 8-pixel blocks start, which is the leftmost vertex's column) |
| `eatan-sweep.py`, `eatan-orders.cpp`, `eatan-grid.py`, `eatan-model.cpp` | EATAN on the console, 2026-12-02. The sweep (4,500 inputs, with the console's own division for the series' argument) and a search over orders of evaluation showed it's the manual's series. The grid asks EATANxy at y = 1 + t and x = 1 - t, which sets the argument t exactly: 2,075 values from -1 to 1. t = 0 gave pi/4 as a PS2 holds it, 0x3F490FDA; with that, `eatan-model.cpp` (terms from the lowest, each power the last times t squared, pi/4 last; reads `t result` pairs, prints its own) matches every result for t from -1/4 to 1/4 and 89 of 92 where the terms are exact. Summing the terms exactly, or pi/4 held to 32 bits, is worse |
| `2026-12-02/efu/` | EEXP, 2026-12-02: `ask-eexp.py` (6,000 inputs asked of the console), `eexp-orders.cpp` (every way of making the powers, adding the terms, taking the fourth power and placing the reciprocal: the one added last wins), `eexp-constants.cpp` (the manual's constants against a step either side: the manual's); `eexp-where.cpp` (a console's result says what its sum was: the misses were a sum a step high), `eexp-trees.cpp` (every way of adding the seven parts in pairs: the one goes in before the last term), `eexp-booth.cpp` (the modelled multiplier in place of the exact one changes little), `eatan-chains.cpp` and `eatan-score.cpp` (every order of EATAN's nine parts: π/4 before the last term, and the score by the size of t); `eexp-recips.cpp` (EEXP's last step as 5,971 divisions for the divider's table: learning from them too left it no better on those held out, 96% either way, so the table's form is the limit, not its data) |
| `2026-12-02/multiplier/` | The multiplier in the emulator, 2026-12-02: `one-first.py` (1.0 × x on a console by which Booth digits are negative: a rule without exception), `variants.py` and `tree.py` (the rows' loss as one number, with digits 5 and 7 meeting each way, and the groups' joins cut each way: none better than the plain model on products of every row), `efu-orders.cpp`, `efu-each.cpp`, `eexp-powers.cpp`, `dump-esin.py` and `esin-each.cpp` (which operand comes first in each of the EFU's products, tried every way against a console's results) |
| `2026-12-02/divider/` | The divider again, 2026-12-02: `dump.py` and `ask.py` (the console's kept divisions as text, plus reciprocals and short numerators asked of its FPU), `thresholds.cpp` and `variants.cpp` (the two-word divider over cut widths, thresholds and structural choices), `table.cpp` (the digit as a table on the two words' cuts, learnt an entry at a time; an exact first subtraction), `solve.cpp` (a search with backtracking for any such table, which didn't finish), `tails.py` (N = D + k beside a model), `learnt-table.txt` and `emit.py` (the table the emulator keeps, as its list of entries), `ask-sqrt.py` and `sqrt-rule.py` (128,000 of a console's square roots, and the one threshold that tells 94% of them); `table-prev.cpp` (the table with the digit before in its index, and optionally more: 99.8% of quotients held out), `learnt-table-prev.txt` and `emit-prev.py` (the table the emulator keeps now), `sqrt-table.cpp` (the square root stepped with the division's table: 99.6% of a console's roots, and learning on both together adds nothing), `groups.cpp` and `ahead.cpp` (several digits from one look at the words, and digits picked from the adder's inputs: neither better than thresholds) |
| `efu_ask.py`, `efu-*.py` | The VU's divider, 2026-11-28: `efu_ask.py` asks a console (or the emulator) for DIV, SQRT, RSQRT or an EFU instruction over any inputs, keeping answers in `build/efu`; `efu-ercpr.py` (the reciprocal's error over mantissas), `efu-divider-rounding.py` (when it rounds up, by the exact fraction), `efu-divider-width.py` (the quotient is the 24-bit floor or one more), `efu-divider-tails.py` and `efu-divider-tails2.py` (N = D ± k: where the choice turns), `efu-divider-thresholds.py` and `efu-divider-radix4.py` (no thresholds fit a divisor, in radix 2 or 4), `efu-divider-extremes.py` (how far the final remainder goes), `efu-divider-by-1.5.py` and `-runs.py` (the exceptions when dividing by 1.5, and the 15 bits they need), and `efu-divider-carry-save.py` with `-fit.py` (the carry-save model that makes those exceptions and more); `ask_fpu()` in `efu_ask.py` asks the EE's FPU, 64,000 at a time |
| `ipu-*.py` | The IPU's inverse DCT: fixed-point and distributed-arithmetic searches; since 2026-11-27 `ipu-blocks.py` (every block with the console's samples, into `build/ipu-blocks.pkl`), `ipu-residual.py`, `ipu-saturation.py`, `ipu-isolate.py` and `ipu-solve.py`, which found the first pass's 16 bits; `ipu-idct-data.py` (the `idct-` suites' blocks and samples, into `build/ipu-idct.pkl`) and `ipu-idct-model.py`, the transform as the emulator has it, scored against every sample |
| `vif-fit.py`, `vif-residuals.py`, `vif-fit2*.py` | The cycle model of the DMA, the FIFO and the VIF, fitted to `vif-timing` and `vpu-stat` |
| `blrd*.py`, `tie-variants.py`, `mirror-*.py`, `anchor-*.py`, `start-*.py`, `uv-*.py` | Gouraud mirroring, flat-bottom ties, anchors, starts, U and V |
| `../2026-12-02/aa1-edges/` | AA1's fringe one long edge at a time on the console, 2026-12-02: `ask.py` (bands of steep, upright or shallow edges, answers into `build/aa1`), `steep.py` and `shallow.py` (each fringe pixel beside the exact distance), `saw.py`, `groups.py`, `lattice.py` (the sawtooth four columns long), `upright2.py`, `slope.py`, `parity.py`, `twostarts.py`, `pairs.py` (the slope's 17 bits and rows in pairs), `anchor.py`, `fine.py`, `predict.py`, `starts.py`, `units.py`, `prestep.py`, `window.py` (where the stepping starts), `pitch.py` (the column's shortfall, none on an edge a power of two high), `rule3.py`, `rule3right.py`, `shallow3.py` to `shallow5.py` (the whole rule, nothing fitted), `whole.py` to `whole11.py`, `again.py`, `score.py`, `minor.py` to `minor12.py`, `third.py` to `third3.py`, `minorrule.py` (a steep edge that isn't the tallest: its pairs, slope and start from the opposite vertex's row), `tall.py`, `tall2.py`, `tallrule.py`, `whole12.py` (a shallow edge that is), `right.py`, `explore.py`, `quads.py` (right edges and shallow ones) |
| `gt4-ipu/` | Gran Turismo 4's IPU work replayed on the console and in the emulator; the game's data it works on stays in `build/gt4-ipu`, never here |

## The kernel's share of the EE's instructions (`2026-12-06/kernel-time/`)

Asked while thinking about what a BIOS written again could do better: how much of a game's
EE time is the kernel's, and in which system calls. `kernel-time.patch` (against 0bc2bd1) has
the interpreter count every instruction as the game's or the kernel's, by the system call or
interrupt that brought it there, into the file `PS2EMU_KERNEL_TIME` names; `report.py` prints
the tables in `results.txt`, from the benchmark's eight scenes run with `--interpreter`. It
counts instructions, not a console's cycles. Under 6% in seven scenes, most of it
`FlushCache` (1,700 calls a second in Final Fantasy X and Disgaea, 632 instructions each) and
in Gran Turismo 4 its 10,200 interrupts a second at about 270 each; 37% in Shadow of the
Colossus, which is its thread that spins on a semaphore (discoveries.md).
