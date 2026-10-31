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
    case reg_ms_com: return ms_com_;
    case reg_sm_com: return sm_com_;
    case reg_ms_flag: return ms_flag_;
    case reg_sm_flag: return sm_flag_;
    case reg_control: return control_;
    default: return 0;
    }
}

void Sif::write_from_ee(u32 offset, u32 value) {
    switch (offset) {
    case reg_ms_com: ms_com_ = value; break;
    case reg_ms_flag: ms_flag_ |= value; break;
    case reg_sm_flag: sm_flag_ &= ~value; break;
    case reg_control: control_ = value; break;
    default: break;
    }
}

void Sif::write_from_iop(u32 offset, u32 value) {
    switch (offset) {
    case reg_sm_com: sm_com_ = value; break;
    case reg_ms_flag: ms_flag_ &= ~value; break;
    case reg_sm_flag: sm_flag_ |= value; break;
    case reg_control: control_ = value; break;
    default: break;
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
