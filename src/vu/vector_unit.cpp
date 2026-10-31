#include "vu/vector_unit.h"

#include "common/bits.h"

namespace {

constexpr u32 reg_status = 16;
constexpr u32 reg_mac = 17;
constexpr u32 reg_clipping = 18;
constexpr u32 reg_r = 20;
constexpr u32 reg_i = 21;
constexpr u32 reg_q = 22;
constexpr u32 reg_tpc = 26;
constexpr u32 reg_cmsar0 = 27;
constexpr u32 reg_fbrst = 28;
constexpr u32 reg_vpu_stat = 29;
constexpr u32 reg_cmsar1 = 31;

constexpr u32 one_float = 0x3F800000;

// Only the D and T enables hold a value. The other FBRST bits act when written.
constexpr u32 fbrst_stored = 0x0C0C;
constexpr u32 fbrst_reset_vu0 = 1u << 1;
constexpr u32 fbrst_reset_vu1 = 1u << 9;

} // namespace

void VuRegisters::reset() {
    vf = {};
    vf[0][3] = one_float;
    vi = {};
    acc = {};
    q = 0;
    p = 0;
    i = 0;
    r = 0;
    status = 0;
    mac = 0;
    clipping = 0;
    tpc = 0;
}

void VectorUnit::write_float(u32 reg, const VuVector& value) {
    if (reg != 0) {
        registers_.vf[reg] = value;
    }
}

void VectorUnit::write_integer(u32 reg, u16 value) {
    if (reg != 0) {
        registers_.vi[reg] = value;
    }
}

u32 VectorUnits::read_control(u32 reg) {
    const VuRegisters& registers = vu0_.registers();

    if (reg < 16) {
        return registers.vi[reg];
    }

    switch (reg) {
    case reg_status: return registers.status;
    case reg_mac: return registers.mac;
    case reg_clipping: return registers.clipping;
    case reg_r: return registers.r;
    case reg_i: return registers.i;
    case reg_q: return registers.q;
    case reg_tpc: return registers.tpc;
    case reg_cmsar0: return cmsar0_;
    case reg_fbrst: return fbrst_;
    case reg_vpu_stat: return 0; // Neither unit can run yet
    default: return 0;           // CMSAR1 is write-only, and the rest are reserved
    }
}

void VectorUnits::write_control(u32 reg, u32 value) {
    VuRegisters& registers = vu0_.registers();

    if (reg < 16) {
        vu0_.write_integer(reg, static_cast<u16>(value));
        return;
    }

    switch (reg) {
    case reg_status: registers.status = value; break;
    case reg_clipping: registers.clipping = value; break;
    case reg_r: registers.r = value; break;
    case reg_i: registers.i = value; break;
    case reg_q: registers.q = value; break;
    case reg_cmsar0: cmsar0_ = value; break;
    case reg_cmsar1: cmsar1_ = value; break;
    case reg_fbrst:
        if ((value & fbrst_reset_vu0) != 0) {
            vu0_.reset();
        }
        if ((value & fbrst_reset_vu1) != 0) {
            vu1_.reset();
        }
        fbrst_ = value & fbrst_stored;
        break;
    default: break;
    }
}

void VectorUnits::map(Bus& bus) {
    bus.map_memory(vu0_code_address, vu0_.code(), Bus::Access::ReadWrite);
    bus.map_memory(vu0_data_address, vu0_.data(), Bus::Access::ReadWrite);
    bus.map_memory(vu1_code_address, vu1_.code(), Bus::Access::ReadWrite);
    bus.map_memory(vu1_data_address, vu1_.data(), Bus::Access::ReadWrite);
}
