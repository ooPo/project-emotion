#include "vu/vu_core.h"

#include "common/bits.h"
#include "common/host_float.h"
#include "vu/vu_arithmetic.h"
#include "vu/vu_jit.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <format>

namespace {

constexpr u32 upper_flag_load_i = 1u << 31;
constexpr u32 upper_flag_end = 1u << 30;

constexpr u32 upper_nop = 0x2FF;
constexpr u32 lower_nop = 0x8000033C; // The whole word, which many programs fill gaps with

constexpr u32 clip_mask = 0xFFFFFF;
constexpr u32 sticky_mask = 0xFC0;
constexpr u32 status_mask = 0xFFF;

constexpr u32 instruction_size = 8;
constexpr u32 quadword_size = 16;
constexpr u32 burst_instructions = 128;
constexpr u32 burst_kick_quadwords = 8;

constexpr u32 lower_group = 0x40;

constexpr bool has_lane(u32 dest, u32 lane) {
    return ((dest >> (3 - lane)) & 1) != 0;
}

constexpr u32 sign_extended_11(u32 raw) {
    return static_cast<u32>(sign_extend<11>(raw & 0x7FF));
}

// The float register an upper instruction writes, if any.
constexpr u32 upper_destination(u32 raw) {
    constexpr u32 none = 32;
    const u32 funct = raw & 0x3F;
    const u32 low = raw & 0x7FF;

    if (funct < 0x3C) {
        return bits(raw, 10, 6);
    }
    const bool converts = (low >= 0x13C && low <= 0x13F) || (low >= 0x17C && low <= 0x17F);
    return converts || low == 0x1FD ? bits(raw, 20, 16) : none;
}

// The EFU's result isn't bit-exact: the manual gives its series, but host floats are close enough
// for a first pass.
float as_float(u32 value) {
    return std::bit_cast<float>(value);
}

u32 as_raw(float value) {
    return std::bit_cast<u32>(value);
}

} // namespace

VuCore::VuCore(Scheduler& scheduler, VectorUnits& units, u32 index)
    : decoded_upper_((index == 0 ? units.vu0() : units.vu1()).code().size() / instruction_size),
      scheduler_{scheduler},
      run_event_{scheduler.register_event(std::format("vu{}.run", index), [this](u32) { run(); })},
      units_{units}, unit_{index == 0 ? units.vu0() : units.vu1()}, index_{index} {}

VuCore::~VuCore() = default;

void VuCore::use_jit(bool use) {
    if (use && !jit_) {
        // VU0's data has VU1's registers in it, so its accesses go to the interpreter.
        jit_ = std::make_unique<VuJit>(index_ == 1 ? unit_.data().bytes() : std::span<u8>{});
    } else if (!use) {
        jit_.reset();
    }
}

void VuJitCalls::lower(VuCore* core, u32 raw, u32 next_pc) {
    core->pc_ = next_pc;
    core->execute_lower(raw);
}

void VuJitCalls::upper(VuCore* core, const VuUpperOp* op) {
    op->run(core->unit_, op->fields);
}

void VuJitCalls::finish(VuCore* core, u32 upper_destination) {
    if (core->deferred_register_ != VuCore::no_register) {
        if (upper_destination != core->deferred_register_) {
            core->unit_.write_float(core->deferred_register_, core->deferred_value_);
        }
        core->deferred_register_ = VuCore::no_register;
    }
}

u32 VuJitCalls::upper_destination(u32 upper) {
    return ::upper_destination(upper);
}

void VuCore::schedule(Tick delay) {
    event_ = scheduler_.schedule(scheduler_.now() + delay, run_event_);
}

void VuCore::start(u32 address) {
    if (running_) {
        return;
    }

    running_ = true;
    stop_after_next_ = false;
    branch_pending_ = false;
    pc_ = address;

    if (!event_) {
        schedule(ticks_per_ee_cycle);
    }
}

void VuCore::resume() {
    start(unit_.registers().tpc * instruction_size);
}

u32 VuCore::read_code(u32 address) const {
    u32 value;
    const auto memory = unit_.code().bytes();
    std::memcpy(&value, memory.data() + (address & (memory.size() - 1)), sizeof(value));
    return value;
}

u32 VuCore::read_data(u32 address, u32 lane) {
    if (index_ == 0) {
        return units_.read_vu0_data(address, lane);
    }

    u32 value;
    const auto memory = unit_.data().bytes();
    const u32 offset = address * quadword_size & static_cast<u32>(memory.size() - 1);
    std::memcpy(&value, memory.data() + offset + lane * 4, sizeof(value));
    return value;
}

void VuCore::write_data(u32 address, u32 lane, u32 value) {
    if (index_ == 0) {
        units_.write_vu0_data(address, lane, value);
        return;
    }

    const auto memory = unit_.data().bytes();
    const u32 offset = address * quadword_size & static_cast<u32>(memory.size() - 1);
    std::memcpy(memory.data() + offset + lane * 4, &value, sizeof(value));
}

u128 VuCore::read_quadword(u32 address) {
    u128 value;
    for (u32 lane = 0; lane < 4; ++lane) {
        value.words[lane] = read_data(address, lane);
    }
    return value;
}

void VuCore::defer_float(u32 reg, u32 dest, const VuVector& source) {
    if (reg == 0) {
        return;
    }

    deferred_register_ = reg;
    deferred_value_ = unit_.registers().vf[reg];
    for (u32 lane = 0; lane < 4; ++lane) {
        if (has_lane(dest, lane)) {
            deferred_value_[lane] = source[lane];
        }
    }
}

void VuCore::jump(u32 target) {
    branch_pending_ = true;
    branch_target_ = target;
}

// A kick that finds PATH1 full waits for the GIF to take something, rather than looking again
// every cycle, which is most of what VU1 did while the GIF was busy. The run resumes a cycle
// after there's room.
void VuCore::watch_for_room() {
    if (watching_for_room_ || !gif_output.connected()) {
        return;
    }
    watching_for_room_ = true;
    gif_output.set_on_room([this] {
        if (kick_active_ && !event_) {
            schedule(ticks_per_ee_cycle);
        }
    });
}

void VuCore::begin_kick(u32 address) {
    watch_for_room();
    kick_active_ = true;
    kick_last_packet_ = false;
    kick_address_ = address;
    kick_quadwords_left_ = 0;
}

// Sends GIF packets from data memory, reading each tag to find where the last packet ends.
void VuCore::pump_kick() {
    for (u32 moved = 0; kick_active_ && moved < burst_kick_quadwords; ++moved) {
        if (gif_output.full()) {
            return;
        }

        const u128 quadword = read_quadword(kick_address_);

        if (kick_quadwords_left_ == 0) {
            const u64 tag = quadword.dwords[0];
            const u32 loops = static_cast<u32>(bits(tag, 14, 0));
            const u32 format = static_cast<u32>(bits(tag, 59, 58));
            const u32 count = static_cast<u32>(bits(tag, 63, 60));
            const u32 registers = count != 0 ? count : 16;

            kick_last_packet_ = bit(tag, 15);
            kick_quadwords_left_ = format == 0   ? loops * registers
                                   : format == 1 ? (loops * registers + 1) / 2
                                                 : loops;
        } else {
            --kick_quadwords_left_;
        }

        gif_output.try_push(quadword);
        kick_address_ += 1;

        if (kick_quadwords_left_ == 0 && kick_last_packet_) {
            kick_active_ = false;
        }
    }
}

void VuCore::run() {
    // Fast float arithmetic rounds as the PS2 does only in the host mode set for it.
    std::optional<host_float::Ps2Rounding> rounding;
    if (!exact_vu_floats()) {
        rounding.emplace();
    }
    event_.reset();
    pump_kick();

    u32 cycles = 0;
    bool stalled = false; // On an XGKICK, waiting for the last to finish
    while (running_ && cycles < burst_instructions) {
        // A block runs whole, so it must fit what's left of the burst, and it can't start
        // while a branch or the end is pending, since it has neither.
        if (jit_ && !branch_pending_ && !stop_after_next_) {
            const VuJit::Block* block =
                jit_->block_at(pc_ & (code_bytes() - 1), unit_.code().bytes());
            if (block != nullptr && block->pairs <= burst_instructions - cycles) {
                const u64 ran =
                    block->code(this, &unit_.registers(), pc_, burst_instructions - cycles);
                pc_ = static_cast<u32>(ran);
                cycles += static_cast<u32>(ran >> 32);
                continue;
            }
        }
        if (!step()) {
            stalled = true;
            break;
        }
        ++cycles;
    }

    // Stopped, or stalled on an XGKICK, with PATH1 full, it has nothing to do until the GIF
    // makes room, which schedules it again.
    const bool waiting_for_room =
        kick_active_ && gif_output.connected() && gif_output.full() && (!running_ || stalled);
    if (waiting_for_room) {
        return;
    }
    if (running_ || kick_active_) {
        schedule(std::max(cycles, u32{1}) * ticks_per_ee_cycle);
    } else if (on_idle) {
        on_idle();
    }
}

void VuCore::finish() {
    // A program that never ends gets this far, then carries on in bursts.
    constexpr u32 most_pairs = 1u << 24;

    if (!running_) {
        return;
    }
    if (event_) {
        scheduler_.cancel(*event_);
        event_.reset();
    }
    std::optional<host_float::Ps2Rounding> rounding;
    if (!exact_vu_floats()) {
        rounding.emplace();
    }
    for (u32 pairs = 0; running_ && pairs < most_pairs; ++pairs) {
        if (!step()) {
            break; // Waiting for PATH1, which only VU1 has
        }
    }
    if (running_ || kick_active_) {
        schedule(ticks_per_ee_cycle);
    } else if (on_idle) {
        on_idle();
    }
}

// Runs one instruction pair, or returns false if it has to wait for PATH1.
bool VuCore::step() {
    VuRegisters& registers = unit_.registers();

    const u32 lower = read_code(pc_);
    const u32 upper = read_code(pc_ + 4);

    if (bits(lower, 31, 25) == lower_group && (lower & 0x7FF) == 0x6FC && kick_active_) {
        return false;
    }

    const bool was_stopping = stop_after_next_;
    const bool was_branching = branch_pending_;
    const u32 target = branch_target_;
    const u32 this_pc = pc_;

    branch_pending_ = false;
    pc_ = this_pc + instruction_size;

    const u32 q_before = registers.q;

    if ((upper & upper_flag_load_i) == 0 && lower != lower_nop) {
        execute_lower(lower);
    }

    // Division takes several cycles, so the upper instruction beside one still sees the old Q.
    const u32 q_after = registers.q;
    registers.q = q_before;

    if ((upper & 0x7FF) != upper_nop) {
        // Decoded once, while the word stays the same.
        DecodedUpper& decoded = decoded_upper_[(this_pc & (code_bytes() - 1)) / instruction_size];
        if (!decoded.valid || decoded.raw != upper) {
            decoded = {upper, decode_vu_upper(upper), true};
        }
        if (decoded.op.run != nullptr) {
            decoded.op.run(unit_, decoded.op.fields);
        } else if (warned_(upper & 0x7FF)) {
            logging::warn("vu", "unknown upper instruction {:#010x}", upper);
        }
    }
    registers.q = q_after;

    if ((upper & upper_flag_load_i) != 0) {
        registers.i = lower;
    }

    if (deferred_register_ != no_register) {
        if (upper_destination(upper) != deferred_register_) {
            unit_.write_float(deferred_register_, deferred_value_);
        }
        deferred_register_ = no_register;
    }

    if (was_branching) {
        pc_ = target;
    }
    if (was_stopping) {
        running_ = false;
        registers.tpc = pc_ / instruction_size;
    } else if ((upper & upper_flag_end) != 0) {
        stop_after_next_ = true;
    }
    return true;
}

void VuCore::execute_lower(u32 raw) {
    VuRegisters& registers = unit_.registers();

    const u32 opcode = bits(raw, 31, 25);
    const u32 dest = bits(raw, 24, 21);
    const u32 ft = bits(raw, 20, 16);
    const u32 fs = bits(raw, 15, 11);
    const u32 id = bits(raw, 10, 6);
    const u32 it = ft;
    const u32 is = fs;
    const u32 imm11 = sign_extended_11(raw);
    const u32 imm12 = (bit(raw, 21) ? 0x800u : 0) | (raw & 0x7FF);
    const u32 imm15 = (bits(raw, 24, 21) << 11) | (raw & 0x7FF);
    const u32 imm24 = raw & clip_mask;

    const auto signed_vi = [&](u32 reg) { return static_cast<s16>(registers.vi[reg]); };
    const auto set_integer = [&](u32 reg, u32 value) {
        unit_.write_integer(reg, static_cast<u16>(value));
    };
    const auto branch_to = pc_ + imm11 * instruction_size;
    const auto branch_if = [&](bool taken) {
        if (taken) {
            jump(branch_to);
        }
    };
    const auto load = [&](u32 reg, u32 address) {
        VuVector value;
        for (u32 lane = 0; lane < 4; ++lane) {
            value[lane] = read_data(address, lane);
        }
        defer_float(reg, dest, value);
    };
    const auto store = [&](const VuVector& value, u32 address) {
        for (u32 lane = 0; lane < 4; ++lane) {
            if (has_lane(dest, lane)) {
                write_data(address, lane, value[lane]);
            }
        }
    };

    switch (opcode) {
    case 0x00: load(ft, registers.vi[is] + imm11); return;                // LQ
    case 0x01: store(registers.vf[fs], registers.vi[it] + imm11); return; // SQ
    case 0x04:                                                            // ILW
    case 0x05: {                                                          // ISW
        const u32 address = registers.vi[is] + imm11;
        for (u32 lane = 0; lane < 4; ++lane) {
            if (!has_lane(dest, lane)) {
                continue;
            }
            if (opcode == 0x04) {
                set_integer(it, read_data(address, lane));
            } else {
                write_data(address, lane, registers.vi[it]);
            }
        }
        return;
    }
    case 0x08: set_integer(it, registers.vi[is] + imm15); return;
    case 0x09: set_integer(it, registers.vi[is] - imm15); return;

    case 0x10: set_integer(1, (registers.clipping & clip_mask) == imm24 ? 1 : 0); return;
    case 0x11: registers.clipping = imm24; return;
    case 0x12: set_integer(1, (registers.clipping & imm24) != 0 ? 1 : 0); return;
    case 0x13:
        set_integer(1, ((registers.clipping | imm24) & clip_mask) == clip_mask ? 1 : 0);
        return;
    case 0x14: set_integer(it, (registers.status & status_mask) == imm12 ? 1 : 0); return;
    case 0x15: registers.status = (registers.status & ~sticky_mask) | (imm12 & sticky_mask); return;
    case 0x16: set_integer(it, registers.status & status_mask & imm12); return;
    case 0x17: set_integer(it, (registers.status & status_mask) | imm12); return;
    case 0x18: set_integer(it, (registers.mac & 0xFFFF) == registers.vi[is] ? 1 : 0); return;
    case 0x1A: set_integer(it, registers.mac & registers.vi[is]); return;
    case 0x1B: set_integer(it, (registers.mac & 0xFFFF) | registers.vi[is]); return;
    case 0x1C: set_integer(it, registers.clipping & 0xFFF); return;

    case 0x20: jump(branch_to); return; // B
    case 0x21:                          // BAL
        set_integer(it, (pc_ + instruction_size) / instruction_size);
        jump(branch_to);
        return;
    case 0x24: jump(registers.vi[is] * instruction_size); return; // JR
    case 0x25: {                                                  // JALR
        const u32 target = registers.vi[is] * instruction_size;
        set_integer(it, (pc_ + instruction_size) / instruction_size);
        jump(target);
        return;
    }
    case 0x28: branch_if(registers.vi[is] == registers.vi[it]); return;
    case 0x29: branch_if(registers.vi[is] != registers.vi[it]); return;
    case 0x2C: branch_if(signed_vi(is) < 0); return;
    case 0x2D: branch_if(signed_vi(is) > 0); return;
    case 0x2E: branch_if(signed_vi(is) <= 0); return;
    case 0x2F: branch_if(signed_vi(is) >= 0); return;
    case lower_group: break;
    default:
        if (warned_(opcode)) {
            logging::warn("vu", "unknown lower instruction {:#010x}", raw);
        }
        return;
    }

    switch (raw & 0x3F) {
    case 0x30: set_integer(id, registers.vi[is] + registers.vi[it]); return;
    case 0x31: set_integer(id, registers.vi[is] - registers.vi[it]); return;
    case 0x32: set_integer(it, registers.vi[is] + static_cast<u32>(sign_extend<5>(id))); return;
    case 0x34: set_integer(id, registers.vi[is] & registers.vi[it]); return;
    case 0x35: set_integer(id, registers.vi[is] | registers.vi[it]); return;
    default: break;
    }

    if ((raw & 0x3C) == 0x3C && !execute_special(raw) && warned_(raw & 0x7FF)) {
        logging::warn("vu", "unknown lower instruction {:#010x}", raw);
    }
}

bool VuCore::execute_special(u32 raw) {
    VuRegisters& registers = unit_.registers();

    const u32 dest = bits(raw, 24, 21);
    const u32 ft = bits(raw, 20, 16);
    const u32 fs = bits(raw, 15, 11);
    const u32 it = ft;
    const u32 is = fs;

    const auto load = [&](u32 reg, u32 address) {
        VuVector value;
        for (u32 lane = 0; lane < 4; ++lane) {
            value[lane] = read_data(address, lane);
        }
        defer_float(reg, dest, value);
    };
    const auto store = [&](const VuVector& value, u32 address) {
        for (u32 lane = 0; lane < 4; ++lane) {
            if (has_lane(dest, lane)) {
                write_data(address, lane, value[lane]);
            }
        }
    };
    const auto add_to = [&](u32 reg, u32 amount) {
        unit_.write_integer(reg, static_cast<u16>(registers.vi[reg] + amount));
    };

    switch (raw & 0x7FF) {
    case 0x33C: defer_float(ft, dest, registers.vf[fs]); return true; // MOVE
    case 0x33D: {                                                     // MR32
        const VuVector& source = registers.vf[fs];
        defer_float(ft, dest, {source[1], source[2], source[3], source[0]});
        return true;
    }
    case 0x37C: // LQI
        load(ft, registers.vi[is]);
        add_to(is, 1);
        return true;
    case 0x37D: // SQI
        store(registers.vf[fs], registers.vi[it]);
        add_to(it, 1);
        return true;
    case 0x37E: // LQD
        add_to(is, ~u32{0});
        load(ft, registers.vi[is]);
        return true;
    case 0x37F: // SQD
        add_to(it, ~u32{0});
        store(registers.vf[fs], registers.vi[it]);
        return true;
    case 0x3FC: // MTIR
        unit_.write_integer(it, static_cast<u16>(registers.vf[fs][bits(raw, 22, 21)]));
        return true;
    case 0x3FD: { // MFIR
        const auto value = static_cast<u32>(static_cast<s32>(static_cast<s16>(registers.vi[is])));
        defer_float(ft, dest, {value, value, value, value});
        return true;
    }
    case 0x3FE: // ILWR
        for (u32 lane = 0; lane < 4; ++lane) {
            if (has_lane(dest, lane)) {
                unit_.write_integer(it, static_cast<u16>(read_data(registers.vi[is], lane)));
            }
        }
        return true;
    case 0x3FF: // ISWR
        for (u32 lane = 0; lane < 4; ++lane) {
            if (has_lane(dest, lane)) {
                write_data(registers.vi[is], lane, registers.vi[it]);
            }
        }
        return true;
    case 0x67C: { // MFP
        const u32 p = registers.p;
        defer_float(ft, dest, {p, p, p, p});
        return true;
    }
    case 0x6BC: unit_.write_integer(it, static_cast<u16>(top_)); return true;  // XTOP
    case 0x6BD: unit_.write_integer(it, static_cast<u16>(itop_)); return true; // XITOP
    case 0x6FC:                                                                // XGKICK
        if (gif_output.connected()) {
            begin_kick(registers.vi[is]);
        }
        return true;
    case 0x7BF: return true; // WAITP, as the EFU finishes at once
    default: break;
    }

    if ((raw & 0x7FF) >= 0x73C) {
        execute_efu(raw);
        return true;
    }
    return execute_vu_arithmetic(unit_, raw);
}

void VuCore::execute_efu(u32 raw) {
    VuRegisters& registers = unit_.registers();

    const VuVector& source = registers.vf[bits(raw, 15, 11)];
    const float x = as_float(source[0]);
    const float y = as_float(source[1]);
    const float z = as_float(source[2]);
    const float w = as_float(source[3]);
    const float field = as_float(source[bits(raw, 22, 21)]);
    const float squares = x * x + y * y + z * z;

    float result = 0;

    switch (raw & 0x7FF) {
    case 0x73C: result = squares; break;                   // ESADD
    case 0x73D: result = 1.0f / squares; break;            // ERSADD
    case 0x73E: result = std::sqrt(squares); break;        // ELENG
    case 0x73F: result = 1.0f / std::sqrt(squares); break; // ERLENG
    case 0x77C: result = std::atan2(y, x); break;          // EATANxy
    case 0x77D: result = std::atan2(z, x); break;          // EATANxz
    case 0x77E: result = x + y + z + w; break;             // ESUM
    case 0x7BC: result = std::sqrt(field); break;          // ESQRT
    case 0x7BD: result = 1.0f / std::sqrt(field); break;   // ERSQRT
    case 0x7BE: result = 1.0f / field; break;              // ERCPR
    case 0x7FC: result = std::sin(field); break;           // ESIN
    case 0x7FD: result = std::atan(field); break;          // EATAN
    case 0x7FE: result = std::exp(-field); break;          // EEXP
    default:
        if (warned_(raw & 0x7FF)) {
            logging::warn("vu", "unknown EFU instruction {:#010x}", raw);
        }
        return;
    }
    registers.p = as_raw(result);
}
