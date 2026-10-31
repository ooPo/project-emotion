#include "iop/iop_intc.h"

#include <utility>

void IopIntc::raise(u32 request) {
    stat_ |= 1u << request;
    update();
}

u32 IopIntc::read(u32 address) {
    switch (address) {
    case stat_address: return stat_;
    case mask_address: return mask_;
    default: {
        // Reading I_CTRL turns interrupts off, which makes it a one-instruction critical section.
        const u32 previous = std::exchange(ctrl_, 0);
        update();
        return previous;
    }
    }
}

void IopIntc::write(u32 address, u32 value) {
    switch (address) {
    case stat_address: stat_ &= value; break;
    case mask_address: mask_ = value; break;
    default: ctrl_ = value & 1; break;
    }
    update();
}

void IopIntc::update() {
    if (on_interrupt) {
        on_interrupt(ctrl_ != 0 && (stat_ & mask_) != 0);
    }
}
