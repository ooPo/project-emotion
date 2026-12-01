#pragma once

#include "bus/bus.h"
#include "common/types.h"
#include "ee/ee.h"
#include "ee/ee_dmac.h"
#include "ee/ee_intc.h"
#include "ee/ee_interrupt_delay.h"
#include "ee/ee_system_registers.h"
#include "ee/ee_timers.h"
#include "gif/gif.h"
#include "gs/gs.h"
#include "iop/cdvd.h"
#include "iop/iop.h"
#include "iop/iop_registers.h"
#include "iop/sif.h"
#include "iop/sio2.h"
#include "iop/spu2.h"
#include "ipu/ipu.h"
#include "machine/machine.h"
#include "vif/vif.h"
#include "vu/vector_unit.h"
#include "vu/vu_core.h"

#include <cstddef>
#include <optional>
#include <span>
#include <string_view>

inline constexpr std::size_t ps2_ram_size = 32 * 1024 * 1024;
inline constexpr std::size_t ps2_rom_size = 4 * 1024 * 1024;
inline constexpr u32 ps2_rom_base = 0x1FC00000;
inline constexpr std::size_t ps2_iop_ram_size = 2 * 1024 * 1024;
inline constexpr u32 ps2_iop_ram_on_ee = 0x1C000000;

// A running stock PS2. The references stay valid for the life of `machine`.
class Overlap;

struct Ps2 {
    Machine machine;
    Bus& bus;
    Memory& ram;
    Ee& ee;
    EeIntc& intc;
    EeTimers& timers;
    EeDmac& dmac;
    Gif& gif;
    Gs& gs;
    VectorUnits& vector_units;
    VuCore& vu0_core;
    VuCore& vu1_core;
    Vif& vif0;
    Vif& vif1;
    Scheduler&
        iop_scheduler; // Where events for the IOP's devices belong, such as scripted presses.
    Bus& iop_bus;
    Iop& iop;
    IopIntc& iop_intc;
    IopDmac& iop_dmac;
    IopTimers& iop_timers;
    Sio2& sio2;
    Cdvd& cdvd;
    Spu2& spu2;
    Ipu& ipu;
    Overlap* overlap; // The realtime machine's to take (machine/overlap.h); none in one domain
};

// How the machine's devices are grouped in time; see docs/layers.md.
enum class Ps2Layout {
    // Four domains, the EE's, the IOP's, the graphics side and the GS, kept in step by a clock
    // with a lookahead. They run on as many threads as Machine::set_threads() gives them, each
    // number giving the same results. The playable emulator's.
    Domains,
    // Two domains on one thread: the IOP's, and the EE's with every other device, in which
    // everything happens at its own time. The IOP never runs past the EE; what the EE does on the
    // IOP's side happens with the IOP standing at the EE's time, and what the IOP sends the EE
    // arrives `reference_latency` later. So a run depends only on the guest, never on how its
    // processes take turns. The reference's (docs/layers.md).
    Reference,
};

// How long what the IOP sends the EE takes to arrive in the reference: SIF0's data, and the
// flags and interrupts it raises there. scripts/sif-probe's round trips come out the same for
// any latency up to about 1,000 EE cycles, since the IOP runs up to this far behind the EE; less
// costs the reference speed (docs/hardware/iop-hardware.md, "Round trips from the EE").
inline constexpr Tick reference_latency = 512 * ticks_per_ee_cycle;

// The devices, wired in `layout`, with an EE interpreter charging a cycle an instruction and its
// measured waits, and the VUs interpreted: the parts the two machines below are made of, and what
// tests of one device run on. `bios` is copied to the start of the ROM, and may be empty. It must
// fit in ps2_rom_size. `lookahead` is the clock's, with Ps2Layout::Domains; see
// MachineBuilder::default_window. The reference's is reference_latency.
Ps2 make_ps2(std::span<const u8> bios = {}, Tick lookahead = MachineBuilder::default_window,
             Ps2Layout layout = Ps2Layout::Domains);

// The reference (docs/layers.md), whole: Ps2Layout::Reference on one thread, the EE interpreter
// charging by ee_timing.h, the VUs interpreted with exact floats, and drawing on the CPU. It takes
// no settings, so that whatever makes one gets the same machine. Exact floats are a setting of
// the whole process (use_exact_vu_floats()), which this turns on.
Ps2 make_reference(std::span<const u8> bios = {});

// How finely the machine runs (docs/granularity.md): how many steps each unit takes an event,
// which isn't measured hardware timing. The defaults are the reference's grain. The playable
// machine takes coarser steps that keep its work exact and change only when things happen, as its
// rule allows (layers.md), held to the reference by outcomes; realtime coarser still, as licences.
struct Granularity {
    u32 vif1_words = 32;                // VIF1's words an event
    bool vu1_catch_up_each_word = true; // Or once a VIF1 event, which isn't exact
    u32 vu1_burst_cycles = 128;         // The most cycles VU1 runs a burst
    u32 path1_quadwords = 8;            // PATH1's quadwords to the GIF an event
    u32 gif_quadwords = 16;             // The GIF's quadwords an event
    u32 dmac_quadwords = 16;            // A DMA channel's quadwords an event
};

// The playable emulator's choices. Each departs from the defaults only to check something.
struct PlayableSettings {
    // Which units are compiled; the rest are interpreted.
    bool jit_ee = true;
    bool jit_vu0 = true;
    bool jit_vu1 = true;
    bool unit_costs = false;   // The EE's JIT charging a cycle an instruction, to check its work
    bool threaded = true;      // A thread for each domain but the first; results don't depend on it
    bool exact_floats = false; // The VUs' floats as the reference does them, rather than by SIMD
    Tick lookahead = MachineBuilder::default_window;
    u64 cut_steps = 0; // A seed for cutting the domains' steps at random (Clock::cut_steps())
    // Every step but VU1's catch-up, which would change its work, and the GIF's, which gained
    // nothing (granularity.md, A1).
    Granularity granularity{.vif1_words = 512,
                            .vu1_catch_up_each_word = true,
                            .vu1_burst_cycles = 4096,
                            .path1_quadwords = 64,
                            .gif_quadwords = 16,
                            .dmac_quadwords = 64};
};

// The playable emulator (docs/layers.md): Ps2Layout::Domains with `settings`. It draws on the CPU
// until given a GPU (Gs::use_drawing()), which the program running it has to provide. Sets
// use_exact_vu_floats() for the whole process, as make_reference() does.
Ps2 make_playable(std::span<const u8> bios = {}, const PlayableSettings& settings = {});

// The realtime machine's licences (docs/realtime-mode.md): each a named way it departs from the
// playable machine, on in make_realtime() and nowhere else, bounded before it's built and
// measured for its gain and its divergence once it is.
struct RealtimeLicences {
    // A longer lookahead between domains: in the scenes measured, 1% to 15% faster, each game's
    // pictures per second the same, SotC's frame changed (realtime-mode.md); at 32,768, GT4's
    // race began 15 s early. A lookahead the playable settings already chose, as --lookahead
    // does, stands.
    Tick lookahead = 16384 * ticks_per_ee_cycle;
    // PATH1 straight into the GIF, its packet read whole at the XGKICK (granularity.md, C7, 1).
    bool path1_direct = true;
    // VIF1's UNPACKs in bulk, the DMA's feed untimed (granularity.md, C7, 3).
    bool vif1_bulk_unpack = true;
    // VIF1 and VU1 in spans (granularity.md, C7, stage 4), of this many cycles: SotC 57.4% to
    // 60.7% of real speed, FFX's ruins 121.8% to 126.6%, GT4 as it was, no frame further from
    // the playable machine's. At 4,096 cycles the same; at the lookahead's 16,384 far slower.
    // --licences span=<cycles> takes another length.
    static constexpr u32 span_cycles = 1024;
    u32 vif1_span_cycles = span_cycles;
    // The EE's waiting made cheap (overlap.md): poll loops that ask through a call skipped as
    // the playable machine skips plain ones, and a thread that only spins on system calls not
    // run. Together, SotC 60.6% to about 63.5% of real speed.
    bool call_polls = true;
    bool spinning_threads = true;
    // VU1's outer products with the host's floats, as the rest of its arithmetic is done: 10%
    // off the graphics side in Gran Turismo 4, 15% in FFX's ruins, 8% in Katamari; every
    // scene's frames as they were but SotC's, by 0.000.
    bool fast_outer_products = true;
    // VU1's compiled arithmetic making its flags only where a flag test can read them
    // (use_lazy_vu_flags()): 14% off the graphics side in SotC, 17% in FFX's ruins, 5% in
    // Gran Turismo 4, every scene's frames as they were. What it gives up: the status's
    // sticky bits, which gather only the flags that were made.
    bool lazy_vu_flags = true;
    // A list sent on channel 1 in flight (machine/overlap.h, overlap.md): its end and the GS's
    // FINISH told by rule, as long after its start as the last list's came, and the graphics
    // side and the GS quiet towards the EE meanwhile.
    bool overlap = true;
    // Coarser steps (granularity.md, A1): with the lookahead, SotC 45.5% to 50.5% of real speed,
    // GT4 47.3% to 55.2%, FFX's ruins 96.4% to 103.6%, the frames as before or differing by an
    // unlikeness of 0.000.
    Granularity granularity{.vif1_words = 512,
                            .vu1_catch_up_each_word = false,
                            .vu1_burst_cycles = 4096,
                            .path1_quadwords = 64,
                            .gif_quadwords = 128,
                            .dmac_quadwords = 64};
};

// The licences `list` names and no others, for measuring each alone and with the rest
// (--licences): "lookahead", "path1", "unpack" and "steps" between commas, in any order, or
// "all", or "none", which is the playable machine. Nothing for a name that isn't one.
std::optional<RealtimeLicences> licences_named(std::string_view list);

struct RealtimeSettings {
    PlayableSettings playable;
    RealtimeLicences licences;
};

// The realtime machine: the playable machine with `settings.licences` taken.
Ps2 make_realtime(std::span<const u8> bios = {}, const RealtimeSettings& settings = {});
