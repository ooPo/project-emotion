#pragma once

#include "bus/bus.h"
#include "common/state_archive.h"
#include "common/types.h"

#include <functional>

// The IOP's interrupt controller. Requests latch in I_STAT, and the CPU's one interrupt line is
// asserted while I_CTRL is on and a latched request is unmasked.
class IopIntc {
public:
    void serialize(StateArchive& archive) { archive(stat_, mask_, ctrl_); }

    static constexpr u32 stat_address = 0x1F801070;
    static constexpr u32 mask_address = 0x1F801074;
    static constexpr u32 ctrl_address = 0x1F801078;

    // Request numbers, from ps2tek.
    static constexpr u32 vblank_start = 0;
    static constexpr u32 cdvd = 2;
    static constexpr u32 dma = 3;
    static constexpr u32 timer0 = 4;
    static constexpr u32 spu2 = 9;
    static constexpr u32 vblank_end = 11;
    static constexpr u32 timer3 = 14;
    static constexpr u32 sio2 = 17;

    void raise(u32 request);

    u32 read(u32 address);
    void write(u32 address, u32 value);

    std::function<void(bool)> on_interrupt;

private:
    void update();

    u32 stat_ = 0;
    u32 mask_ = 0;
    u32 ctrl_ = 0;
};
