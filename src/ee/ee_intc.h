#pragma once

#include "bus/bus.h"
#include "common/log.h"
#include "common/state_archive.h"
#include "common/types.h"

#include <functional>

// The interrupt controller. Requests latch in I_STAT, and INT0 is asserted while a latched request
// is unmasked.
class EeIntc : public IoDevice {
public:
    void serialize(StateArchive& archive) { archive(stat_, mask_); }

    static constexpr u32 stat_address = 0x1000F000;
    static constexpr u32 mask_address = 0x1000F010;

    // Request numbers, from the EE User's Manual.
    static constexpr u32 gs = 0;
    static constexpr u32 sbus = 1;
    static constexpr u32 vblank_start = 2;
    static constexpr u32 vblank_end = 3;
    static constexpr u32 vif0 = 4;
    static constexpr u32 vif1 = 5;
    static constexpr u32 vu0 = 6;
    static constexpr u32 vu1 = 7;
    static constexpr u32 ipu = 8;
    static constexpr u32 timer0 = 9;
    static constexpr u32 sfifo = 13;
    static constexpr u32 vu0_watchdog = 14;

    void raise(u32 request);

    u128 read(u32 address, unsigned bytes) override;
    void write(u32 address, unsigned bytes, u128 value) override;

    std::function<void(bool)> on_int0;

private:
    void update();

    u32 stat_ = 0;
    u32 mask_ = 0;
    logging::FirstSeen warned_;
};
