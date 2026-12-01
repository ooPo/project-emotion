# PCSX2 beside the console

What an established emulator does on this project's console suites: PCSX2 2.8.2, run on
2026-12-02, each suite scored against the PS2's kept answers exactly as this emulator's are in
[accuracy-status.md](../accuracy-status.md). It replaces a reading of some of PCSX2's source
([README.md](README.md#what-was-looked-for-elsewhere)) with a measurement, for the GS and the
vector units. It says which findings of [for-emulator-authors.md](for-emulator-authors.md) are
news to PCSX2 and which it already has, and where it's closer to the console than this
emulator is.

## How

The console's suites are small programs that read commands from `host:` and write what they
saw back. The same programs, the ELFs the console ran, were started in PCSX2 with `-elf`, on a
virtual display, with its own host filesystem serving the commands; its answer went through the
probe script's own comparison (`experiments/2026-12-02/pcsx2/run_suites.py`, with the scores in
`results/` beside it). A suite takes about two seconds.

What to hold against the numbers:

- **PCSX2 as it ships,** with its defaults, which favour speed: its speed hacks on, its
  hardware renderer's blending "basic". Blending set to its most accurate changed no suite by
  a point.
- **A share is of all a suite's pixels,** the undrawn ones around each primitive among them,
  which any emulator gets right: a suite of triangles in cells at 90% has a good deal more
  than a tenth of its drawn pixels wrong. The grid suites (`stq-grid`, `lod-grid`) draw every
  pixel.
- **Its Vulkan renderer isn't meant to be exact,** and in a quarter of the suites it differs
  in most of the frame. Why wasn't looked into, and nothing is concluded from that column
  beyond that the software renderer is the one to compare with.
- **The IPU's suites don't say anything yet:** see the end.
- **One version, one day, nobody at PCSX2 asked.** A difference here is a place to look, not
  a fault found in it.

## The GS, in short

Of 141 suites of drawing:

| | Match the console fully | 99% or more | 90% or more |
|---|--:|--:|--:|
| This emulator | 92 | 141 | 141 |
| PCSX2, software renderer | 20 | 44 | 109 |
| PCSX2, Vulkan renderer | 3 | 20 | 58 |

**What PCSX2's software renderer already has,** every pixel of the suite: which pixels a
triangle and a sprite cover (`flat-triangles`, `sprites`), lines' coverage (`lines`,
`lines-2`), alpha blending in every mode (`blending`, `blend-fix`), the alpha and depth tests
(`alpha-tests`, `depth-tests`, the `game-tests`), frame masks, every texture format
(`texture-formats`, `game-textures`), frames and Z buffers in each other's formats
(`z-formats`), fog's blend on flat colour (`flat-fog`: so 256 − F, rounded once), and
bilinear filtering's two cuts (`bilinear-random-texels`).

**The findings, measured:**

| Finding | Suites | PCSX2, software | So |
|---|---|---|---|
| 1/Q from a table of 128 lines; S, T and Q on one exponent | `stq-grid` and five neighbours | 13% to 90% | Not in PCSX2 |
| The level of detail from a table, once for 4 pixels by 2 | `lod-grid`, `lod-ramps`, `lod-edges` | 36% to 89% | Not in PCSX2 |
| Bilinear filtering across, cut, then down | `bilinear-random-texels` | All | Already there |
| Textures under 8 texels filtering past their edge | `small-texture-edges` | 64%, 66% | Not in PCSX2 |
| Gouraud colour in blocks | the ramp suites, `gouraud-triangles` | 73% to 98% | Not in PCSX2 |
| Depth in groups, the setup reciprocal | the `z-` ramp suites, `depth-ramps` | 77% to all of one | Not in PCSX2 |
| A sprite's texels just short of a boundary | `unit-sprites`, `long-sprites` | 80%, 97% | Not in PCSX2 |
| Fog weighing FOGCOL by 256 − F | `flat-fog`; `fog` | All; 97% | The blend is there; a triangle's fog steps as its colour does |
| ZTE off writes no Z; a Z-format frame's layout | `depth-tests`, `z-formats` | All | Already there |
| A PSMCT16 frame folding a 24- or 32-bit Z buffer | `z-under-16-bit-frames` and two more | 88% to 99% | Partly, or by another rule |
| AA1 | `antialiased`, `antialiased-2`, `z-antialiased-2` | 99.92%, 98.76%, 99.98% | Close, as here; see below |
| Dithering on flat colour | `flat-dithering`; `dithering` | 48%; 99% | Differs on flat sprites, by what wasn't looked into |

**Where PCSX2 is closer to the console than this emulator:**

- `antialiased`: 108 pixels off against this emulator's 383. Its edge coverage, in that
  suite's triangles and lines, was nearer a PS2's than the rule on this project's GS page.
  *Read the same day, and taken:* which pixels make a triangle's fringe is now PCSX2's choice
  here too, and the three antialiasing suites went from 383, 675 and 0 pixels off to 145, 491
  and 0, where PCSX2 has 108, 1,632 and 27
  ([gs-hardware.md](gs-hardware.md#antialiasing)). The scores in the tables below are from
  before that.
- `lines-2`: every pixel, where this emulator has one wrong, on a diamond's edge.

## The vector units

All of it is the same code in either renderer. This emulator matches 31 of the 51 suites
fully and PCSX2 24.

- **Already in PCSX2:** Q's latencies, P's latency for most of the EFU, the random numbers,
  and the flags' four-cycle delay, the case after a wait included (`flags-after-wait`, all
  72 programs), which this emulator had wrong until the day before.
- **Not in PCSX2:** the stalls of data hazards as time (`hazards`, `hazards-more`: one case
  in each within 8 cycles of the console's), which it doesn't model by default; XGKICK reading
  its packet as it goes (`xgkick-pace`, 19 of 81); integer loads with several fields
  (`integer-loads`, half).
- **In neither:** the divider's last bit and most of the EFU's (`values-div` and the rest).
- **Where PCSX2 is closer:** `p-eatanxy` and `p-eatanxz`, whose one input's result it gives to
  the bit, where this emulator is 1 and 2 off in the last place. Its EATAN is worth reading
  for too.

## The IPU: not yet

The 29 suites ran, and none matches, but most of that isn't PCSX2's decoding. In the `idct-`
suites every sample read back is zero and IPU_CTRL differs in one bit throughout: the way the
probe takes the IPU's output isn't one PCSX2 serves, so nothing is known of its inverse DCT
from this. One difference is real on its face: FDEC's skips of 33 bits and more, where a PS2
falls 32 short ([ipu-hardware.md](ipu-hardware.md#a-skip-can-fall-32-bits-short)) and PCSX2
skips plainly (`fdec`, 38 of 64). The rest wants the probe looked at beside PCSX2's IPU
before anything is said.

## Not run

The EE's timing and FPU suites print their answers and keep no file, and the IOP's need a pad,
a card and a disc in the machine; neither was tried.

## Every GS suite

"All" is every pixel; "n off" where it's fewer than one in 20,000.

| Suite | This emulator | PCSX2, software | PCSX2, Vulkan |
|---|--:|--:|--:|
| `flat-triangles` | all | all | 99.95% |
| `gouraud-triangles` | 99.98% | 96.35% | 93.55% |
| `sprites` | all | all | all |
| `depth` | 99.99% | 98.71% | 95.04% |
| `ramps` | 6 off | 96.75% | 79.90% |
| `invariance` | all | 97.06% | 93.46% |
| `depth-ramps` | 99.89% | 76.91% | 73.61% |
| `unit-ramps` | all | 79.89% | 79.34% |
| `texture-sprites` | all | 1 off | 99.83% |
| `texture-uv` | all | 6 off | 99.80% |
| `texture-stq` | all | 99.99% | 99.77% |
| `bilinear-sprites` | all | 99.65% | 91.53% |
| `bilinear-uv` | 1 off | 99.94% | 94.35% |
| `bilinear-stq` | all | 99.85% | 93.84% |
| `texture-stq-signs` | all | 99.62% | 99.41% |
| `bilinear-stq-signs` | all | 94.33% | 92.59% |
| `large-sprites` | all | 99.90% | 93.58% |
| `large-bilinear-sprites` | all | 96.49% | 39.59% |
| `long-sprites` | all | 97.35% | 41.83% |
| `long-sprites-whole-steps` | all | 99.00% | 40.00% |
| `long-sprites-st` | all | 98.19% | 41.18% |
| `long-sprites-st-whole-steps` | all | 99.21% | 38.50% |
| `st-triangle-ramps` | all | 98.13% | 38.13% |
| `st-q-ramps` | all | 72.16% | 41.33% |
| `st-q-ramps-floats` | 2 off | 84.70% | 41.86% |
| `stq-grid` | all | 51.72% | 9.33% |
| `stq-grid-entries` | all | 12.91% | 0.65% |
| `stq-grid-lines` | all | 90.48% | 3.59% |
| `stq-grid-lines-2` | all | 90.42% | 3.65% |
| `stq-grid-far` | all | 13.12% | 1.75% |
| `stq-grid-far-nearest` | all | 37.52% | 29.28% |
| `bilinear-random-texels` | all | all | 31.37% |
| `bilinear-random-texels-2` | 3 off | 99.85% | 91.41% |
| `small-texture-edges` | all | 64.12% | 60.85% |
| `small-texture-edges-2` | all | 66.24% | 62.11% |
| `z-step-ramps` | 99.92% | 82.28% | 37.07% |
| `z-step-ramps-2` | 99.94% | 76.82% | 37.52% |
| `z-two-edge-ramps` | 6 off | 87.28% | 43.39% |
| `z-two-edge-ramps-2` | 5 off | 85.12% | 43.80% |
| `blending` | all | all | 43.15% |
| `fog` | 99.99% | 96.93% | 5.47% |
| `alpha-tests` | all | all | 24.32% |
| `dithering` | 3 off | 99.09% | 4.98% |
| `flat-fog` | all | all | 99.73% |
| `flat-dithering` | all | 47.76% | 98.66% |
| `shallow-ramps` | 99.93% | 86.52% | 42.62% |
| `shallow-ramps-3` | 99.94% | 86.83% | 42.93% |
| `vertical-ramps` | 99.95% | 90.23% | 14.55% |
| `slanted-ramps` | all | 90.71% | 59.48% |
| `slanted-vertical-ramps` | 99.96% | 93.76% | 39.81% |
| `diagonal-ramps` | 99.94% | 92.21% | 61.76% |
| `diagonal-ramps-steep` | 99.94% | 92.08% | 61.74% |
| `left-slanted-ramps` | all | 92.59% | 67.72% |
| `bent-left-ramps` | all | 92.93% | 77.95% |
| `low-right-ramps` | all | 91.97% | 65.04% |
| `left-slanted-ramps-3` | 99.97% | 92.96% | 67.84% |
| `bent-left-ramps-3` | 99.99% | 93.04% | 78.16% |
| `left-slanted-ramps-far` | all | 93.32% | 73.58% |
| `bent-left-ramps-far` | all | 92.79% | 75.12% |
| `slanted-ramps-down` | 99.92% | 94.14% | 67.79% |
| `bent-left-ramps-down` | 99.96% | 91.96% | 77.96% |
| `low-right-ramps-down` | 99.71% | 93.53% | 65.11% |
| `slanted-ramps-down-2` | 99.71% | 94.08% | 67.79% |
| `slanted-ramps-down-4` | 99.92% | 94.22% | 67.81% |
| `slanted-ramps-down-8` | 99.94% | 94.15% | 67.81% |
| `slanted-ramps-up-1` | 99.98% | 91.60% | 67.73% |
| `slanted-ramps-up-4` | 99.96% | 91.59% | 67.77% |
| `edge-slope-ramps` | all | 88.79% | 68.11% |
| `edge-slope-ramps-down` | 99.91% | 91.80% | 67.99% |
| `edge-slope-ramps-up` | all | 89.08% | 67.97% |
| `half-ramps` | all | 72.54% | 41.32% |
| `primitive-kinds` | 99.99% | 98.18% | 96.38% |
| `context-2` | 99.99% | 96.48% | 93.24% |
| `frame-24` | 8 off | 98.39% | 3.15% |
| `region-clamp` | all | 3 off | 99.62% |
| `region-repeat` | all | 99.98% | 98.52% |
| `lines` | all | all | 99.88% |
| `lines-2` | 1 off | all | 99.84% |
| `gouraud-lines` | 99.93% | 97.14% | 94.83% |
| `steep-gouraud-lines` | 99.99% | 98.77% | 97.43% |
| `marked-mipmaps` | all | 98.37% | 98.16% |
| `marked-bilinear-mipmaps` | all | 98.01% | 97.28% |
| `texture-formats` | all | all | all |
| `odd-textures` | 99.22% | 94.06% | 94.06% |
| `depth-tests` | all | all | 34.78% |
| `frame-masks` | all | all | 19.67% |
| `blend-fix` | all | all | 1.60% |
| `antialiased` | 99.71% | 99.92% | 5.10% |
| `z-formats` | all | all | 71.94% |
| `texture-functions` | 2 off | 98.50% | 97.25% |
| `uv-ramps` | all | 99.36% | 99.19% |
| `st-ramps` | all | 99.89% | 99.72% |
| `lod-grid` | all | 48.90% | 52.58% |
| `lod-grid-2` | all | 48.93% | 57.79% |
| `lod-edges` | all | 88.54% | 88.53% |
| `lod-edges-down` | all | 84.26% | 84.67% |
| `lod-ramps` | all | 54.43% | 54.94% |
| `lod-ramps-down` | all | 36.05% | 36.92% |
| `q-ramps` | all | 97.62% | 97.49% |
| `unit-sprites` | all | 80.30% | 80.30% |
| `bottom-left-ramps` | all | 89.73% | 63.21% |
| `bottom-left-ramps-down` | 99.88% | 91.52% | 63.05% |
| `bottom-left-ramps-vertical` | all | 98.10% | 63.69% |
| `game-primitives` | 99.64% | 98.35% | 9.06% |
| `game-tests` | all | all | 30.84% |
| `game-filters` | all | 99.66% | 99.11% |
| `game-textures` | all | all | all |
| `game-buffers` | all | 99.61% | 87.09% |
| `z-under-16-bit-frames` | all | 99.22% | 98.83% |
| `z-under-16-bit-frames-2` | all | 94.14% | 97.66% |
| `game-leftovers` | all | all | 84.14% |
| `z-under-16-bit-frames-3` | all | 88.28% | 90.62% |
| `reciprocal-sweep` | 99.91% | 93.35% | 76.80% |
| `reciprocal-sweep-2` | 99.95% | 93.37% | 76.79% |
| `antialiased-2` | 99.49% | 98.75% | 96.66% |
| `game-primitives-2` | 99.99% | 98.75% | 4.71% |
| `game-tests-2` | all | all | 39.44% |
| `game-filters-2` | all | 99.99% | 99.81% |
| `game-buffers-2` | all | 99.61% | 98.44% |
| `game-leftovers-2` | all | all | 28.59% |
| `game-tests-3` | all | all | 74.75% |
| `z-unit-ramps` | all | 93.93% | 93.90% |
| `z-ramps` | 99.97% | 98.87% | 98.83% |
| `z-shallow-ramps` | all | 89.02% | 88.86% |
| `z-shallow-ramps-3` | all | 88.77% | 88.61% |
| `z-vertical-ramps` | all | 90.48% | 90.48% |
| `z-slanted-ramps` | all | 92.41% | 92.40% |
| `z-left-slanted-ramps` | all | 93.99% | 93.98% |
| `z-bent-left-ramps` | all | 94.83% | 94.79% |
| `z-slanted-ramps-down` | all | 95.32% | 95.31% |
| `z-edge-slope-ramps-down` | 99.98% | 95.05% | 94.99% |
| `z-edge-slope-ramps-up` | all | 92.12% | 93.08% |
| `z-gouraud-triangles` | 3 off | 99.77% | 99.58% |
| `z-invariance` | all | 99.77% | 99.59% |
| `z-half-ramps` | all | 87.78% | 87.62% |
| `z-bottom-left-ramps` | all | 94.31% | 94.31% |
| `z-bottom-left-ramps-down` | 99.92% | 92.73% | 92.71% |
| `z-bottom-left-ramps-vertical` | all | all | 99.98% |
| `z-reciprocal-sweep` | all | 97.53% | 97.49% |
| `z-reciprocal-sweep-2` | all | 97.24% | 97.19% |
| `z-antialiased-2` | all | 99.98% | 99.83% |

## Every VU suite

Cases, gaps or programs that match the console, of each suite's count.

| Suite | This emulator | PCSX2 | Of |
|---|--:|--:|---|
| `q-div` | 16 | 16 | 16 gaps |
| `q-sqrt` | 16 | 16 | 16 gaps |
| `q-rsqrt` | 16 | 16 | 16 gaps |
| `p-esadd` | 64 | 64 | 64 gaps |
| `p-ersadd` | 64 | 17 | 64 gaps |
| `p-eleng` | 64 | 64 | 64 gaps |
| `p-erleng` | 64 | 64 | 64 gaps |
| `p-esum` | 64 | 64 | 64 gaps |
| `p-esqrt` | 64 | 64 | 64 gaps |
| `p-ersqrt` | 64 | 64 | 64 gaps |
| `p-ercpr` | 64 | 64 | 64 gaps |
| `p-esin` | 64 | 28 | 64 gaps |
| `p-eatan` | 53 | 53 | 64 gaps |
| `p-eexp` | 43 | 43 | 64 gaps |
| `p-eatanxy` | 53 | 64 | 64 gaps |
| `p-eatanxz` | 53 | 64 | 64 gaps |
| `flags-mac` | 16 | 16 | 16 gaps |
| `flags-status` | 16 | 16 | 16 gaps |
| `flags-clipping` | 16 | 16 | 16 gaps |
| `hazards` | 18 | 1 | 18 cases within 8 cycles |
| `hazards-more` | 26 | 1 | 26 cases within 8 cycles |
| `flags-after-wait` | 72 | 72 | 72 cases |
| `random` | 4 | 4 | 4 cases |
| `integer-loads` | 48 | 24 | 48 cases |
| `integer-loads-2` | 120 | 56 | 120 cases |
| `xgkick-pace` | 81 | 19 | 81 cases |
| `vu0-q-div` | 16 | 16 | 16 gaps |
| `vu0-q-sqrt` | 16 | 16 | 16 gaps |
| `vu0-q-rsqrt` | 16 | 16 | 16 gaps |
| `vu0-flags-mac` | 16 | 16 | 16 gaps |
| `vu0-flags-status` | 16 | 14 | 16 gaps |
| `vu0-flags-clipping` | 16 | 16 | 16 gaps |
| `vu0-hazards` | 11 | 1 | 18 cases within 8 cycles |
| `vu0-hazards-more` | 10 | 1 | 26 cases within 8 cycles |
| `vu0-random` | 4 | 4 | 4 cases |
| `values-esadd` | 4 | 4 | 4 cases |
| `values-ersadd` | 0 | 0 | 4 cases |
| `values-eleng` | 0 | 0 | 4 cases |
| `values-erleng` | 0 | 0 | 4 cases |
| `values-esum` | 4 | 0 | 4 cases |
| `values-esqrt` | 0 | 0 | 4 cases |
| `values-ersqrt` | 0 | 0 | 4 cases |
| `values-ercpr` | 0 | 0 | 4 cases |
| `values-esin` | 3 | 0 | 4 cases |
| `values-eatan` | 0 | 0 | 4 cases |
| `values-eexp` | 0 | 0 | 4 cases |
| `values-eatanxy` | 0 | 0 | 4 cases |
| `values-eatanxz` | 0 | 0 | 4 cases |
| `values-div` | 0 | 0 | 4 cases |
| `values-sqrt` | 0 | 0 | 4 cases |
| `values-rsqrt` | 0 | 0 | 4 cases |
