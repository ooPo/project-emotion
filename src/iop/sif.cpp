#include "iop/sif.h"

#include <algorithm>
#include <iterator>

namespace {

constexpr u32 reg_ms_com = 0x00;
constexpr u32 reg_sm_com = 0x10;
constexpr u32 reg_ms_flag = 0x20;
constexpr u32 reg_sm_flag = 0x30;
constexpr u32 reg_control = 0x40;

} // namespace

u32 Sif::read(u32 offset) const {
    switch (offset) {
    case reg_ms_com: return registers_.ms_com;
    case reg_sm_com: return registers_.sm_com;
    case reg_ms_flag: return registers_.ms_flag;
    case reg_sm_flag: return registers_.sm_flag;
    case reg_control: return registers_.control;
    default: return 0;
    }
}

// Each flag register is set by one side and cleared by the other.
void Sif::apply(Registers& registers, const Write& write) {
    switch (write.offset) {
    case reg_ms_com:
        if (write.from_ee) {
            registers.ms_com = write.value;
        }
        break;
    case reg_sm_com:
        if (!write.from_ee) {
            registers.sm_com = write.value;
        }
        break;
    case reg_ms_flag:
        registers.ms_flag =
            write.from_ee ? registers.ms_flag | write.value : registers.ms_flag & ~write.value;
        break;
    case reg_sm_flag:
        registers.sm_flag =
            write.from_ee ? registers.sm_flag & ~write.value : registers.sm_flag | write.value;
        break;
    case reg_control: registers.control = write.value; break;
    default: break;
    }
}

void Sif::record(Write write) {
    apply(registers_, write);
    if (journaling_) {
        write.time = scheduler_ != nullptr ? scheduler_->now() : 0;
        journal_.push_back(write);
    }
}

void Sif::write_from_ee(u32 offset, u32 value) {
    record({true, offset, value});
}

void Sif::write_from_iop(u32 offset, u32 value) {
    record({false, offset, value});
}

void Sif::reconcile(Sif& ee_copy, Sif& iop_copy) {
    Registers registers = ee_copy.at_boundary_;

    // Each journal is already in time order, so merging them keeps it.
    std::vector<Write> writes;
    writes.reserve(ee_copy.journal_.size() + iop_copy.journal_.size());
    std::ranges::merge(ee_copy.journal_, iop_copy.journal_, std::back_inserter(writes),
                       [](const Write& a, const Write& b) { return a.time < b.time; });
    for (const Write& write : writes) {
        apply(registers, write);
    }

    for (Sif* copy : {&ee_copy, &iop_copy}) {
        copy->registers_ = registers;
        copy->at_boundary_ = registers;
        copy->journal_.clear();
    }
}

u128 SifIopPort::read(u32 address, unsigned) {
    u128 value{};
    value.words[0] = sif_.read(address - Sif::iop_base);
    return value;
}

void SifIopPort::write(u32 address, unsigned, u128 value) {
    sif_.write_from_iop(address - Sif::iop_base, value.words[0]);
}
