#include "vu/vector_unit.h"

#include "common/bits.h"
#include "vu/vu_arithmetic.h"
#include "vu/vu_lower.h"

#include <cstring>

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

constexpr u32 vpu_stat_vu0_busy = 1u << 0;
constexpr u32 vpu_stat_vif0_working = 1u << 7; // Measured: vpu-stat-probe
constexpr u32 vpu_stat_vu1_busy = 1u << 8;
constexpr u32 micro_instruction_size = 8;

// Only the D and T enables hold a value. The other FBRST bits act when written.
constexpr u32 fbrst_stored = 0x0C0C;
// What our console showed of these registers (scripts/fpu-probe's vu0-control set).
constexpr u32 fbrst_enables_vu0 = 0x000C; // DE0 and TE0, which a reset of VU0 clears
constexpr u32 fbrst_enables_vu1 = 0x0C00;
constexpr u32 fbrst_break_vu0 = 1u << 0;
constexpr u32 fbrst_break_vu1 = 1u << 8;
// Whether each VU was stopped by a forced break, kept above FBRST's own bits, where nothing
// reads them but VPU_STAT.
constexpr u32 fbrst_broken_vu0 = 1u << 16;
constexpr u32 fbrst_broken_vu1 = 1u << 17;
constexpr u32 vpu_stat_vu0_broken = 1u << 3;
constexpr u32 vpu_stat_vu1_broken = 1u << 11;
constexpr u32 status_sticky = 0x0FC0; // All of the status register that CTC2 writes
constexpr u32 clipping_bits = 0x00FFFFFF;
constexpr u32 r_bits = 0x007FFFFF;
constexpr u32 cmsar_bits = 0xFFFF;
constexpr u32 reg_revision = 19;
constexpr u32 revision = 0x2E20; // As the FPU's FCR0 reads on the same console
// Registers 24 to 27 are 28 to 31 over again, to read, and to write but that a write to 27
// starts nothing: FBRST, VPU_STAT, TPC, and one start address for both CMSARs.
constexpr u32 mirrored_from = 24;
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

namespace {

constexpr u32 window_start = vu0_window_start;
constexpr u32 window_integers = 0x420;
constexpr u32 window_controls = 0x430;
constexpr u32 window_end = vu0_window_start + vu0_window_size;

constexpr u32 vu0_data_mask = 0xFF;

// Slots in the control part of the window, from the VU User's Manual.
constexpr u32 window_status = 0;
constexpr u32 window_mac = 1;
constexpr u32 window_clipping = 2;
constexpr u32 window_r = 4;
constexpr u32 window_i = 5;
constexpr u32 window_q = 6;
constexpr u32 window_p = 7;
constexpr u32 window_tpc = 10;

// Returns the VU1 special register in a window slot, if the slot has one.
u32* window_control(VuRegisters& registers, u32 slot) {
    switch (slot) {
    case window_status: return &registers.status;
    case window_mac: return &registers.mac;
    case window_clipping: return &registers.clipping;
    case window_r: return &registers.r;
    case window_i: return &registers.i;
    case window_q: return &registers.q;
    case window_p: return &registers.p;
    case window_tpc: return &registers.tpc;
    default: return nullptr;
    }
}

constexpr bool has_lane(u32 dest, u32 lane) {
    return ((dest >> (3 - lane)) & 1) != 0;
}

} // namespace

bool VectorUnits::vu1_busy() {
    bool running = false;
    const auto look = [&] { running = busy && busy(1); };
    if (vu1_shared_) {
        vu1_changes_.synchronize(look);
    } else {
        look();
    }
    return running;
}

void VectorUnits::write_vu1_window(VuRegisters& registers, u32 quadword, u32 lane, u32 value) {
    if (quadword < window_integers) {
        const u32 reg = quadword - window_start;
        if (reg != 0) {
            registers.vf[reg][lane] = value;
        }
    } else if (lane == 0 && quadword < window_controls) {
        const u32 reg = quadword - window_integers;
        if (reg != 0) {
            registers.vi[reg] = static_cast<u16>(value);
        }
    } else if (lane == 0) {
        if (u32* control = window_control(registers, quadword - window_controls)) {
            *control = value;
        }
    }
}

u32 VectorUnits::read_vu1_window(u32 quadword, u32 lane) {
    VuRegisters& registers = vu1_.registers();
    if (quadword < window_integers) {
        return registers.vf[quadword - window_start][lane];
    }
    if (lane != 0) {
        return 0;
    }
    if (quadword < window_controls) {
        return registers.vi[quadword - window_integers];
    }
    const u32* control = window_control(registers, quadword - window_controls);
    return control != nullptr ? *control : 0;
}

u32 VectorUnits::read_vu0_data(u32 quadword, u32 lane) {
    if (quadword >= window_start && quadword < window_end) {
        u32 value = 0;
        const auto look = [&] { value = read_vu1_window(quadword, lane); };
        if (vu1_shared_) {
            vu1_changes_.synchronize(look);
        } else {
            look();
        }
        return value;
    }

    u32 value;
    std::memcpy(&value, vu0_.data().bytes().data() + (quadword & vu0_data_mask) * 16 + lane * 4,
                sizeof(value));
    return value;
}

void VectorUnits::write_vu0_data(u32 quadword, u32 lane, u32 value) {
    if (quadword >= window_start && quadword < window_end) {
        if (vu1_shared_) {
            vu1_changes_.write_window(quadword, lane, value);
        } else {
            write_vu1_window(quadword, lane, value);
        }
        return;
    }

    std::memcpy(vu0_.data().bytes().data() + (quadword & vu0_data_mask) * 16 + lane * 4, &value,
                sizeof(value));
}

VuUpperOp VectorUnits::decode_macro_arithmetic(u32 raw) {
    // The codes execute_macro() handles itself, before handing the rest to the arithmetic.
    switch (raw & 0x7FF) {
    case 0x2FF:
    case 0x3FF:
    case 0x3FE:
    case 0x33C:
    case 0x33D:
    case 0x3FD:
    case 0x3FC:
    case 0x37C:
    case 0x37D:
    case 0x37E:
    case 0x37F: return {};
    default: break;
    }
    switch (raw & 0x3F) {
    case 0x30:
    case 0x31:
    case 0x32:
    case 0x34:
    case 0x35:
    case 0x38:
    case 0x39: return {};
    default: return decode_vu_upper(raw);
    }
}

bool VectorUnits::execute_macro(u32 raw) {
    constexpr u32 nop = 0x2FF;

    // A macro instruction, VCALLMS included, waits for a microprogram to end.
    wait_for_vu0();

    VuRegisters& registers = vu0_.registers();

    const u32 dest = bits(raw, 24, 21);
    const u32 ft = bits(raw, 20, 16);
    const u32 fs = bits(raw, 15, 11);
    const u32 id = bits(raw, 10, 6);
    const u32 is = fs;
    const u32 it = ft;

    const auto store = [&](u32 reg, u32 address) {
        for (u32 lane = 0; lane < 4; ++lane) {
            if (has_lane(dest, lane)) {
                write_vu0_data(address, lane, registers.vf[reg][lane]);
            }
        }
    };
    const auto load = [&](u32 reg, u32 address) {
        VuVector value = registers.vf[reg];
        for (u32 lane = 0; lane < 4; ++lane) {
            if (has_lane(dest, lane)) {
                value[lane] = read_vu0_data(address, lane);
            }
        }
        vu0_.write_float(reg, value);
    };
    const auto masked_move = [&](u32 reg, const VuVector& source) {
        VuVector value = registers.vf[reg];
        for (u32 lane = 0; lane < 4; ++lane) {
            if (has_lane(dest, lane)) {
                value[lane] = source[lane];
            }
        }
        vu0_.write_float(reg, value);
    };

    switch (raw & 0x7FF) {
    case nop: return true;

    case 0x3FF: // VISWR
        for (u32 lane = 0; lane < 4; ++lane) {
            if (has_lane(dest, lane)) {
                write_vu0_data(registers.vi[is], lane, registers.vi[it]);
            }
        }
        return true;
    case 0x3FE: { // VILWR: as a microprogram's ILWR, which is measured (vu_integer_load_fields())
        const u32 fields = vu_integer_load_fields(dest);
        if (fields == 0) {
            return true;
        }
        const u32 address = registers.vi[is];
        u32 value = 0;
        for (u32 lane = 0; lane < 4; ++lane) {
            if (has_lane(fields, lane)) {
                value |= read_vu0_data(address, lane);
            }
        }
        vu0_.write_integer(it, static_cast<u16>(value));
        return true;
    }

    case 0x33C: masked_move(ft, registers.vf[fs]); return true; // VMOVE
    case 0x33D: {                                               // VMR32
        const VuVector& source = registers.vf[fs];
        masked_move(ft, {source[1], source[2], source[3], source[0]});
        return true;
    }
    case 0x3FD: { // VMFIR
        const auto value = static_cast<u32>(static_cast<s32>(static_cast<s16>(registers.vi[is])));
        masked_move(ft, {value, value, value, value});
        return true;
    }
    case 0x3FC: // VMTIR
        vu0_.write_integer(it, static_cast<u16>(registers.vf[fs][bits(raw, 22, 21)]));
        return true;

    case 0x37C: // VLQI
        load(ft, registers.vi[is]);
        vu0_.write_integer(is, static_cast<u16>(registers.vi[is] + 1));
        return true;
    case 0x37D: // VSQI
        store(fs, registers.vi[it]);
        vu0_.write_integer(it, static_cast<u16>(registers.vi[it] + 1));
        return true;
    case 0x37E: // VLQD
        vu0_.write_integer(is, static_cast<u16>(registers.vi[is] - 1));
        load(ft, registers.vi[is]);
        return true;
    case 0x37F: // VSQD
        vu0_.write_integer(it, static_cast<u16>(registers.vi[it] - 1));
        store(fs, registers.vi[it]);
        return true;

    default: break;
    }

    switch (raw & 0x3F) {
    case 0x30:
        vu0_.write_integer(id, static_cast<u16>(registers.vi[is] + registers.vi[it]));
        return true;
    case 0x31:
        vu0_.write_integer(id, static_cast<u16>(registers.vi[is] - registers.vi[it]));
        return true;
    case 0x32:
        vu0_.write_integer(it, static_cast<u16>(registers.vi[is] + sign_extend<5>(id)));
        return true;
    case 0x34:
        vu0_.write_integer(id, static_cast<u16>(registers.vi[is] & registers.vi[it]));
        return true;
    case 0x35:
        vu0_.write_integer(id, static_cast<u16>(registers.vi[is] | registers.vi[it]));
        return true;
    case 0x38:   // VCALLMS
    case 0x39: { // VCALLMSR
        const u32 start = (raw & 0x3F) == 0x38 ? bits(raw, 20, 6) : cmsar0_;
        if (catch_up) {
            catch_up();
        }
        if (on_start) {
            on_start(0, start * micro_instruction_size);
        }
        return true;
    }
    default: return execute_vu_arithmetic(vu0_, raw);
    }
}

u32 VectorUnits::read_control(u32 reg, u32 pc, u64 now) {
    const VuRegisters& registers = vu0_.registers();

    if (reg < 16) {
        return registers.vi[reg];
    }

    if (reg >= mirrored_from && reg < mirrored_from + 4) {
        reg += 4;
    }
    switch (reg) {
    case reg_revision: return revision;
    case reg_status: return registers.status;
    case reg_mac: return registers.mac;
    case reg_clipping: return registers.clipping;
    case reg_r: return registers.r;
    case reg_i: return registers.i;
    case reg_q: return registers.q;
    case reg_tpc + 4: return registers.tpc;
    case reg_cmsar1: return cmsar0_;
    case reg_fbrst:
        // The enables a reset clears still read as written from the EE's next instructions:
        // five of them when the CTC2 was on an 8-byte boundary, four when a word past one
        // (docs/hardware/vu-hardware.md, "The control registers"). Counted by the reader's
        // address, which is the count in a straight run of code. A wait cuts it short: a DIV
        // and its MFLO between, 37 cycles, still read them set, and a miss of the instruction
        // cache between, 43 and 79 cycles as this emulator counts them, read them cleared.
        if (fbrst_late_ != 0 && pc > fbrst_written_at_ && pc <= fbrst_late_until_ &&
            now - fbrst_written_cycle_ <= 40) {
            return (fbrst_ & fbrst_stored) | fbrst_late_;
        }
        fbrst_late_ = 0;
        return fbrst_ & fbrst_stored;
    case reg_vpu_stat:
        if (catch_up) {
            catch_up();
        }
        return ((fbrst_ & fbrst_broken_vu0) != 0 ? vpu_stat_vu0_broken : 0) |
               ((fbrst_ & fbrst_broken_vu1) != 0 ? vpu_stat_vu1_broken : 0) |
               (busy && busy(0) ? vpu_stat_vu0_busy : 0) |
               (vif0_working && vif0_working() ? vpu_stat_vif0_working : 0) |
               (vu1_busy() ? vpu_stat_vu1_busy : 0);
    default: return 0; // The rest are reserved
    }
}

u32* VectorUnits::plain_control(u32 reg, bool write) {
    VuRegisters& registers = vu0_.registers();
    switch (reg) {
    // A write to these three keeps only some bits, so it isn't plain.
    case reg_status: return write ? nullptr : &registers.status;
    case reg_clipping: return write ? nullptr : &registers.clipping;
    case reg_r: return write ? nullptr : &registers.r;
    case reg_i: return &registers.i;
    case reg_q: return &registers.q;
    case reg_mac: return write ? nullptr : &registers.mac;
    case reg_tpc: return write ? nullptr : &registers.tpc;
    default: return nullptr;
    }
}

void VectorUnits::write_control(u32 reg, u32 value, u32 pc, u64 now) {
    VuRegisters& registers = vu0_.registers();

    if (reg < 16) {
        vu0_.write_integer(reg, static_cast<u16>(value));
        return;
    }

    if (reg == reg_cmsar0) {
        cmsar0_ = value & cmsar_bits; // The address alone: only a write to 31 starts VU1
        return;
    }
    if (reg >= mirrored_from && reg < mirrored_from + 4) {
        reg += 4;
    }
    switch (reg) {
    case reg_status:
        registers.status = (registers.status & ~status_sticky) | (value & status_sticky);
        break;
    case reg_clipping: registers.clipping = value & clipping_bits; break;
    case reg_r: registers.r = value & r_bits; break;
    case reg_i: registers.i = value; break;
    case reg_q: registers.q = value; break;
    case reg_cmsar1:
        if (catch_up) {
            catch_up();
        }
        value &= cmsar_bits;
        cmsar0_ = value;
        cmsar1_ = value;
        if (vu1_shared_) {
            vu1_changes_.start(value * micro_instruction_size);
        } else if (on_start) {
            on_start(1, value * micro_instruction_size);
        }
        break;
    case reg_fbrst:
        if (catch_up) {
            catch_up();
        }
        if ((value & fbrst_reset_vu0) != 0) {
            vu0_.reset();
        }
        if ((value & fbrst_reset_vu1) != 0) {
            if (vu1_shared_) {
                vu1_changes_.reset();
            } else {
                vu1_.reset();
            }
        }
        // A forced break shows in VPU_STAT until a reset, which also clears the VU's two
        // enable bits, those written with it too. The break itself, of a program that's
        // running, isn't done.
        fbrst_ = (fbrst_ & (fbrst_broken_vu0 | fbrst_broken_vu1)) | (value & fbrst_stored) |
                 ((value & fbrst_break_vu0) != 0 ? fbrst_broken_vu0 : 0) |
                 ((value & fbrst_break_vu1) != 0 ? fbrst_broken_vu1 : 0);
        if ((value & fbrst_reset_vu0) != 0) {
            fbrst_ &= ~(fbrst_enables_vu0 | fbrst_broken_vu0);
        }
        if ((value & fbrst_reset_vu1) != 0) {
            fbrst_ &= ~(fbrst_enables_vu1 | fbrst_broken_vu1);
        }
        fbrst_late_ = ((value & fbrst_reset_vu0) != 0 ? value & fbrst_enables_vu0 : 0) |
                      ((value & fbrst_reset_vu1) != 0 ? value & fbrst_enables_vu1 : 0);
        fbrst_written_at_ = pc;
        fbrst_written_cycle_ = now;
        fbrst_late_until_ = pc + 4 * ((pc & 7) == 0 ? 5 : 4);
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
