#pragma once

#include "bus/bus.h"
#include "common/types.h"
#include "ee/ee.h"
#include "ee/ee_dmac.h"
#include "ee/ee_intc.h"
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
#include <span>

inline constexpr std::size_t ps2_ram_size = 32 * 1024 * 1024;
inline constexpr std::size_t ps2_rom_size = 4 * 1024 * 1024;
inline constexpr u32 ps2_rom_base = 0x1FC00000;
inline constexpr std::size_t ps2_iop_ram_size = 2 * 1024 * 1024;
inline constexpr u32 ps2_iop_ram_on_ee = 0x1C000000;

// How a PS2's devices are spread over threads. Both run the same machine and give the same
// results on every run, but results differ between layouts, since crossing domains takes time.
enum class Ps2Layout {
    OneDomain, // Everything on one thread.
    IopThread, // The IOP and its devices on a thread of their own.
    Threads,   // The IOP, VU1 with VIF1 and the GIF, and the GS, each on a thread of its own.
};

// A running stock PS2. The references stay valid for the life of `machine`.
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
};

// `bios` is copied to the start of the ROM, and may be empty. It must fit in ps2_rom_size.
Ps2 make_ps2(std::span<const u8> bios = {}, Ps2Layout layout = Ps2Layout::OneDomain);
