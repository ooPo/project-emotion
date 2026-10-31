#pragma once

#include "bus/bus.h"
#include "common/log.h"
#include "common/types.h"
#include "iop/iop_dmac.h"
#include "iop/iop_intc.h"
#include "iop/iop_timers.h"

// The page of IOP registers. The PS1's layout and the PS2's additions interleave in it, so the
// interrupt controller, DMA controller and timers share one device on the bus.
class IopRegisters : public IoDevice {
public:
    static constexpr u32 base_address = 0x1F801000;
    static constexpr u32 mapped_size = 0x1000;

    IopRegisters(IopIntc& intc, IopDmac& dmac, IopTimers& timers)
        : intc_{intc}, dmac_{dmac}, timers_{timers} {}

    u128 read(u32 address, unsigned bytes) override;
    void write(u32 address, unsigned bytes, u128 value) override;

private:
    IopIntc& intc_;
    IopDmac& dmac_;
    IopTimers& timers_;
    logging::FirstSeen warned_;
};
