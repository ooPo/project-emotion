#include "ee/ee_intc.h"

namespace {

constexpr u32 request_mask = 0x7FFF;

} // namespace

void EeIntc::raise(u32 request) {
    stat_ |= 1u << request;
    update();
}

u128 EeIntc::read(u32 address, unsigned) {
    u128 value{};

    switch (address) {
    case stat_address: value.words[0] = stat_; break;
    case mask_address: value.words[0] = mask_; break;
    default:
        if (warned_(address)) {
            logging::warn("intc", "unknown register read at {:#010x}", address);
        }
        break;
    }
    return value;
}

void EeIntc::write(u32 address, unsigned, u128 value) {
    const u32 written = value.words[0] & request_mask;

    switch (address) {
    case stat_address: stat_ &= ~written; break;
    case mask_address: mask_ ^= written; break;
    default:
        if (warned_(address)) {
            logging::warn("intc", "unknown register write at {:#010x}", address);
        }
        return;
    }
    update();
}

void EeIntc::update() {
    if (on_int0) {
        on_int0((stat_ & mask_) != 0);
    }
}
