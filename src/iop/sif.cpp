#include "iop/sif.h"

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
void Sif::write(bool from_ee, u32 offset, u32 value) {
    switch (offset) {
    case reg_ms_com:
        if (from_ee) {
            registers_.ms_com = value;
        }
        break;
    case reg_sm_com:
        if (!from_ee) {
            registers_.sm_com = value;
        }
        break;
    case reg_ms_flag:
        registers_.ms_flag = from_ee ? registers_.ms_flag | value : registers_.ms_flag & ~value;
        break;
    case reg_sm_flag:
        registers_.sm_flag = from_ee ? registers_.sm_flag & ~value : registers_.sm_flag | value;
        break;
    case reg_control: registers_.control = value; break;
    default: break;
    }
}

void Sif::write_from_ee(u32 offset, u32 value) {
    write(true, offset, value);
}

void Sif::write_from_iop(u32 offset, u32 value) {
    write(false, offset, value);
}

u128 SifEePort::read(u32 address, unsigned) {
    u128 value{};
    value.words[0] = sif_.read(address - Sif::ee_base);
    return value;
}

void SifEePort::write(u32 address, unsigned, u128 value) {
    sif_.write_from_ee(address - Sif::ee_base, value.words[0]);
}

u128 SifIopPort::read(u32 address, unsigned) {
    u128 value{};
    value.words[0] = sif_.read(address - Sif::iop_base);
    return value;
}

void SifIopPort::write(u32 address, unsigned, u128 value) {
    sif_.write_from_iop(address - Sif::iop_base, value.words[0]);
}
