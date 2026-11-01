#pragma once

#include "bus/bus.h"
#include "common/types.h"

#include <array>
#include <cstddef>

// The sound processor's registers, and nothing behind them yet: writes read back, no voice ever
// plays, and both cores always say they're ready for DMA.
class Spu2 : public IoDevice {
public:
    static constexpr u32 base_address = 0x1F900000;
    static constexpr u32 mapped_size = 0x1000;

    u128 read(u32 address, unsigned bytes) override;
    void write(u32 address, unsigned bytes, u128 value) override;

private:
    static constexpr std::size_t halfword_count = mapped_size / 2;

    std::array<u16, halfword_count> registers_{};
};
