#include "vu/vu_core.h"

#include "common/bits.h"
#include "common/host_float.h"
#include "common/ps2_float.h"
#include "vu/vu_arithmetic.h"
#include "vu/vu_hazards.h"
#include "vu/vu_jit.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string_view>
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
        jit_ = std::make_unique<VuJit>(index_ == 1 ? unit_.data().bytes() : std::span<u8>{},
                                       &settle_at_);
    } else if (!use) {
        jit_.reset();
    }
}

void VuJitCalls::lower(VuCore* core, u32 raw, u32 next_pc) {
    core->pc_ = next_pc;
    core->run_lower(raw);
}

void VuJitCalls::settle(VuCore* core) {
    core->settle_results();
}

void VuJitCalls::wait_q(VuCore* core) {
    if (core->q_pending_) {
        VuRegisters& registers = core->unit_.registers();
        registers.cycle = std::max(registers.cycle, core->q_ready_at_);
        core->land_q();
    }
}

void VuJitCalls::wait_p(VuCore* core) {
    if (core->p_pending_) {
        VuRegisters& registers = core->unit_.registers();
        registers.cycle = std::max(registers.cycle, core->p_ready_at_ - 1); // See run_lower()
        core->land_p();
    }
}

void VuJitCalls::divide(VuCore* core, const VuUpperOp* op, u32 latency) {
    VuRegisters& registers = core->unit_.registers();
    wait_q(core);
    const u32 before = registers.q;
    op->run(core->unit_, op->fields);
    core->q_pending_value_ = registers.q;
    registers.q = before;
    core->q_ready_at_ = registers.cycle + latency;
    core->q_pending_ = true;
    core->update_settle_at();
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

void VuCore::start(u32 address, Tick delay) {
    if (running_) {
        return;
    }
    {
        const VuRegisters& registers = unit_.registers();
        flags_at_start_ = {.mac = registers.mac, .status = registers.status,
                           .clipping = registers.clipping};
        unit_.registers().flag_history = {};
    }

    running_ = true;
    stop_after_next_ = false;
    branch_pending_ = false;
    pc_ = address;

    if (!event_) {
        schedule(delay);
    }
}

void VuCore::resume(Tick delay) {
    start(unit_.registers().tpc * instruction_size, delay);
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

// A program that ended partway through a burst reads as running until the burst's end, which
// the event scheduled for it reaches.
void VuCore::hold_end(bool ended) {
    if (ended && !running_) {
        running_ = true;
        ending_ = true;
    }
}

// Runs up to `limit` cycles, and says how many it took and whether it stalled on an XGKICK.
std::pair<u32, bool> VuCore::run_cycles(u32 limit) {
    // The burst's time is the unit's cycles, stalls and all, as a PS2's VU takes them.
    const u64 started = unit_.registers().cycle;
    const auto cycles_so_far = [&] { return static_cast<u32>(unit_.registers().cycle - started); };
    while (running_ && cycles_so_far() < limit) {
        // A block stops where stepping would, once the burst's cycles are spent, since a VIF may
        // write data memory then, and when the next burst starts decides when XGKICK's packets
        // go (Shadow of the Colossus went a different way compiled until it did). It can't start
        // while a branch or the end is pending, since it has neither.
        if (jit_ && !branch_pending_ && !stop_after_next_) {
            const VuJit::Block* block =
                jit_->block_at(pc_ & (code_bytes() - 1), unit_.code().bytes());
            if (block != nullptr && block->pairs != 0) {
                const u64 ran = block->code(this, &unit_.registers(), pc_, limit - cycles_so_far());
                pc_ = static_cast<u32>(ran);
                if ((ran >> 32) != 0) {
                    continue;
                } // It stopped before its first pair, a branch the burst mightn't fit
            }
        }
        if (!step()) {
            return {cycles_so_far(), true};
        }
    }
    return {cycles_so_far(), false};
}

// A writer to its memory, about to write at `time`, runs the program up to then first, so that
// what it loads before then doesn't see the write; its next burst then starts where this ends.
void VuCore::catch_up(Tick time) {
    if (!running_ || ending_ || !event_ || event_->time >= time) {
        return;
    }
    const Tick at = event_->time;
    scheduler_.cancel(*event_);
    event_.reset();
    std::optional<host_float::Ps2Rounding> rounding;
    if (!exact_vu_floats()) {
        rounding.emplace();
    }
    pump_kick();
    const auto [cycles, stalled] =
        run_cycles(static_cast<u32>(std::max<Tick>((time - at) / ticks_per_ee_cycle, 1)));
    hold_end(!running_);
    // An end, or a stall, is taken up by the next run, which tells whoever waits for it.
    event_ = scheduler_.schedule(std::max(at + std::max(cycles, u32{1}) * ticks_per_ee_cycle,
                                          scheduler_.now()),
                                 run_event_);
}

void VuCore::run() {
    // Fast float arithmetic rounds as the PS2 does only in the host mode set for it.
    std::optional<host_float::Ps2Rounding> rounding;
    if (!exact_vu_floats()) {
        rounding.emplace();
    }
    event_.reset();
    if (std::exchange(ending_, false)) {
        running_ = false; // The end of the burst its program ended in
    }
    pump_kick();

    // A burst runs no further than the next write to its memory that's due, so that what it
    // loads after then sees it.
    u32 limit = burst_instructions;
    if (next_write) {
        if (const std::optional<Tick> due = next_write(); due && *due > scheduler_.now()) {
            limit = std::clamp<u32>(
                static_cast<u32>((*due - scheduler_.now()) / ticks_per_ee_cycle), 1, limit);
        }
    }
    const bool was_running = running_;
    const auto [cycles, stalled] = run_cycles(limit);
    hold_end(was_running && !running_ && cycles > 1);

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
    if (std::exchange(ending_, false)) {
        running_ = false;
    }
    std::optional<host_float::Ps2Rounding> rounding;
    if (!exact_vu_floats()) {
        rounding.emplace();
    }
    for (u32 pairs = 0; running_ && pairs < most_pairs; ++pairs) {
        // Compiled blocks run here as in run(), whole and within what's left, so a program
        // that never ends stops where stepping would have stopped it.
        if (jit_ && !branch_pending_ && !stop_after_next_) {
            const VuJit::Block* block =
                jit_->block_at(pc_ & (code_bytes() - 1), unit_.code().bytes());
            if (block != nullptr && block->pairs != 0 && block->pairs <= most_pairs - pairs) {
                const u64 ran = block->code(this, &unit_.registers(), pc_, most_pairs - pairs);
                pc_ = static_cast<u32>(ran);
                if ((ran >> 32) != 0) {
                    pairs += static_cast<u32>(ran >> 32) - 1;
                    continue;
                }
            }
        }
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

    // The pair waits for what it reads, then for what lands meanwhile.
    const VuAccess access = vu_access(lower, upper);
    wait_for_operands(access);
    settle_results();

    if ((upper & upper_flag_load_i) == 0 && lower != lower_nop) {
        run_lower(lower);
    }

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
    note_results(access);
    record_flags();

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
        // What's still on its way lands before anything outside can look.
        land_q();
        land_p();
    } else if ((upper & upper_flag_end) != 0) {
        stop_after_next_ = true;
    }
    return true;
}

namespace {

constexpr u32 op_div = 0x3BC;
constexpr u32 op_sqrt = 0x3BD;
constexpr u32 op_rsqrt = 0x3BE;
constexpr u32 op_waitq = 0x3BF;
constexpr u32 op_waitp = 0x7BF;

// Cycles from issue until the result can be read, from the VU manual, as PCSX2 tables them.
u32 fdiv_latency(u32 op) {
    return op == op_rsqrt ? 13 : 7;
}

std::optional<u32> efu_latency(u32 op) {
    switch (op) {
    case 0x73C: return 11; // ESADD
    case 0x73D: return 18; // ERSADD
    case 0x73E: return 18; // ELENG
    case 0x73F: return 24; // ERLENG
    case 0x77C:            // EATANxy
    case 0x77D: return 54; // EATANxz
    case 0x77E: return 12; // ESUM
    case 0x7BC: return 12; // ESQRT
    case 0x7BD: return 18; // ERSQRT
    case 0x7BE: return 12; // ERCPR
    case 0x7FC: return 29; // ESIN
    case 0x7FD: return 54; // EATAN
    case 0x7FE: return 44; // EEXP
    default: return std::nullopt;
    }
}

} // namespace

u32 VuJitCalls::division_latency(u32 raw) {
    return fdiv_latency(raw & 0x7FF);
}

constexpr u64 flag_latency = 4;

// The flags an instruction reading them sees: as the last pair four or more cycles ago left them.
VuCore::Flags VuCore::visible_flags() const {
    const VuRegisters& registers = unit_.registers();
    const Flags* best = nullptr;
    for (const Flags& entry : registers.flag_history) {
        if (entry.stamp != 0 && entry.stamp + flag_latency <= registers.cycle + 1 &&
            (best == nullptr || entry.stamp > best->stamp)) {
            best = &entry;
        }
    }
    return best != nullptr ? *best : flags_at_start_;
}

// A pair stalls until every field and VI it reads is ready.
void VuCore::wait_for_operands(const VuAccess& access) {
    VuRegisters& registers = unit_.registers();
    u64 ready = registers.cycle;
    for (u32 n = 0; n < access.read_count; ++n) {
        const VuAccess::Fields& fields = access.reads[n];
        for (u32 lane = 0; lane < 4; ++lane) {
            if (((fields.lanes >> (3 - lane)) & 1) != 0) {
                ready = std::max(ready, registers.vf_ready[fields.reg][lane]);
            }
        }
    }
    for (u32 reg = 1; reg < 16; ++reg) {
        if (((access.vi_reads >> reg) & 1) != 0) {
            ready = std::max(ready, registers.vi_ready[reg]);
        }
    }
    registers.cycle = ready;
}

// What the pair writes is ready four cycles after it issued.
void VuCore::note_results(const VuAccess& access) {
    VuRegisters& registers = unit_.registers();
    const u64 ready = registers.cycle + vu_result_latency;
    for (u32 n = 0; n < access.write_count; ++n) {
        const VuAccess::Fields& fields = access.writes[n];
        for (u32 lane = 0; lane < 4; ++lane) {
            if (((fields.lanes >> (3 - lane)) & 1) != 0) {
                registers.vf_ready[fields.reg][lane] = ready;
            }
        }
    }
    for (u32 reg = 1; reg < 16; ++reg) {
        if (((access.vi_loads >> reg) & 1) != 0) {
            registers.vi_ready[reg] = ready;
        }
    }
}

// The end of a pair, as compiled code does it too.
void VuCore::record_flags() {
    VuRegisters& registers = unit_.registers();
    const u64 stamp = ++registers.cycle;
    Flags& entry = registers.flag_history[stamp % registers.flag_history.size()];
    entry.stamp = stamp;
    entry.mac = registers.mac;
    entry.status = registers.status;
    entry.clipping = registers.clipping;
}

// Q or P whose time has come.
void VuCore::settle_results() {
    if (q_pending_ && unit_.registers().cycle >= q_ready_at_) {
        land_q();
    }
    if (p_pending_ && unit_.registers().cycle >= p_ready_at_) {
        land_p();
    }
}

void VuCore::land_q() {
    if (q_pending_) {
        unit_.registers().q = q_pending_value_;
        q_pending_ = false;
        update_settle_at();
    }
}

void VuCore::land_p() {
    if (p_pending_) {
        unit_.registers().p = p_pending_value_;
        p_pending_ = false;
        update_settle_at();
    }
}

void VuCore::update_settle_at() {
    settle_at_ = std::min(q_pending_ ? q_ready_at_ : ~u64{0}, p_pending_ ? p_ready_at_ : ~u64{0});
}

// A lower instruction, with the division unit's and the EFU's latency: a new one, or WAITQ or
// WAITP, waits for the last to finish, and a result lands only when its time comes.
void VuCore::run_lower(u32 lower) {
    VuRegisters& registers = unit_.registers();
    const u32 op = bits(lower, 31, 25) == lower_group ? lower & 0x7FF : 0;
    const bool fdiv = op == op_div || op == op_sqrt || op == op_rsqrt;
    const std::optional<u32> efu = op != 0 ? efu_latency(op) : std::nullopt;

    if ((fdiv || op == op_waitq) && q_pending_) {
        unit_.registers().cycle = std::max(unit_.registers().cycle, q_ready_at_);
        land_q();
    }
    if ((efu || op == op_waitp) && p_pending_) {
        // The EFU takes a new instruction, and lets WAITP go, a cycle before MFP can see its
        // result, unlike the division unit, as a PS2 shows: EFU and WAITP rounds take exactly
        // the latency.
        unit_.registers().cycle = std::max(unit_.registers().cycle, p_ready_at_ - 1);
        land_p();
    }

    // The flag tests and FCGET read the flags as they were four cycles ago.
    const u32 opcode = bits(lower, 31, 25);
    const bool reads_flags = opcode == 0x10 || (opcode >= 0x12 && opcode <= 0x14) ||
                             opcode == 0x16 || opcode == 0x17 || opcode == 0x18 || opcode == 0x1A ||
                             opcode == 0x1B || opcode == 0x1C;
    const u32 q_before = registers.q;
    const u32 p_before = registers.p;
    if (reads_flags) {
        const Flags now{.mac = registers.mac, .status = registers.status,
                        .clipping = registers.clipping};
        const Flags seen = visible_flags();
        registers.mac = seen.mac;
        registers.status = seen.status;
        registers.clipping = seen.clipping;
        execute_lower(lower);
        registers.mac = now.mac;
        registers.status = now.status;
        registers.clipping = now.clipping;
    } else {
        execute_lower(lower);
    }
    // FCSET and FSSET write the flags themselves, not through the arithmetic's pipeline, so the
    // tests see what they wrote straight away.
    if (opcode == 0x11 || opcode == 0x15) {
        for (Flags* flags : {&flags_at_start_}) {
            flags->clipping = registers.clipping;
            flags->status = registers.status;
        }
        for (Flags& entry : registers.flag_history) {
            entry.clipping = registers.clipping;
            entry.status = registers.status;
        }
    }
    if (fdiv) {
        q_pending_value_ = registers.q;
        registers.q = q_before;
        q_ready_at_ = unit_.registers().cycle + fdiv_latency(op);
        q_pending_ = true;
    }
    if (efu) {
        p_pending_value_ = registers.p;
        registers.p = p_before;
        p_ready_at_ = unit_.registers().cycle + *efu;
        p_pending_ = true;
    }
    update_settle_at();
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
    case 0x7BF: return true; // WAITP, which run_lower() waits for
    default: break;
    }

    if ((raw & 0x7FF) >= 0x73C) {
        execute_efu(raw);
        return true;
    }
    return execute_vu_arithmetic(unit_, raw);
}

namespace {

u32 bits_of(float value) { return std::bit_cast<u32>(value); }

// The sum of k[i] * t^powers[i] in PS2 arithmetic, each power by repeated multiplication and the
// terms added from the lowest: ESIN this way matches a PS2 in 479 of 480 results (vu-probe's
// values-esin), where nesting the products or the host's arithmetic gets fewer than half.
u32 series(u32 t, const float* k, const int* powers, int terms) {
    using namespace ps2_float;
    u32 sum = 0;
    for (int i = 0; i < terms; ++i) {
        u32 power = 0x3F800000;
        for (int j = 0; j < powers[i]; ++j) {
            power = multiply(power, t).value;
        }
        sum = add(sum, multiply(bits_of(k[i]), power).value).value;
    }
    return sum;
}

// The EFU's series, as the VU manual gives them.
constexpr float sin_k[] = {1.0f, -0.166666567325592f, 0.008333025500178f, -0.000198074136279f,
                           0.000002601886990f};
constexpr int sin_p[] = {1, 3, 5, 7, 9};
constexpr float exp_k[] = {1.0f, 0.249998688697815f, 0.031257584691048f, 0.002591371303424f,
                           0.000171562001924f, 0.000005430199963f, 0.000000690600018f};
constexpr int exp_p[] = {0, 1, 2, 3, 4, 5, 6};

} // namespace

void VuCore::execute_efu(u32 raw) {
    VuRegisters& registers = unit_.registers();
    const VuVector& source = registers.vf[bits(raw, 15, 11)];

    // Sums and series in PS2 arithmetic, which rounds toward zero: ESADD and ESUM then match a
    // PS2's in every one of 480 results (scripts/vu-probe's values- suites). Divisions and roots
    // as the host rounds them, nearer than truncating to the EFU's own, whose last bit varies by
    // no threshold found, but square roots truncated, which are nearer still; EATAN by the host too, as the manual's series is only near for
    // arguments near 1, where a PS2's is near everywhere.
    using namespace ps2_float;
    const u32 rx = source[0], ry = source[1], rz = source[2], rw = source[3];
    const u32 field = source[bits(raw, 22, 21)];
    const u32 sum_of_squares =
        add(add(multiply(rx, rx).value, multiply(ry, ry).value).value, multiply(rz, rz).value).value;
    const float squares = std::bit_cast<float>(sum_of_squares);
    const float value = std::bit_cast<float>(field);

    u32 result = 0;
    switch (raw & 0x7FF) {
    case 0x73C: result = sum_of_squares; break;                               // ESADD
    case 0x73D: result = bits_of(1.0f / squares); break;                      // ERSADD
    case 0x73E: result = square_root(sum_of_squares).value; break;            // ELENG
    case 0x73F: result = bits_of(1.0f / std::sqrt(squares)); break;           // ERLENG
    case 0x77C: result = bits_of(std::atan2(std::bit_cast<float>(ry), std::bit_cast<float>(rx)));
        break;                                                                // EATANxy
    case 0x77D: result = bits_of(std::atan2(std::bit_cast<float>(rz), std::bit_cast<float>(rx)));
        break;                                                                // EATANxz
    case 0x77E: result = add(add(add(rx, ry).value, rz).value, rw).value; break; // ESUM
    case 0x7BC: result = square_root(field).value; break;                     // ESQRT
    case 0x7BD: result = bits_of(1.0f / std::sqrt(value)); break;             // ERSQRT
    case 0x7BE: result = bits_of(1.0f / value); break;                        // ERCPR
    case 0x7FC: result = series(field, sin_k, sin_p, 5); break;               // ESIN
    case 0x7FD: result = bits_of(std::atan(value)); break;                    // EATAN
    case 0x7FE: {                                                             // EEXP
        // exp(-x) as 1 / (the series for exp(x / 4))^4, within 17 in the last place of a PS2's
        // for x from 0 to 8, where the host's exp was thousands out past 4.
        const u32 e = series(field, exp_k, exp_p, 7);
        const u32 e2 = multiply(e, e).value;
        result = bits_of(1.0f / std::bit_cast<float>(multiply(e2, e2).value));
        break;
    }
    default:
        if (warned_(raw & 0x7FF)) {
            logging::warn("vu", "unknown EFU instruction {:#010x}", raw);
        }
        return;
    }
    registers.p = result;
}
