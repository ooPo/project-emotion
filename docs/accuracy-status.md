# Accuracy status

Written by `scripts/accuracy-status` on 2026-11-15, at commit `2d08ec2`. Don't edit it by hand: run the script again. [accuracy-testing.md](accuracy-testing.md) says how probes are made and what these numbers mean; [tests/hardware/README.md](../tests/hardware/README.md) describes each probe and its files.

Every row is a suite whose answers from a real PS2 are kept in `tests/hardware/results`, replayed through the emulator and compared value by value. The columns are two ways of running the emulator:

- **Software**: the EE and VUs interpreted, the GS drawing on the CPU. The reference.
- **JIT + Vulkan**: the EE and VUs through the JIT, the GS drawing on the GPU, as games run.

The GS suites run through `gs-replay`, which has no CPU, so for them JIT + Vulkan is the Vulkan renderer alone; the VU suites run through `vu-replay`, which draws nothing, so for them it's the JIT alone. "Differ" counts what the emulator gets wrong in the suite's own unit; many are known and written up as open in the hardware docs.

## Summary

| Family | Suites kept | Matching fully, Software | Matching fully, JIT + Vulkan | JIT + Vulkan differs from Software |
|---|---|---|---|---|
| GS drawing | 104 | 48 | 48 | 0 |
| Whole GS frames | 3 | 1 | 1 | 0 |
| GIF | 8 | 8 | 8 | 0 |
| VU1 | 22 | 16 | 16 | 0 |
| IPU | 15 | 5 | 5 | 0 |
| VIF | 10 | 9 | 9 | 0 |
| IOP | 11 | 8 | 8 | 0 |
| **All** | **173** | **95** | **95** | **0** |

Plus 3 probes checked by hand (below).

## Where JIT + Vulkan differs from Software

The JIT and the Vulkan renderer must give exactly the interpreter's and the software renderer's results, so any suite here is a fault in a fast path, whichever is closer to the console.

None: every suite gives the same result both ways.

## GS drawing

Measures coverage, colour, depth, texturing, filtering, mipmaps, blending, fog, the tests, lines, antialiasing, buffer formats; one primitive to a 32x32 cell.

| Suite | Software | JIT + Vulkan |
|---|---|---|
| `alpha-tests` | ✓ all 262,144 pixels | ✓ all 262,144 pixels |
| `antialiased` | 383 of 131,072 pixels differ (99.71% match) | 383 of 131,072 pixels differ (99.71% match) |
| `bent-left-ramps` | ✓ all 131,072 pixels | ✓ all 131,072 pixels |
| `bent-left-ramps-3` | 10 of 131,072 pixels differ (99.99% match) | 10 of 131,072 pixels differ (99.99% match) |
| `bent-left-ramps-down` | 48 of 131,072 pixels differ (99.96% match) | 48 of 131,072 pixels differ (99.96% match) |
| `bent-left-ramps-far` | ✓ all 131,072 pixels | ✓ all 131,072 pixels |
| `bilinear-sprites` | ✓ all 131,072 pixels | ✓ all 131,072 pixels |
| `bilinear-stq` | 325 of 131,072 pixels differ (99.75% match) | 325 of 131,072 pixels differ (99.75% match) |
| `bilinear-uv` | 21 of 131,072 pixels differ (99.98% match) | 21 of 131,072 pixels differ (99.98% match) |
| `blend-fix` | ✓ all 131,072 pixels | ✓ all 131,072 pixels |
| `blending` | ✓ all 131,072 pixels | ✓ all 131,072 pixels |
| `bottom-left-ramps` | ✓ all 131,072 pixels | ✓ all 131,072 pixels |
| `bottom-left-ramps-down` | 154 of 131,072 pixels differ (99.88% match) | 154 of 131,072 pixels differ (99.88% match) |
| `bottom-left-ramps-vertical` | ✓ all 131,072 pixels | ✓ all 131,072 pixels |
| `context-2` | 1,048 of 131,072 pixels differ (99.20% match) | 1,048 of 131,072 pixels differ (99.20% match) |
| `depth` | 205 of 131,072 pixels differ (99.84% match) | 205 of 131,072 pixels differ (99.84% match) |
| `depth-ramps` | 1,952 of 131,072 pixels differ (98.51% match) | 1,952 of 131,072 pixels differ (98.51% match) |
| `depth-tests` | ✓ all 262,144 pixels | ✓ all 262,144 pixels |
| `diagonal-ramps` | 78 of 131,072 pixels differ (99.94% match) | 78 of 131,072 pixels differ (99.94% match) |
| `diagonal-ramps-steep` | 80 of 131,072 pixels differ (99.94% match) | 80 of 131,072 pixels differ (99.94% match) |
| `dithering` | 110 of 65,536 pixels differ (99.83% match) | 110 of 65,536 pixels differ (99.83% match) |
| `edge-slope-ramps` | ✓ all 131,072 pixels | ✓ all 131,072 pixels |
| `edge-slope-ramps-down` | 119 of 131,072 pixels differ (99.91% match) | 119 of 131,072 pixels differ (99.91% match) |
| `edge-slope-ramps-up` | ✓ all 131,072 pixels | ✓ all 131,072 pixels |
| `flat-dithering` | ✓ all 65,536 pixels | ✓ all 65,536 pixels |
| `flat-fog` | ✓ all 131,072 pixels | ✓ all 131,072 pixels |
| `flat-triangles` | ✓ all 131,072 pixels | ✓ all 131,072 pixels |
| `fog` | 1,151 of 131,072 pixels differ (99.12% match) | 1,151 of 131,072 pixels differ (99.12% match) |
| `frame-24` | 995 of 262,144 pixels differ (99.62% match) | 995 of 262,144 pixels differ (99.62% match) |
| `frame-masks` | ✓ all 131,072 pixels | ✓ all 131,072 pixels |
| `game-buffers` | ✓ all 131,072 pixels | ✓ all 131,072 pixels |
| `game-filters` | 437 of 131,072 pixels differ (99.67% match) | 437 of 131,072 pixels differ (99.67% match) |
| `game-leftovers` | ✓ all 155,648 pixels | ✓ all 155,648 pixels |
| `game-primitives` | 2,276 of 131,072 pixels differ (98.26% match) | 2,276 of 131,072 pixels differ (98.26% match) |
| `game-tests` | ✓ all 262,144 pixels | ✓ all 262,144 pixels |
| `game-textures` | ✓ all 131,072 pixels | ✓ all 131,072 pixels |
| `gouraud-lines` | 98 of 131,072 pixels differ (99.93% match) | 98 of 131,072 pixels differ (99.93% match) |
| `gouraud-triangles` | 996 of 131,072 pixels differ (99.24% match) | 996 of 131,072 pixels differ (99.24% match) |
| `half-ramps` | ✓ all 131,072 pixels | ✓ all 131,072 pixels |
| `invariance` | 1,048 of 131,072 pixels differ (99.20% match) | 1,048 of 131,072 pixels differ (99.20% match) |
| `large-bilinear-sprites` | 1,922 of 131,072 pixels differ (98.53% match) | 1,922 of 131,072 pixels differ (98.53% match) |
| `large-sprites` | 70 of 131,072 pixels differ (99.95% match) | 70 of 131,072 pixels differ (99.95% match) |
| `left-slanted-ramps` | ✓ all 131,072 pixels | ✓ all 131,072 pixels |
| `left-slanted-ramps-3` | 33 of 131,072 pixels differ (99.97% match) | 33 of 131,072 pixels differ (99.97% match) |
| `left-slanted-ramps-far` | ✓ all 131,072 pixels | ✓ all 131,072 pixels |
| `lines` | ✓ all 131,072 pixels | ✓ all 131,072 pixels |
| `lines-2` | 1 of 131,072 pixels differ (100.00% match) | 1 of 131,072 pixels differ (100.00% match) |
| `low-right-ramps` | ✓ all 131,072 pixels | ✓ all 131,072 pixels |
| `low-right-ramps-down` | 386 of 131,072 pixels differ (99.71% match) | 386 of 131,072 pixels differ (99.71% match) |
| `marked-bilinear-mipmaps` | 990 of 131,072 pixels differ (99.24% match) | 990 of 131,072 pixels differ (99.24% match) |
| `marked-mipmaps` | 885 of 131,072 pixels differ (99.32% match) | 885 of 131,072 pixels differ (99.32% match) |
| `odd-textures` | 1,148 of 147,456 pixels differ (99.22% match) | 1,148 of 147,456 pixels differ (99.22% match) |
| `primitive-kinds` | 630 of 131,072 pixels differ (99.52% match) | 630 of 131,072 pixels differ (99.52% match) |
| `q-ramps` | 696 of 131,072 pixels differ (99.47% match) | 696 of 131,072 pixels differ (99.47% match) |
| `ramps` | 6 of 131,072 pixels differ (100.00% match) | 6 of 131,072 pixels differ (100.00% match) |
| `reciprocal-sweep` | 112 of 131,072 pixels differ (99.91% match) | 112 of 131,072 pixels differ (99.91% match) |
| `reciprocal-sweep-2` | 72 of 131,072 pixels differ (99.95% match) | 72 of 131,072 pixels differ (99.95% match) |
| `region-clamp` | 1 of 131,072 pixels differ (100.00% match) | 1 of 131,072 pixels differ (100.00% match) |
| `region-repeat` | 7 of 131,072 pixels differ (99.99% match) | 7 of 131,072 pixels differ (99.99% match) |
| `shallow-ramps` | 96 of 131,072 pixels differ (99.93% match) | 96 of 131,072 pixels differ (99.93% match) |
| `shallow-ramps-3` | 76 of 131,072 pixels differ (99.94% match) | 76 of 131,072 pixels differ (99.94% match) |
| `slanted-ramps` | ✓ all 131,072 pixels | ✓ all 131,072 pixels |
| `slanted-ramps-down` | 100 of 131,072 pixels differ (99.92% match) | 100 of 131,072 pixels differ (99.92% match) |
| `slanted-ramps-down-2` | 382 of 131,072 pixels differ (99.71% match) | 382 of 131,072 pixels differ (99.71% match) |
| `slanted-ramps-down-4` | 99 of 131,072 pixels differ (99.92% match) | 99 of 131,072 pixels differ (99.92% match) |
| `slanted-ramps-down-8` | 84 of 131,072 pixels differ (99.94% match) | 84 of 131,072 pixels differ (99.94% match) |
| `slanted-ramps-up-1` | 32 of 131,072 pixels differ (99.98% match) | 32 of 131,072 pixels differ (99.98% match) |
| `slanted-ramps-up-4` | 49 of 131,072 pixels differ (99.96% match) | 49 of 131,072 pixels differ (99.96% match) |
| `slanted-vertical-ramps` | 54 of 131,072 pixels differ (99.96% match) | 54 of 131,072 pixels differ (99.96% match) |
| `sprites` | ✓ all 131,072 pixels | ✓ all 131,072 pixels |
| `st-ramps` | ✓ all 131,072 pixels | ✓ all 131,072 pixels |
| `steep-gouraud-lines` | 14 of 131,072 pixels differ (99.99% match) | 14 of 131,072 pixels differ (99.99% match) |
| `texture-formats` | ✓ all 131,072 pixels | ✓ all 131,072 pixels |
| `texture-functions` | 546 of 131,072 pixels differ (99.58% match) | 546 of 131,072 pixels differ (99.58% match) |
| `texture-sprites` | ✓ all 131,072 pixels | ✓ all 131,072 pixels |
| `texture-stq` | 17 of 131,072 pixels differ (99.99% match) | 17 of 131,072 pixels differ (99.99% match) |
| `texture-uv` | ✓ all 131,072 pixels | ✓ all 131,072 pixels |
| `unit-ramps` | ✓ all 131,072 pixels | ✓ all 131,072 pixels |
| `unit-sprites` | ✓ all 131,072 pixels | ✓ all 131,072 pixels |
| `uv-ramps` | ✓ all 131,072 pixels | ✓ all 131,072 pixels |
| `vertical-ramps` | 64 of 131,072 pixels differ (99.95% match) | 64 of 131,072 pixels differ (99.95% match) |
| `z-bent-left-ramps` | ✓ all 131,072 pixels | ✓ all 131,072 pixels |
| `z-bottom-left-ramps` | 2,177 of 131,072 pixels differ (98.34% match) | 2,177 of 131,072 pixels differ (98.34% match) |
| `z-bottom-left-ramps-down` | 102 of 131,072 pixels differ (99.92% match) | 102 of 131,072 pixels differ (99.92% match) |
| `z-bottom-left-ramps-vertical` | ✓ all 131,072 pixels | ✓ all 131,072 pixels |
| `z-edge-slope-ramps-down` | 25 of 131,072 pixels differ (99.98% match) | 25 of 131,072 pixels differ (99.98% match) |
| `z-edge-slope-ramps-up` | ✓ all 131,072 pixels | ✓ all 131,072 pixels |
| `z-formats` | ✓ all 212,992 pixels | ✓ all 212,992 pixels |
| `z-gouraud-triangles` | 140 of 131,072 pixels differ (99.89% match) | 140 of 131,072 pixels differ (99.89% match) |
| `z-half-ramps` | ✓ all 131,072 pixels | ✓ all 131,072 pixels |
| `z-invariance` | 208 of 131,072 pixels differ (99.84% match) | 208 of 131,072 pixels differ (99.84% match) |
| `z-left-slanted-ramps` | ✓ all 131,072 pixels | ✓ all 131,072 pixels |
| `z-ramps` | 264 of 131,072 pixels differ (99.80% match) | 264 of 131,072 pixels differ (99.80% match) |
| `z-reciprocal-sweep` | 2,598 of 131,072 pixels differ (98.02% match) | 2,598 of 131,072 pixels differ (98.02% match) |
| `z-reciprocal-sweep-2` | 2,241 of 131,072 pixels differ (98.29% match) | 2,241 of 131,072 pixels differ (98.29% match) |
| `z-shallow-ramps` | ✓ all 131,072 pixels | ✓ all 131,072 pixels |
| `z-shallow-ramps-3` | ✓ all 131,072 pixels | ✓ all 131,072 pixels |
| `z-slanted-ramps` | ✓ all 131,072 pixels | ✓ all 131,072 pixels |
| `z-slanted-ramps-down` | ✓ all 131,072 pixels | ✓ all 131,072 pixels |
| `z-under-16-bit-frames` | ✓ all 131,072 pixels | ✓ all 131,072 pixels |
| `z-under-16-bit-frames-2` | ✓ all 131,072 pixels | ✓ all 131,072 pixels |
| `z-under-16-bit-frames-3` | ✓ all 131,072 pixels | ✓ all 131,072 pixels |
| `z-unit-ramps` | ✓ all 131,072 pixels | ✓ all 131,072 pixels |
| `z-vertical-ramps` | ✓ all 131,072 pixels | ✓ all 131,072 pixels |

## Whole GS frames

Measures every GS write of a free PS2SDK sample's frames, all of VRAM compared.

| Suite | Software | JIT + Vulkan |
|---|---|---|
| `frame-cube` | 679 of 1,048,576 words of VRAM differ (99.94% match) | 679 of 1,048,576 words of VRAM differ (99.94% match) |
| `frame-teapot` | 9,364 of 1,048,576 words of VRAM differ (99.11% match) | 9,364 of 1,048,576 words of VRAM differ (99.11% match) |
| `frame-vu1` | ✓ all 1,048,576 words of VRAM | ✓ all 1,048,576 words of VRAM |

## GIF

Measures packet formats, REGLIST and IMAGE, PATH1/2/3, chains, the scratchpad, the MFIFO.

| Suite | Software | JIT + Vulkan |
|---|---|---|
| `gif-chains` | ✓ all 131,072 pixels | ✓ all 131,072 pixels |
| `gif-games` | ✓ all 131,072 pixels | ✓ all 131,072 pixels |
| `gif-mfifo` | ✓ all 131,072 pixels | ✓ all 131,072 pixels |
| `gif-more` | ✓ all 131,072 pixels | ✓ all 131,072 pixels |
| `gif-packed` | ✓ all 131,072 pixels | ✓ all 131,072 pixels |
| `gif-paths` | ✓ all 131,072 pixels | ✓ all 131,072 pixels |
| `gif-scratchpad` | ✓ all 135,168 pixels | ✓ all 135,168 pixels |
| `gif-tags` | ✓ all 131,072 pixels | ✓ all 131,072 pixels |

## VU1

Measures Q and P latencies, flags' delays, hazards, random numbers.

| Suite | Software | JIT + Vulkan |
|---|---|---|
| `flags-clipping` | ✓ all 16 gaps | ✓ all 16 gaps |
| `flags-mac` | ✓ all 16 gaps | ✓ all 16 gaps |
| `flags-status` | ✓ all 16 gaps | ✓ all 16 gaps |
| `hazards` | ✓ all 18 cases within 8 cycles | ✓ all 18 cases within 8 cycles |
| `hazards-more` | ✓ all 26 cases within 8 cycles | ✓ all 26 cases within 8 cycles |
| `p-eatan` | 11 of 64 gaps differ (82.81% match) | 11 of 64 gaps differ (82.81% match) |
| `p-eatanxy` | 11 of 64 gaps differ (82.81% match) | 11 of 64 gaps differ (82.81% match) |
| `p-eatanxz` | 11 of 64 gaps differ (82.81% match) | 11 of 64 gaps differ (82.81% match) |
| `p-eexp` | 21 of 64 gaps differ (67.19% match) | 21 of 64 gaps differ (67.19% match) |
| `p-eleng` | 47 of 64 gaps differ (26.56% match) | 47 of 64 gaps differ (26.56% match) |
| `p-ercpr` | ✓ all 64 gaps | ✓ all 64 gaps |
| `p-erleng` | ✓ all 64 gaps | ✓ all 64 gaps |
| `p-ersadd` | ✓ all 64 gaps | ✓ all 64 gaps |
| `p-ersqrt` | ✓ all 64 gaps | ✓ all 64 gaps |
| `p-esadd` | ✓ all 64 gaps | ✓ all 64 gaps |
| `p-esin` | 36 of 64 gaps differ (43.75% match) | 36 of 64 gaps differ (43.75% match) |
| `p-esqrt` | ✓ all 64 gaps | ✓ all 64 gaps |
| `p-esum` | ✓ all 64 gaps | ✓ all 64 gaps |
| `q-div` | ✓ all 16 gaps | ✓ all 16 gaps |
| `q-rsqrt` | ✓ all 16 gaps | ✓ all 16 gaps |
| `q-sqrt` | ✓ all 16 gaps | ✓ all 16 gaps |
| `random` | ✓ all 4 cases | ✓ all 4 cases |

## IPU

Measures every command's registers and output, for bitstreams coded to order.

| Suite | Software | JIT + Vulkan |
|---|---|---|
| `bdec-edges` | 4 of 438 commands differ (99.09% match) | 4 of 438 commands differ (99.09% match) |
| `bdec-empty` | ✓ all 36 commands | ✓ all 36 commands |
| `bdec-errors` | 2 of 54 commands differ (96.30% match) | 2 of 54 commands differ (96.30% match) |
| `bdec-intra` | 223 of 320 commands differ (30.31% match) | 223 of 320 commands differ (30.31% match) |
| `bdec-intra-big` | 234 of 320 commands differ (26.88% match) | 234 of 320 commands differ (26.88% match) |
| `bdec-mpeg1` | 11 of 16 commands differ (31.25% match) | 11 of 16 commands differ (31.25% match) |
| `bdec-mpeg1-non-intra` | 3 of 16 commands differ (81.25% match) | 3 of 16 commands differ (81.25% match) |
| `bdec-non-intra` | 41 of 80 commands differ (48.75% match) | 41 of 80 commands differ (48.75% match) |
| `bdec-non-intra-big` | 31 of 80 commands differ (61.25% match) | 31 of 80 commands differ (61.25% match) |
| `bdec-range` | ✓ all 296 commands | ✓ all 296 commands |
| `chains` | 16 of 176 commands differ (90.91% match) | 16 of 176 commands differ (90.91% match) |
| `csc` | ✓ all 24 commands | ✓ all 24 commands |
| `fdec` | ✓ all 64 commands | ✓ all 64 commands |
| `idec` | 10 of 20 commands differ (50.00% match) | 10 of 20 commands differ (50.00% match) |
| `vdec` | ✓ all 350 commands | ✓ all 350 commands |

## VIF

Measures UNPACK formats and modes, VIF codes, starting VU1, DMA chains, the MFIFO.

| Suite | Software | JIT + Vulkan |
|---|---|---|
| `chains` | ✓ all 18 tests | ✓ all 18 tests |
| `codes` | ✓ all 19 tests | ✓ all 19 tests |
| `cycles` | ✓ all 40 tests | ✓ all 40 tests |
| `fill` | 2 of 52 tests differ (96.15% match) | 2 of 52 tests differ (96.15% match) |
| `formats` | ✓ all 52 tests | ✓ all 52 tests |
| `games` | ✓ all 99 tests | ✓ all 99 tests |
| `mfifo` | ✓ all 12 tests | ✓ all 12 tests |
| `modes` | ✓ all 56 tests | ✓ all 56 tests |
| `programs` | ✓ all 10 tests | ✓ all 10 tests |
| `vif0` | ✓ all 17 tests | ✓ all 17 tests |

## IOP

Measures SIO2 (pad, memory card), CDVD S commands and reads, the SPU2's voices, mixing, reverb, IRQ and AutoDMA.

| Suite | Software | JIT + Vulkan |
|---|---|---|
| `autodma` | ✓ all 19 tests | ✓ all 19 tests |
| `card` | ✓ all 14 tests | ✓ all 14 tests |
| `core1` | ✓ all 7 tests | ✓ all 7 tests |
| `disc` | not run | not run |
| `drive` | ✓ all 12 tests | ✓ all 12 tests |
| `dvd` | not run | not run |
| `irq` | ✓ all 39 tests | ✓ all 39 tests |
| `pad` | ✓ all 52 tests | ✓ all 52 tests |
| `spu` | ✓ all 71 tests | ✓ all 71 tests |
| `spu-games` | ✓ all 56 tests | ✓ all 56 tests |
| `toc` | not run | not run |

## Checked by hand

These print what they find and keep no answers, so they're compared by reading their output beside the emulator's (`tests/hardware/README.md`).

| Probe | Measures |
|---|---|
| `scripts/ee-probe` | PRId, FCR0, INT0's and INT1's delays, unnamed registers, scratchpad transfers, how long a DMAC access waits |
| `scripts/gif-probe` | the GIF's arbitration when PATH3 stops mid-IMAGE |
| `scripts/vif-probe` | what VIF1 takes of a DMA tag with TTE, mid-UNPACK |
