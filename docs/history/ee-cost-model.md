# What the EE's real timing would cost games

This was a section of `docs/hardware/ee-hardware.md` until 2026-11-28. It's an estimate from an
instrument that has since been removed, kept for its figures; the EE's timing as measured is in
[hardware/ee-hardware.md](../hardware/ee-hardware.md#how-long-its-work-takes).

*Modelled,* before the reference had its timing. This was measured with
`src/ee/ee_cost_model.h`, an instrument that the timing didn't use,
removed on 2026-11-18 once `ee_timing.h` had replaced it (it's in the history before then, with
`scripts/ee-cost-model`). It came before the mixed pairs above: it makes every wait block, so
its misses cost games more than the console's do, which carry on past them. The figures below
overstate misses for that reason; measuring scenes again with the timed interpreter, as the
reference runs, is open. It sends the instructions
the interpreter runs through what the tables above describe: a 16 KB instruction cache and an 8 KB
data cache, both two-way with 64-byte lines; RDRAM's open page; and an in-order scoreboard that
issues two instructions a cycle where they don't depend on each other, with the measured
latencies, a bubble after a jump (two after JR and JALR), and the waits the emulator already
charges. `scripts/ee-cost-model check` held it to `ee_timing`: it comes within 15% of the console
on every test but the uncached-accelerated ones, including dual issue (0.59 against 0.56),
calls (1.30 against 1.28), code that misses the instruction cache (3.07 against 3.06), and store
misses, which fill their line and wait as load misses do, with a dirty line's write-back on top.
It follows CACHE instructions, so FlushCache empties it as it does the console's.

Over each benchmark scene (20 seconds of the game, run through the interpreter), against the
EE's busy cycles as charged now (one an instruction and the measured waits, without the idle
loops the emulator skips):

| Scene | Now | Model | Ratio | Dual issue | Dependencies | Jumps | I-cache misses | D-cache misses, loads and stores |
|---|---|---|---|---|---|---|---|---|
| Sonic | 2.45 G | 2.40 G | 0.98 | -36% | +5% | +8% | +7% | +9% |
| TTT, a fight | 8.51 G | 10.20 G | 1.20 | -26% | +14% | +21% | +2% | +3% |
| FFX, the film | 2.04 G | 2.51 G | 1.23 | -35% | +4% | +7% | +3% | +44% |
| SotC, the opening | 5.87 G | 7.61 G | 1.30 | -23% | +8% | +12% | +7% | +20% |
| FFX, the ruins | 2.52 G | 4.27 G | 1.70 | -29% | +13% | +10% | +6% | +74% |
| GT4, a race | 1.74 G | 3.58 G | 2.06 | -29% | +18% | +11% | +51% | +56% |
| Katamari, the first level | 0.82 G | 1.80 G | 2.19 | -25% | +23% | +10% | +10% | +108% |
| Disgaea, a battle | 1.24 G | 2.80 G | 2.26 | -24% | +13% | +9% | +18% | +128% |

So games' EE code mostly runs too fast here: six of the eight would take a fifth to more than
twice as many cycles on the console. Data cache misses cost most, stores' as much as loads' in
Katamari and Disgaea, and GT4's code misses the instruction cache as much again; dual issue takes
back a quarter to a third everywhere, so it has to come with them. Katamari, GT4, FFX and Disgaea
idle for most of each frame, so on the console their EE would finish its work later, not drop
frames; SotC and TTT spin rather than idle, so their figures say little about frame time.

