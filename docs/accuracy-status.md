# Accuracy status

Written by `scripts/accuracy-status` on 2026-12-02, at commit `b7e4b9f`. Don't edit it by hand: run the script again. [accuracy-testing.md](accuracy-testing.md) says how probes are made and what these numbers mean; [tests/hardware/README.md](../tests/hardware/README.md) describes each probe and its files.

Every row is a suite whose answers from a real PS2 are kept in `tests/hardware/results`, replayed through the emulator's reference (`--reference`: the EE and VUs interpreted, the EE's measured timing, exact floats, the GS drawing on the CPU) and compared value by value. "Differ" counts what the emulator gets wrong, in the suite's own unit; many are known and written up as open in the hardware docs.

Checked with the JIT and the Vulkan renderer on 2026-12-02: identical on every suite of work. The 8 suites that measure time are held to the playable emulator's own recorded results, as it keeps time its own way.

## Summary

| Family | Suites kept | Matching the PS2 fully | | 99% or more | |
|---|--:|--:|--:|--:|--:|
| GS drawing | 145 | 94 | 64% | 145 | 100% |
| Whole GS frames | 3 | 1 | 33% | 3 | 100% |
| GIF | 10 | 9 | 90% | 9 | 90% |
| VUs | 54 | 38 | 70% | 40 | 74% |
| IPU | 31 | 27 | 87% | 29 | 93% |
| VIF | 18 | 13 | 72% | 13 | 72% |
| IOP | 13 | 9 | 69% | 9 | 69% |
| CPUs | 11 | 5 | 45% | 7 | 63% |
| **All** | **285** | **196** | **68%** | **255** | **89%** |

"99% or more" counts the suites where at least 99 of every 100 values match, the full matches among them. A suite's unit is its own (pixels, registers, samples), so the share says how many suites are close, not how many values.

Plus 3 probes checked by hand (below).

## GS drawing

Measures coverage, colour, depth, texturing, filtering, mipmaps, blending, fog, the tests, lines, antialiasing, buffer formats; one primitive to a 32x32 cell.

| Suite | Result |
|---|---|
| `alpha-tests` | ✓ all 262,144 pixels |
| `antialiased` | 80 of 131,072 pixels differ (99.94% match) |
| `antialiased-2` | 459 of 131,072 pixels differ (99.65% match) |
| `antialiased-edges` | 80 of 524,288 pixels differ (99.98% match) |
| `antialiased-edges-2` | 517 of 524,288 pixels differ (99.90% match) |
| `antialiased-whole` | 543 of 131,072 pixels differ (99.59% match) |
| `bent-left-ramps` | ✓ all 131,072 pixels |
| `bent-left-ramps-3` | 10 of 131,072 pixels differ (99.99% match) |
| `bent-left-ramps-down` | 48 of 131,072 pixels differ (99.96% match) |
| `bent-left-ramps-far` | ✓ all 131,072 pixels |
| `bilinear-random-texels` | ✓ all 131,072 pixels |
| `bilinear-random-texels-2` | 3 of 131,072 pixels differ (100.00% match) |
| `bilinear-sprites` | ✓ all 131,072 pixels |
| `bilinear-stq` | ✓ all 131,072 pixels |
| `bilinear-stq-signs` | ✓ all 131,072 pixels |
| `bilinear-uv` | 1 of 131,072 pixels differ (100.00% match) |
| `blend-fix` | ✓ all 131,072 pixels |
| `blending` | ✓ all 131,072 pixels |
| `bottom-left-ramps` | ✓ all 131,072 pixels |
| `bottom-left-ramps-down` | 154 of 131,072 pixels differ (99.88% match) |
| `bottom-left-ramps-vertical` | ✓ all 131,072 pixels |
| `context-2` | 17 of 131,072 pixels differ (99.99% match) |
| `depth` | 15 of 131,072 pixels differ (99.99% match) |
| `depth-ramps` | 142 of 131,072 pixels differ (99.89% match) |
| `depth-tests` | ✓ all 262,144 pixels |
| `diagonal-ramps` | 78 of 131,072 pixels differ (99.94% match) |
| `diagonal-ramps-steep` | 80 of 131,072 pixels differ (99.94% match) |
| `dithering` | 3 of 65,536 pixels differ (100.00% match) |
| `edge-slope-ramps` | ✓ all 131,072 pixels |
| `edge-slope-ramps-down` | 119 of 131,072 pixels differ (99.91% match) |
| `edge-slope-ramps-up` | ✓ all 131,072 pixels |
| `flat-dithering` | ✓ all 65,536 pixels |
| `flat-fog` | ✓ all 131,072 pixels |
| `flat-triangles` | ✓ all 131,072 pixels |
| `fog` | 12 of 131,072 pixels differ (99.99% match) |
| `format-3f-transfers` | ✓ all 720,896 pixels |
| `frame-24` | 8 of 262,144 pixels differ (100.00% match) |
| `frame-masks` | ✓ all 131,072 pixels |
| `game-buffers` | ✓ all 131,072 pixels |
| `game-buffers-2` | ✓ all 131,072 pixels |
| `game-filters` | ✓ all 131,072 pixels |
| `game-filters-2` | ✓ all 131,072 pixels |
| `game-leftovers` | ✓ all 155,648 pixels |
| `game-leftovers-2` | ✓ all 135,168 pixels |
| `game-primitives` | 344 of 131,072 pixels differ (99.74% match) |
| `game-primitives-2` | 12 of 131,072 pixels differ (99.99% match) |
| `game-tests` | ✓ all 262,144 pixels |
| `game-tests-2` | ✓ all 262,144 pixels |
| `game-tests-3` | ✓ all 262,144 pixels |
| `game-textures` | ✓ all 131,072 pixels |
| `gouraud-lines` | 98 of 131,072 pixels differ (99.93% match) |
| `gouraud-triangles` | 24 of 131,072 pixels differ (99.98% match) |
| `half-ramps` | ✓ all 131,072 pixels |
| `invariance` | ✓ all 131,072 pixels |
| `large-bilinear-sprites` | ✓ all 131,072 pixels |
| `large-sprites` | ✓ all 131,072 pixels |
| `left-slanted-ramps` | ✓ all 131,072 pixels |
| `left-slanted-ramps-3` | 33 of 131,072 pixels differ (99.97% match) |
| `left-slanted-ramps-far` | ✓ all 131,072 pixels |
| `lines` | ✓ all 131,072 pixels |
| `lines-2` | 1 of 131,072 pixels differ (100.00% match) |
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
| `low-right-ramps-down` | 386 of 131,072 pixels differ (99.71% match) |
| `marked-bilinear-mipmaps` | ✓ all 131,072 pixels |
| `marked-mipmaps` | ✓ all 131,072 pixels |
| `odd-textures` | ✓ all 147,456 pixels |
| `primitive-kinds` | 15 of 131,072 pixels differ (99.99% match) |
| `q-ramps` | ✓ all 131,072 pixels |
| `ramps` | 6 of 131,072 pixels differ (100.00% match) |
| `reciprocal-sweep` | 112 of 131,072 pixels differ (99.91% match) |
| `reciprocal-sweep-2` | 72 of 131,072 pixels differ (99.95% match) |
| `region-clamp` | ✓ all 131,072 pixels |
| `region-repeat` | ✓ all 131,072 pixels |
| `shallow-ramps` | 96 of 131,072 pixels differ (99.93% match) |
| `shallow-ramps-3` | 76 of 131,072 pixels differ (99.94% match) |
| `slanted-ramps` | ✓ all 131,072 pixels |
| `slanted-ramps-down` | 100 of 131,072 pixels differ (99.92% match) |
| `slanted-ramps-down-2` | 382 of 131,072 pixels differ (99.71% match) |
| `slanted-ramps-down-4` | 99 of 131,072 pixels differ (99.92% match) |
| `slanted-ramps-down-8` | 84 of 131,072 pixels differ (99.94% match) |
| `slanted-ramps-up-1` | 32 of 131,072 pixels differ (99.98% match) |
| `slanted-ramps-up-4` | 49 of 131,072 pixels differ (99.96% match) |
| `slanted-vertical-ramps` | 54 of 131,072 pixels differ (99.96% match) |
| `small-texture-edges` | ✓ all 131,072 pixels |
| `small-texture-edges-2` | ✓ all 131,072 pixels |
| `sprites` | ✓ all 131,072 pixels |
| `st-q-ramps` | ✓ all 131,072 pixels |
| `st-q-ramps-floats` | 2 of 131,072 pixels differ (100.00% match) |
| `st-ramps` | ✓ all 131,072 pixels |
| `st-triangle-ramps` | ✓ all 131,072 pixels |
| `steep-gouraud-lines` | 14 of 131,072 pixels differ (99.99% match) |
| `stq-grid` | ✓ all 131,072 pixels |
| `stq-grid-entries` | ✓ all 131,072 pixels |
| `stq-grid-far` | ✓ all 131,072 pixels |
| `stq-grid-far-nearest` | ✓ all 131,072 pixels |
| `stq-grid-lines` | ✓ all 131,072 pixels |
| `stq-grid-lines-2` | ✓ all 131,072 pixels |
| `texture-formats` | ✓ all 131,072 pixels |
| `texture-functions` | 2 of 131,072 pixels differ (100.00% match) |
| `texture-sprites` | ✓ all 131,072 pixels |
| `texture-stq` | ✓ all 131,072 pixels |
| `texture-stq-signs` | ✓ all 131,072 pixels |
| `texture-uv` | ✓ all 131,072 pixels |
| `unit-ramps` | ✓ all 131,072 pixels |
| `unit-sprites` | ✓ all 131,072 pixels |
| `uv-ramps` | ✓ all 131,072 pixels |
| `vertical-ramps` | 64 of 131,072 pixels differ (99.95% match) |
| `z-antialiased-2` | ✓ all 131,072 pixels |
| `z-bent-left-ramps` | ✓ all 131,072 pixels |
| `z-bottom-left-ramps` | ✓ all 131,072 pixels |
| `z-bottom-left-ramps-down` | 102 of 131,072 pixels differ (99.92% match) |
| `z-bottom-left-ramps-vertical` | ✓ all 131,072 pixels |
| `z-edge-slope-ramps-down` | 25 of 131,072 pixels differ (99.98% match) |
| `z-edge-slope-ramps-up` | ✓ all 131,072 pixels |
| `z-formats` | ✓ all 212,992 pixels |
| `z-gouraud-triangles` | 3 of 131,072 pixels differ (100.00% match) |
| `z-half-ramps` | ✓ all 131,072 pixels |
| `z-invariance` | ✓ all 131,072 pixels |
| `z-left-slanted-ramps` | ✓ all 131,072 pixels |
| `z-ramps` | 35 of 131,072 pixels differ (99.97% match) |
| `z-reciprocal-sweep` | ✓ all 131,072 pixels |
| `z-reciprocal-sweep-2` | ✓ all 131,072 pixels |
| `z-shallow-ramps` | ✓ all 131,072 pixels |
| `z-shallow-ramps-3` | ✓ all 131,072 pixels |
| `z-slanted-ramps` | ✓ all 131,072 pixels |
| `z-slanted-ramps-down` | ✓ all 131,072 pixels |
| `z-step-ramps` | 104 of 131,072 pixels differ (99.92% match) |
| `z-step-ramps-2` | 81 of 131,072 pixels differ (99.94% match) |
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
| `frame-cube` | 18 of 1,048,576 words of VRAM differ (100.00% match) |
| `frame-teapot` | 339 of 1,048,576 words of VRAM differ (99.97% match) |
| `frame-vu1` | ✓ all 1,048,576 words of VRAM |

## GIF

Measures packet formats, REGLIST and IMAGE, PATH1/2/3, chains, the scratchpad, the MFIFO, and the GIF's registers after DMA to PATH3.

| Suite | Result |
|---|---|
| `gif-chains` | ✓ all 131,072 pixels |
| `gif-dma` | 7 of 56 registers differ (87.50% match) |
| `gif-games` | ✓ all 131,072 pixels |
| `gif-games-2` | ✓ all 131,072 pixels |
| `gif-mfifo` | ✓ all 131,072 pixels |
| `gif-more` | ✓ all 131,072 pixels |
| `gif-packed` | ✓ all 131,072 pixels |
| `gif-paths` | ✓ all 131,072 pixels |
| `gif-scratchpad` | ✓ all 135,168 pixels |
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
| `p-eexp` | 21 of 64 gaps differ (67.19% match) |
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
| `values-div` | 9 of 480 results differ (98.12% match) |
| `values-eatan` | 3 of 480 results differ (99.38% match) |
| `values-eatanxy` | 1 of 480 results differ (99.79% match) |
| `values-eatanxz` | 6 of 480 results differ (98.75% match) |
| `values-eexp` | 10 of 480 results differ (97.92% match) |
| `values-eleng` | 27 of 480 results differ (94.38% match) |
| `values-ercpr` | 11 of 480 results differ (97.71% match) |
| `values-erleng` | 35 of 480 results differ (92.71% match) |
| `values-ersadd` | 16 of 480 results differ (96.67% match) |
| `values-ersqrt` | 24 of 480 results differ (95.00% match) |
| `values-esadd` | ✓ all 480 results |
| `values-esin` | ✓ all 480 results |
| `values-esqrt` | 26 of 480 results differ (94.58% match) |
| `values-esum` | ✓ all 480 results |
| `values-rsqrt` | 35 of 480 results differ (92.71% match) |
| `values-sqrt` | 28 of 480 results differ (94.17% match) |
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
| `bdec-edges` | 1 of 438 commands differ (99.77% match) |
| `bdec-empty` | ✓ all 36 commands |
| `bdec-error-busy` | ✓ all 30 commands |
| `bdec-errors` | ✓ all 54 commands |
| `bdec-intra` | ✓ all 320 commands |
| `bdec-intra-big` | ✓ all 320 commands |
| `bdec-mpeg1` | ✓ all 16 commands |
| `bdec-mpeg1-non-intra` | ✓ all 16 commands |
| `bdec-non-intra` | ✓ all 80 commands |
| `bdec-non-intra-big` | ✓ all 80 commands |
| `bdec-overflow` | 1 of 24 commands differ (95.83% match) |
| `bdec-pairs` | ✓ all 114 commands |
| `bdec-pairs-random` | ✓ all 264 commands |
| `bdec-range` | ✓ all 296 commands |
| `chain-feed` | ✓ all 1,421 commands |
| `chain-interludes` | 8 of 2,784 commands differ (99.71% match) |
| `chains` | 16 of 176 commands differ (90.91% match) |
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
| `codes` | ✓ all 19 tests |
| `cycles` | ✓ all 40 tests |
| `edges` | ✓ all 68 tests |
| `fill` | 2 of 52 tests differ (96.15% match) |
| `formats` | ✓ all 52 tests |
| `games` | ✓ all 99 tests |
| `games-2` | ✓ all 3 tests |
| `leftovers` | ✓ all 25 tests |
| `mfifo` | ✓ all 12 tests |
| `modes` | ✓ all 56 tests |
| `programs` | ✓ all 10 tests |
| `vif-timing` | 2 of 34 tests differ (94.12% match) |
| `vif-timing-2` | 24 of 210 tests differ (88.57% match) |
| `vif-timing-3` | 150 of 336 tests differ (55.36% match) |
| `vif0` | ✓ all 17 tests |
| `vif0-programs` | ✓ all 10 tests |
| `vpu-stat` | 25 of 41 tests differ (39.02% match) |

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
| `spu-games` | 1 of 56 tests differ (98.21% match) |
| `toc` | not run |

## CPUs

Measures the EE's and the IOP's own work, loops of an instruction or a few timed on the console, each test close when within 0.1 cycles or 10%; round trips between them over the SIF, each close when its median is within 10%; and the EE FPU's additions and subtractions, bit for bit, its branches after a compare and in another branch's delay slot, and the scratchpad channels' address registers.

| Suite | Result |
|---|---|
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
