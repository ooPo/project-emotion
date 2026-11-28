# History

Designs and plans whose work is done, or that later documents replaced. Each is kept as it was
written, with its measurements, because the reasons for what was built are in them; none
describes the code as it is now. For that, see [architecture.md](../architecture.md),
[layers.md](../layers.md), [speed.md](../speed.md) and [plan.md](../plan.md).

| Written | Document | What it was for | What came of it |
|---|---|---|---|
| Throughout | [milestones.md](milestones.md) | The plan's milestones, M0 to M11, with their lists and the measurements written into them | All but the open items in [plan.md](../plan.md) are done |
| After M7 | [starting-over.md](starting-over.md) | The PS2 as a network of units and links, in place of domains in lockstep | M8's clock ([architecture.md](../architecture.md#m8s-clock-as-built)) |
| During M9 | [decoupling.md](decoupling.md) | Letting the EE run ahead of the other domains, by promises or by speculation | The GS's promise was built (the quiet flag); the graphics domain's was built, found no faster and left out |
| During M9 | [graphics-domain.md](graphics-domain.md) | Where VIF1's, VU1's and the GIF's time goes, before splitting or speeding up their domain | No single change worth more than a fifth; the timed lower instructions were compiled, the GIF stayed where it was |
| 2026-11-17 | [rethinking-time.md](rethinking-time.md) | What the clock limits, whether threads are worth keeping, and the EE's timing measured on the console | The EE's timing model; [layers.md](../layers.md) replaced its plan the next day |
| 2026-11-25 | [realtime.md](realtime.md) | The heaviest scenes at the console's speed in the exact machines, each step bounded first | Drawing without waiting, VU1's programs compiled whole; then no single lever left, which led to the realtime machine ([speed.md](../speed.md)) |
| 2026-11-06 to 2026-11-28 | [gs-notebook.md](gs-notebook.md) | The GS's hardware page while its rules were being found: each with how it was measured, what failed first and what it did to the scores | The rules, stated once each, in [hardware/gs-hardware.md](../hardware/gs-hardware.md) |
| 2026-11-17 | [ee-cost-model.md](ee-cost-model.md) | An estimate, scene by scene, of what the EE's caches, dual issue and latencies would cost games, from an instrument since removed | The reference's measured timing replaced it; scenes haven't been measured again with that |
