#include "iop/iop_registers.h"

namespace {

bool in_intc(u32 address) {
    return address >= IopIntc::stat_address && address <= IopIntc::ctrl_address + 3;
}

} // namespace

u128 IopRegisters::read(u32 address, unsigned bytes) {
    const u32 aligned = address & ~3u;
    u128 value{};

    if (in_intc(address)) {
        value.words[0] = intc_.read(aligned);
    } else if (IopDmac::contains(address)) {
        value.words[0] = dmac_.read(aligned);
    } else if (IopTimers::contains(address)) {
        value.words[0] = timers_.read(aligned);
    } else if (warned_(address)) {
        logging::warn("iop", "unknown {}-byte register read at {:#010x}", bytes, address);
    }

    value.words[0] >>= (address & 3) * 8;
    return value;
}

void IopRegisters::write(u32 address, unsigned bytes, u128 value) {
    const u32 aligned = address & ~3u;
    const u32 shift = (address & 3) * 8;
    const u32 written = value.words[0] << shift;
    const u32 mask = bytes >= 4 ? 0xFFFFFFFF : ((1u << (bytes * 8)) - 1) << shift;

    if (in_intc(address)) {
        intc_.write(aligned, written);
    } else if (IopDmac::contains(address)) {
        dmac_.write(aligned, written, mask);
    } else if (IopTimers::contains(address)) {
        timers_.write(aligned, written);
    } else if (warned_(address)) {
        logging::warn("iop", "unknown {}-byte register write at {:#010x}", bytes, address);
    }
}
