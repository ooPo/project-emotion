#include "iop/spu2.h"

namespace {

constexpr u32 core0_status = 0x344;
constexpr u32 core1_status = 0x744;

constexpr u16 status_dma_request = 1u << 7;

} // namespace

u128 Spu2::read(u32 address, unsigned bytes) {
    const u32 offset = address - base_address;
    u128 value{};

    if (offset == core0_status || offset == core1_status) {
        value.words[0] = status_dma_request;
        return value;
    }

    value.words[0] = registers_[offset / 2];
    if (bytes == 4) {
        value.words[0] |= u32{registers_[offset / 2 + 1]} << 16;
    }
    return value;
}

void Spu2::write(u32 address, unsigned bytes, u128 value) {
    const u32 offset = address - base_address;

    registers_[offset / 2] = static_cast<u16>(value.words[0]);
    if (bytes == 4) {
        registers_[offset / 2 + 1] = static_cast<u16>(value.words[0] >> 16);
    }
}
