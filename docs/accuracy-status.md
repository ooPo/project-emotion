# Accuracy status

Written by `scripts/accuracy-status` on 2026-12-04, at commit `a045127`. Don't edit it by hand: run the script again. [accuracy-testing.md](accuracy-testing.md) says how probes are made and what these numbers mean; [tests/hardware/README.md](../tests/hardware/README.md) describes each probe and its files.

Every row is a suite whose answers from a real PS2 are kept in `tests/hardware/results`, replayed through the emulator's reference (`--reference`: the EE and VUs interpreted, the EE's measured timing, exact floats, the GS drawing on the CPU) and compared value by value. "Differ" counts what the emulator gets wrong, in the suite's own unit; many are known and written up as open in the hardware docs.

Checked with the JIT and the Vulkan renderer on 2026-12-04: identical on every suite of work. The 9 suites that measure time are held to the playable emulator's own recorded results, as it keeps time its own way.

## Summary

| Family | Suites kept | Matching the PS2 fully | | 99% or more | |
|---|--:|--:|--:|--:|--:|
| GS drawing | 147 | 135 | 91% | 147 | 100% |
| Whole GS frames | 3 | 1 | 33% | 3 | 100% |
| GIF | 12 | 12 | 100% | 12 | 100% |
| VUs | 54 | 43 | 79% | 52 | 96% |
| IPU | 32 | 32 | 100% | 32 | 100% |
| VIF | 23 | 18 | 78% | 18 | 78% |
| IOP | 15 | 12 | 80% | 12 | 80% |
| CPUs | 13 | 7 | 53% | 9 | 69% |
| **All** | **299** | **260** | **86%** | **285** | **95%** |

"99% or more" counts the suites where at least 99 of every 100 values match, the full matches among them. A suite's unit is its own (pixels, registers, samples), so the share says how many suites are close, not how many values.

Plus 3 probes checked by hand (below).

## GS drawing

Measures coverage, colour, depth, texturing, filtering, mipmaps, blending, fog, the tests, lines, antialiasing, buffer formats; one primitive to a 32x32 cell.

| Suite | Result |
|---|---|
| `alpha-tests` | ✓ all 262,144 pixels |
| `antialiased` | 76 of 131,072 pixels differ (99.94% match) |
| `antialiased-2` | 328 of 131,072 pixels differ (99.75% match) |
| `antialiased-edges` | 80 of 524,288 pixels differ (99.98% match) |
| `antialiased-edges-2` | 517 of 524,288 pixels differ (99.90% match) |
| `antialiased-whole` | 543 of 131,072 pixels differ (99.59% match) |
| `bent-left-ramps` | ✓ all 131,072 pixels |
| `bent-left-ramps-3` | ✓ all 131,072 pixels |
| `bent-left-ramps-down` | ✓ all 131,072 pixels |
| `bent-left-ramps-far` | ✓ all 131,072 pixels |
| `bilinear-random-texels` | ✓ all 131,072 pixels |
| `bilinear-random-texels-2` | ✓ all 131,072 pixels |
| `bilinear-sprites` | ✓ all 131,072 pixels |
| `bilinear-stq` | ✓ all 131,072 pixels |
| `bilinear-stq-signs` | ✓ all 131,072 pixels |
| `bilinear-uv` | ✓ all 131,072 pixels |
| `blend-fix` | ✓ all 131,072 pixels |
| `blending` | ✓ all 131,072 pixels |
| `bottom-left-ramps` | ✓ all 131,072 pixels |
| `bottom-left-ramps-down` | ✓ all 131,072 pixels |
| `bottom-left-ramps-vertical` | ✓ all 131,072 pixels |
| `context-2` | ✓ all 131,072 pixels |
| `depth` | 1 of 131,072 pixels differ (100.00% match) |
| `depth-ramps` | ✓ all 131,072 pixels |
| `depth-tests` | ✓ all 262,144 pixels |
| `diagonal-ramps` | ✓ all 131,072 pixels |
| `diagonal-ramps-steep` | ✓ all 131,072 pixels |
| `dithering` | ✓ all 65,536 pixels |
| `edge-slope-ramps` | ✓ all 131,072 pixels |
| `edge-slope-ramps-down` | ✓ all 131,072 pixels |
| `edge-slope-ramps-up` | ✓ all 131,072 pixels |
| `flat-dithering` | ✓ all 65,536 pixels |
| `flat-fog` | ✓ all 131,072 pixels |
| `flat-triangles` | ✓ all 131,072 pixels |
| `fog` | ✓ all 131,072 pixels |
| `format-3f-transfers` | ✓ all 720,896 pixels |
| `frame-24` | 1 of 262,144 pixels differ (100.00% match) |
| `frame-masks` | ✓ all 131,072 pixels |
| `game-buffers` | ✓ all 131,072 pixels |
| `game-buffers-2` | ✓ all 131,072 pixels |
| `game-filters` | ✓ all 131,072 pixels |
| `game-filters-2` | ✓ all 131,072 pixels |
| `game-leftovers` | ✓ all 155,648 pixels |
| `game-leftovers-2` | ✓ all 135,168 pixels |
| `game-primitives` | 190 of 131,072 pixels differ (99.86% match) |
| `game-primitives-2` | ✓ all 131,072 pixels |
| `game-tests` | ✓ all 262,144 pixels |
| `game-tests-2` | ✓ all 262,144 pixels |
| `game-tests-3` | ✓ all 262,144 pixels |
| `game-textures` | ✓ all 131,072 pixels |
| `game-textures-2` | ✓ all 131,072 pixels |
| `gouraud-lines` | ✓ all 131,072 pixels |
| `gouraud-triangles` | ✓ all 131,072 pixels |
| `half-ramps` | ✓ all 131,072 pixels |
| `invariance` | ✓ all 131,072 pixels |
| `large-bilinear-sprites` | ✓ all 131,072 pixels |
| `large-sprites` | ✓ all 131,072 pixels |
| `left-slanted-ramps` | ✓ all 131,072 pixels |
| `left-slanted-ramps-3` | ✓ all 131,072 pixels |
| `left-slanted-ramps-far` | ✓ all 131,072 pixels |
| `lines` | ✓ all 131,072 pixels |
| `lines-2` | ✓ all 131,072 pixels |
| `lod-edges` | ✓ all 131,072 pixels |
| `lod-edges-down` | ✓ all 131,072 pixels |
| `lod-grid` | ✓ all 131,072 pixels |
| `lod-grid-2` | ✓ all 131,072 pixels |
| `lod-ramps` | ✓ all 131,072 pixels |
| `lod-ramps-down` | ✓ all 131,072 pixels |
| `long-sprites` | ✓ all 131,072 pixels |
| `long-sprites-st` | ✓ all 131,072 pixels |
| `long-sprites-st-whole-steps` | ✓ all 131,072 pixels |
| `long-sprites-whole-steps` | ✓ all 131,072 pixels |
| `low-right-ramps` | ✓ all 131,072 pixels |
| `low-right-ramps-down` | ✓ all 131,072 pixels |
| `marked-bilinear-mipmaps` | ✓ all 131,072 pixels |
| `marked-mipmaps` | ✓ all 131,072 pixels |
| `odd-textures` | ✓ all 147,456 pixels |
| `primitive-kinds` | ✓ all 131,072 pixels |
| `q-ramps` | ✓ all 131,072 pixels |
| `ramps` | ✓ all 131,072 pixels |
| `reciprocal-sweep` | ✓ all 131,072 pixels |
| `reciprocal-sweep-2` | ✓ all 131,072 pixels |
| `region-clamp` | ✓ all 131,072 pixels |
| `region-repeat` | ✓ all 131,072 pixels |
| `shallow-ramps` | ✓ all 131,072 pixels |
| `shallow-ramps-3` | ✓ all 131,072 pixels |
| `slanted-ramps` | ✓ all 131,072 pixels |
| `slanted-ramps-down` | ✓ all 131,072 pixels |
| `slanted-ramps-down-2` | ✓ all 131,072 pixels |
| `slanted-ramps-down-4` | ✓ all 131,072 pixels |
| `slanted-ramps-down-8` | ✓ all 131,072 pixels |
| `slanted-ramps-up-1` | ✓ all 131,072 pixels |
| `slanted-ramps-up-4` | ✓ all 131,072 pixels |
| `slanted-vertical-ramps` | ✓ all 131,072 pixels |
| `small-texture-edges` | ✓ all 131,072 pixels |
| `small-texture-edges-2` | ✓ all 131,072 pixels |
| `sprite-first-q` | ✓ all 131,072 pixels |
| `sprites` | ✓ all 131,072 pixels |
| `st-q-ramps` | ✓ all 131,072 pixels |
| `st-q-ramps-floats` | 2 of 131,072 pixels differ (100.00% match) |
| `st-ramps` | ✓ all 131,072 pixels |
| `st-triangle-ramps` | ✓ all 131,072 pixels |
| `steep-gouraud-lines` | ✓ all 131,072 pixels |
| `stq-grid` | ✓ all 131,072 pixels |
| `stq-grid-entries` | ✓ all 131,072 pixels |
| `stq-grid-far` | ✓ all 131,072 pixels |
| `stq-grid-far-nearest` | ✓ all 131,072 pixels |
| `stq-grid-lines` | ✓ all 131,072 pixels |
| `stq-grid-lines-2` | ✓ all 131,072 pixels |
| `texture-formats` | ✓ all 131,072 pixels |
| `texture-functions` | ✓ all 131,072 pixels |
| `texture-sprites` | ✓ all 131,072 pixels |
| `texture-stq` | ✓ all 131,072 pixels |
| `texture-stq-signs` | ✓ all 131,072 pixels |
| `texture-uv` | ✓ all 131,072 pixels |
| `unit-ramps` | ✓ all 131,072 pixels |
| `unit-sprites` | ✓ all 131,072 pixels |
| `uv-ramps` | ✓ all 131,072 pixels |
| `vertical-ramps` | ✓ all 131,072 pixels |
| `z-antialiased-2` | ✓ all 131,072 pixels |
| `z-bent-left-ramps` | ✓ all 131,072 pixels |
| `z-bottom-left-ramps` | ✓ all 131,072 pixels |
| `z-bottom-left-ramps-down` | ✓ all 131,072 pixels |
| `z-bottom-left-ramps-vertical` | ✓ all 131,072 pixels |
| `z-edge-slope-ramps-down` | ✓ all 131,072 pixels |
| `z-edge-slope-ramps-up` | ✓ all 131,072 pixels |
| `z-formats` | ✓ all 212,992 pixels |
| `z-gouraud-triangles` | ✓ all 131,072 pixels |
| `z-half-ramps` | ✓ all 131,072 pixels |
| `z-invariance` | ✓ all 131,072 pixels |
| `z-left-slanted-ramps` | ✓ all 131,072 pixels |
| `z-ramps` | ✓ all 131,072 pixels |
| `z-reciprocal-sweep` | ✓ all 131,072 pixels |
| `z-reciprocal-sweep-2` | ✓ all 131,072 pixels |
| `z-shallow-ramps` | ✓ all 131,072 pixels |
| `z-shallow-ramps-3` | ✓ all 131,072 pixels |
| `z-slanted-ramps` | ✓ all 131,072 pixels |
| `z-slanted-ramps-down` | ✓ all 131,072 pixels |
| `z-step-ramps` | 104 of 131,072 pixels differ (99.92% match) |
| `z-step-ramps-2` | ✓ all 131,072 pixels |
| `z-two-edge-ramps` | 6 of 131,072 pixels differ (100.00% match) |
| `z-two-edge-ramps-2` | 5 of 131,072 pixels differ (100.00% match) |
| `z-under-16-bit-frames` | ✓ all 131,072 pixels |
| `z-under-16-bit-frames-2` | ✓ all 131,072 pixels |
| `z-under-16-bit-frames-3` | ✓ all 131,072 pixels |
| `z-unit-ramps` | ✓ all 131,072 pixels |
| `z-vertical-ramps` | ✓ all 131,072 pixels |

## Whole GS frames

Measures every GS write of a free PS2SDK sample's frames, all of VRAM compared.

| Suite | Result |
|---|---|
| `frame-cube` | 17 of 1,048,576 words of VRAM differ (100.00% match) |
| `frame-teapot` | 32 of 1,048,576 words of VRAM differ (100.00% match) |
| `frame-vu1` | ✓ all 1,048,576 words of VRAM |

## GIF

Measures packet formats, REGLIST and IMAGE, PATH1/2/3, chains, the scratchpad, the MFIFO, and the GIF's registers after DMA to PATH3.

| Suite | Result |
|---|---|
| `gif-chains` | ✓ all 131,072 pixels |
| `gif-dma` | ✓ all 56 registers |
| `gif-games` | ✓ all 131,072 pixels |
| `gif-games-2` | ✓ all 131,072 pixels |
| `gif-mfifo` | ✓ all 131,072 pixels |
| `gif-more` | ✓ all 131,072 pixels |
| `gif-packed` | ✓ all 131,072 pixels |
| `gif-paths` | ✓ all 131,072 pixels |
| `gif-read-with-tte` | ✓ all 524,288 pixels |
| `gif-scratchpad` | ✓ all 135,168 pixels |
| `gif-scratchpad-normal` | ✓ all 4,096 pixels |
| `gif-tags` | ✓ all 131,072 pixels |

## VUs

Measures Q and P latencies, flags' delays, hazards, random numbers, the EFU's results and integer loads on VU1, and the same timing on VU0 (the vu0- suites).

| Suite | Result |
|---|---|
| `flags-after-wait` | ✓ all 72 cases |
| `flags-clipping` | ✓ all 16 gaps |
| `flags-mac` | ✓ all 16 gaps |
| `flags-status` | ✓ all 16 gaps |
| `hazards` | ✓ all 18 cases within 8 cycles |
| `hazards-more` | ✓ all 26 cases within 8 cycles |
| `integer-loads` | ✓ all 48 cases |
| `integer-loads-2` | ✓ all 120 cases |
| `lengths` | ✓ all 4 rounds' costs within 0.05 cycles |
| `mul-orders` | ✓ all 24 cases |
| `p-eatan` | ✓ all 64 gaps |
| `p-eatanxy` | ✓ all 64 gaps |
| `p-eatanxz` | ✓ all 64 gaps |
| `p-eexp` | ✓ all 64 gaps |
| `p-eleng` | ✓ all 64 gaps |
| `p-ercpr` | ✓ all 64 gaps |
| `p-erleng` | ✓ all 64 gaps |
| `p-ersadd` | ✓ all 64 gaps |
| `p-ersqrt` | ✓ all 64 gaps |
| `p-esadd` | ✓ all 64 gaps |
| `p-esin` | ✓ all 64 gaps |
| `p-esqrt` | ✓ all 64 gaps |
| `p-esum` | ✓ all 64 gaps |
| `q-div` | ✓ all 16 gaps |
| `q-rsqrt` | ✓ all 16 gaps |
| `q-sqrt` | ✓ all 16 gaps |
| `random` | ✓ all 4 cases |
| `values-div` | ✓ all 480 results |
| `values-eatan` | ✓ all 480 results |
| `values-eatanxy` | ✓ all 480 results |
| `values-eatanxz` | ✓ all 480 results |
| `values-eexp` | 3 of 480 results differ (99.38% match) |
| `values-eleng` | 1 of 480 results differ (99.79% match) |
| `values-ercpr` | 1 of 480 results differ (99.79% match) |
| `values-erleng` | 2 of 480 results differ (99.58% match) |
| `values-ersadd` | 3 of 480 results differ (99.38% match) |
| `values-ersqrt` | 3 of 480 results differ (99.38% match) |
| `values-esadd` | ✓ all 480 results |
| `values-esin` | ✓ all 480 results |
| `values-esqrt` | 4 of 480 results differ (99.17% match) |
| `values-esum` | ✓ all 480 results |
| `values-rsqrt` | 1 of 480 results differ (99.79% match) |
| `values-sqrt` | 3 of 480 results differ (99.38% match) |
| `vu0-flags-clipping` | ✓ all 16 gaps |
| `vu0-flags-mac` | ✓ all 16 gaps |
| `vu0-flags-status` | ✓ all 16 gaps |
| `vu0-hazards` | 7 of 18 cases within 8 cycles differ (61.11% match) |
| `vu0-hazards-more` | 16 of 26 cases within 8 cycles differ (38.46% match) |
| `vu0-lengths` | ✓ all 4 rounds' costs within 0.05 cycles |
| `vu0-q-div` | ✓ all 16 gaps |
| `vu0-q-rsqrt` | ✓ all 16 gaps |
| `vu0-q-sqrt` | ✓ all 16 gaps |
| `vu0-random` | ✓ all 4 cases |
| `xgkick-pace` | ✓ all 81 cases |

## IPU

Measures every command's registers and output, for bitstreams coded to order.

| Suite | Result |
|---|---|
| `bdec-edges` | ✓ all 438 commands |
| `bdec-empty` | ✓ all 36 commands |
| `bdec-error-busy` | ✓ all 30 commands |
| `bdec-errors` | ✓ all 54 commands |
| `bdec-game-settings` | ✓ all 82 commands |
| `bdec-intra` | ✓ all 320 commands |
| `bdec-intra-big` | ✓ all 320 commands |
| `bdec-mpeg1` | ✓ all 16 commands |
| `bdec-mpeg1-non-intra` | ✓ all 16 commands |
| `bdec-non-intra` | ✓ all 80 commands |
| `bdec-non-intra-big` | ✓ all 80 commands |
| `bdec-overflow` | ✓ all 24 commands |
| `bdec-pairs` | ✓ all 114 commands |
| `bdec-pairs-random` | ✓ all 264 commands |
| `bdec-range` | ✓ all 296 commands |
| `chain-feed` | ✓ all 1,421 commands |
| `chain-interludes` | ✓ all 2,784 commands |
| `chains` | ✓ all 176 commands |
| `csc` | ✓ all 24 commands |
| `fdec` | ✓ all 64 commands |
| `idct-column-random` | ✓ all 1,276 commands |
| `idct-column-singles` | ✓ all 1,277 commands |
| `idct-even-pinned` | ✓ all 1,274 commands |
| `idct-overflow` | ✓ all 1,276 commands |
| `idct-random` | ✓ all 1,276 commands |
| `idct-row-even-near` | ✓ all 1,276 commands |
| `idct-row-mixed-near` | ✓ all 1,276 commands |
| `idct-row-odd-near` | ✓ all 1,276 commands |
| `idct-row-random` | ✓ all 1,276 commands |
| `idct-row-singles` | ✓ all 877 commands |
| `idec` | ✓ all 20 commands |
| `vdec` | ✓ all 350 commands |

## VIF

Measures UNPACK formats and modes, VIF codes, starting VU1, DMA chains, the MFIFO, and VPU_STAT and D0_CHCR while VIF0 and VU0 work.

| Suite | Result |
|---|---|
| `chains` | ✓ all 18 tests |
| `chains-without-tie` | ✓ all 7 tests |
| `codes` | ✓ all 19 tests |
| `cycles` | ✓ all 40 tests |
| `edges` | ✓ all 68 tests |
| `fill` | ✓ all 52 tests |
| `flush-interrupts` | ✓ all 6 tests |
| `formats` | ✓ all 52 tests |
| `games` | ✓ all 99 tests |
| `games-2` | ✓ all 3 tests |
| `leftovers` | ✓ all 25 tests |
| `mfifo` | ✓ all 12 tests |
| `mfifo-tte` | ✓ all 20 tests |
| `modes` | ✓ all 56 tests |
| `programs` | ✓ all 10 tests |
| `resumed` | ✓ all 36 tests |
| `vif-timing` | 2 of 34 tests differ (94.12% match) |
| `vif-timing-2` | 10 of 210 tests differ (95.24% match) |
| `vif-timing-3` | 90 of 336 tests differ (73.21% match) |
| `vif-timing-4` | 72 of 198 tests differ (63.64% match) |
| `vif0` | ✓ all 17 tests |
| `vif0-programs` | ✓ all 10 tests |
| `vpu-stat` | 30 of 41 tests differ (26.83% match) |

## IOP

Measures SIO2 (pad, memory card), CDVD S commands and reads, the SPU2's voices, mixing, reverb, IRQ and AutoDMA.

| Suite | Result |
|---|---|
| `autodma` | ✓ all 19 tests |
| `card` | ✓ all 14 tests |
| `core1` | ✓ all 7 tests |
| `disc` | not run |
| `drive` | ✓ all 12 tests |
| `drive-model` | ✓ all 2 tests |
| `dvd` | not run |
| `irq` | ✓ all 39 tests |
| `pad` | ✓ all 52 tests |
| `pad-lengths` | ✓ all 17 tests |
| `spu` | ✓ all 71 tests |
| `spu-games` | ✓ all 56 tests |
| `spu-games-2` | ✓ all 8 tests |
| `spu-modulation` | ✓ all 49 tests |
| `toc` | not run |

## CPUs

Measures the EE's and the IOP's own work, loops of an instruction or a few timed on the console, each test close when within 0.1 cycles or 10%; round trips between them over the SIF, each close when its median is within 10%; and the EE FPU's additions and subtractions, bit for bit, its branches after a compare and in another branch's delay slot, the scratchpad channels' address registers, Cause at each kind of exception, and the breakpoint registers.

| Suite | Result |
|---|---|
| `ee-breakpoints` | ✓ all 433 results |
| `ee-cause` | ✓ all 44 results |
| `ee-timing` | 11 of 97 tests differ (88.66% match) |
| `fcr` | ✓ all 288 results |
| `fpu` | ✓ all 1,080 results |
| `fpu-arithmetic` | 157 of 59,250 results differ (99.74% match) |
| `fpu-branch` | 10 of 244 results differ (95.90% match) |
| `iop-timing` | 1 of 124 tests differ (99.19% match) |
| `perf` | 15 of 221 results differ (93.21% match) |
| `sif-latency` | 1 of 4 round trips differ (75.00% match) |
| `spr` | ✓ all 58 results |
| `spr-interleave` | ✓ all 176 results |
| `vu0-control` | ✓ all 232 results |

## Checked by hand

These print what they find and keep no answers, so they're compared by reading their output beside the emulator's (`tests/hardware/README.md`).

| Probe | Measures |
|---|---|
| `scripts/ee-probe` | PRId, FCR0, INT0's and INT1's delays, unnamed registers, scratchpad transfers, how long a DMAC access waits |
| `scripts/gif-probe` | the GIF's arbitration when PATH3 stops mid-IMAGE |
| `scripts/vif-probe` | what VIF1 takes of a DMA tag with TTE, mid-UNPACK |
