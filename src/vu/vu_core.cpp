#include "vu/vu_core.h"

#include "vu/vu_capture.h"

#include "common/bits.h"
#include "common/host_float.h"
#include "common/ps2_float.h"
#include "vu/vu_arithmetic.h"
#include "vu/vu_hazards.h"
#include "vu/vu_jit.h"
#include "vu/vu_lower.h"

#include <algorithm>
#include <bit>
#include <cassert>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <format>
#include <string_view>

namespace {

constexpr u32 clip_mask = 0xFFFFFF;
constexpr u32 sticky_mask = 0xFC0;
constexpr u32 status_mask = 0xFFF;

constexpr u32 instruction_size = vu_pair_size;
constexpr u32 quadword_size = 16;
// PATH1's pace: a quadword every three cycles (vu-hardware.md, "XGKICK's pace").
constexpr u64 kick_quadword_cycles = 3;
constexpr Tick kick_quadword_ticks = kick_quadword_cycles * ticks_per_ee_cycle;
// Unknown lower instructions are warned about once each, apart from unknown upper ones.
constexpr u32 unknown_lower_key = 1u << 20;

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
    : decoded_((index == 0 ? units.vu0() : units.vu1()).code().size() / instruction_size),
      scheduler_{scheduler},
      run_event_{scheduler.register_event(std::format("vu{}.run", index), [this](u32) { run(); })},
      units_{units}, unit_{index == 0 ? units.vu0() : units.vu1()}, index_{index} {}

VuCore::~VuCore() = default;

void VuCore::use_jit(bool use) {
    if (use && !jit_) {
        // VU0's data has VU1's registers in it, which its compiled code leaves to read_data().
        // VU0's code memory is written straight from the EE's bus, uncounted, so only VU1's
        // blocks are linked.
        jit_ = std::make_unique<VuJit>(unit_.data().bytes(), &settle_at_, index_ == 0,
                                       index_ == 1 ? unit_.code_writes() : nullptr,
                                       index_ == 1 ? &kick_reading_ : nullptr);
    } else if (!use) {
        jit_.reset();
    }
}

void VuJitCalls::lower(VuCore* core, u32 raw, u32 op, u32 next_pc) {
    core->pc_ = next_pc;
    core->run_lower(static_cast<VuLowerOp>(op), raw);
}

void VuJitCalls::read_window(VuCore* core, u32 quadword, u32* into) {
    for (u32 lane = 0; lane < 4; ++lane) {
        into[lane] = core->read_data(quadword, lane);
    }
}

void VuJitCalls::write_window_vector(VuCore* core, u32 quadword, u32 dest, u32 fs) {
    const VuVector value = core->unit_.registers().vf[fs];
    for (u32 lane = 0; lane < 4; ++lane) {
        if (((dest >> (3 - lane)) & 1) != 0) {
            core->write_data(quadword, lane, value[lane]);
        }
    }
}

void VuJitCalls::write_window_integer(VuCore* core, u32 quadword, u32 dest, u32 it) {
    const u32 value = core->unit_.registers().vi[it];
    for (u32 lane = 0; lane < 4; ++lane) {
        if (((dest >> (3 - lane)) & 1) != 0) {
            core->write_data(quadword, lane, value);
        }
    }
}

void VuJitCalls::read_kick(VuCore* core) {
    core->read_kick_now();
}

void VuJitCalls::settle(VuCore* core) {
    core->settle_results();
}

void VuJitCalls::wait_q(VuCore* core) {
    if (core->q_pending_) {
        VuRegisters& registers = core->unit_.registers();
        const u64 before = registers.cycle;
        registers.cycle = std::max(registers.cycle, core->q_ready_at_);
        core->waited_from(before);
        core->land_q();
    }
}

void VuJitCalls::wait_p(VuCore* core) {
    if (core->p_pending_) {
        VuRegisters& registers = core->unit_.registers();
        const u64 before = registers.cycle;
        registers.cycle = std::max(registers.cycle, core->p_ready_at_ - 1); // See run_lower()
        core->waited_from(before);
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
    schedule_at(scheduler_.now() + delay);
}

void VuCore::schedule_at(Tick time) {
    // One run pending at a time: a GIF making room during a run may have asked for one already.
    if (event_) {
        scheduler_.cancel(*event_);
    }
    event_ = scheduler_.schedule(std::max(time, scheduler_.now()), run_event_);
}

void VuCore::start(u32 address, Tick delay) {
    if (running_) {
        return;
    }
    begin_program(address);
    if (!event_) {
        schedule(delay);
    }
}

void VuCore::begin_program(u32 address) {
    {
        const VuRegisters& registers = unit_.registers();
        flags_at_start_ = {
            .mac = registers.mac, .status = registers.status, .clipping = registers.clipping};
        unit_.registers().flag_history = {};
    }

    running_ = true;
    stop_after_next_ = false;
    branch_pending_ = false;
    pc_ = address;
    if (index_ == 1) {
        capture_vu_program(unit_, address, top_, itop_);
    }
}

u32 VuCore::resume_address() const {
    return unit_.registers().tpc * instruction_size;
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

    // PATH1 reads what's due before this cycle first; what's due in it reads what's stored.
    if (kick_reading_) {
        read_kick_now();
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
    kick_reading_ = true;
    kick_by_time_ = false;
    kick_due_ = unit_.registers().cycle;
    kick_read_ = 0;
    if (kick_directly) {
        // A PS2 reads each quadword before the program can write over it, so the packet read
        // whole now is what PATH1 would have read. A packet that goes on past data memory, as the
        // BIOS's first does into what its next program writes, goes on at PATH1's pace.
        constexpr u32 most_at_once = 1024;
        bool direct = true;
        for (u32 n = 0; kick_reading_ && n < most_at_once; ++n) {
            const u128 quadword = read_kick_quadword();
            direct = direct && kick_directly(quadword);
            if (!direct) {
                kick_unsent_.push_back(quadword);
            }
        }
        kick_active_ = kick_reading_ || !kick_unsent_.empty();
        if (kicked_directly) {
            kicked_directly();
        }
    }
}

// Sends what PATH1 has read to the GIF, as many quadwords a burst as it ever has: the GIF's
// timing is as it was, and only what's read follows the PS2's pace.
void VuCore::pump_kick() {
    if (!kick_active_) {
        return;
    }
    u32 moved = 0;
    for (; moved < burst_kick_quadwords_ && !kick_unsent_.empty(); ++moved) {
        if (gif_output.full()) {
            return;
        }
        gif_output.try_push(kick_unsent_.front());
        kick_unsent_.pop_front();
    }
    // What's due now goes straight to the GIF. What's left due stays unread until the next
    // pump, as nothing writes over it before reading what's due first.
    const u64 now = kick_by_time_ ? scheduler_.now() : unit_.registers().cycle;
    for (; moved < burst_kick_quadwords_ && kick_reading_ && kick_due_ < now; ++moved) {
        if (gif_output.full()) {
            return;
        }
        gif_output.try_push(read_kick_quadword());
    }
    kick_active_ = kick_reading_ || !kick_unsent_.empty();
}

// PATH1 reads what's due before VU1's current cycle, which a store at that cycle comes after.
void VuCore::read_kick_now() {
    read_kick(kick_by_time_ ? tick_of(unit_.registers().cycle) : unit_.registers().cycle);
}

// With VU1 stopped at `now`, or waiting on a second XGKICK, PATH1 goes on by time.
void VuCore::kick_by_time(Tick now) {
    if (!kick_reading_ || kick_by_time_) {
        return;
    }
    const u64 cycle = unit_.registers().cycle;
    read_kick(cycle);
    kick_due_ = now + (kick_due_ - std::min(kick_due_, cycle)) * ticks_per_ee_cycle;
    kick_by_time_ = true;
}

// PATH1 reads the packet's quadwords due before `before`, by cycle or by time, each tag telling
// how far the packet goes, until the last packet's end. A write at the same time as a read
// comes first.
void VuCore::read_kick(u64 before) {
    while (kick_reading_ && kick_due_ < before) {
        kick_unsent_.push_back(read_kick_quadword());
    }
}

// PATH1 reads its next quadword, which is due.
u128 VuCore::read_kick_quadword() {
    // PATH1 goes on round data memory until a packet ends, as the BIOS's first packet goes on
    // into what its next program writes, 200,000 cycles later; one that never ends stops
    // somewhere, as nothing else would.
    constexpr u32 most_quadwords = 1u << 22;
    u128 quadword;
    const auto memory = unit_.data().bytes();
    std::memcpy(&quadword, memory.data() + (kick_address_ * quadword_size & (memory.size() - 1)),
                sizeof(quadword));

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

    kick_address_ += 1;
    ++kick_read_;
    kick_due_ += kick_by_time_ ? kick_quadword_ticks : kick_quadword_cycles;
    if ((kick_quadwords_left_ == 0 && kick_last_packet_) || kick_read_ >= most_quadwords) {
        kick_reading_ = false;
    }
    return quadword;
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
        // VU1's block runs whole, and may carry the burst past its end, which moves where the
        // next one starts, and lets it load what a write due inside it hasn't yet changed: the
        // playable emulator's time, not the reference's (docs/layers.md). VU0's must fit what's
        // left, or it's stepped, as stopping there costs VU0 nothing. A block can't start while
        // a branch or the end is pending, since it has neither.
        if (jit_ && !branch_pending_ && !stop_after_next_) {
            const VuJit::Block* block =
                jit_->block_at(pc_ & (code_bytes() - 1), unit_.code().bytes());
            if (block != nullptr && block->pairs != 0 &&
                (index_ == 1 || block->pairs <= limit - cycles_so_far())) {
                const u64 ran = jit_->run(*block, this, &unit_.registers(), pc_,
                                          limit - cycles_so_far(), started + limit);
                pc_ = static_cast<u32>(ran);
                continue;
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
    catch_up_program(time);
    // And PATH1 reads what's due before the write.
    if (kick_reading_) {
        read_kick(kick_by_time_ ? time : unit_.registers().cycle);
    }
}

// A VIF's write lands in the cycle before its time, and a PS2 holds it while the program's pair
// there uses the data memory itself (experiments/2026-12-04/vif-joint: LQ and SQ measured, the
// other loads and stores taken to do the same).
Tick VuCore::write_time(Tick time) {
    for (;; time += ticks_per_ee_cycle) {
        catch_up_program(time - ticks_per_ee_cycle);
        if (!running_ || ending_ || !event_ || event_->time >= time) {
            return time;
        }
        const u32 lower = read_code(pc_);
        if (!vu_pair_has_lower(lower, read_code(pc_ + 4))) {
            return time;
        }
        switch (decode_vu_lower(lower)) {
        case VuLowerOp::Lq:
        case VuLowerOp::Sq:
        case VuLowerOp::Lqi:
        case VuLowerOp::Sqi:
        case VuLowerOp::Lqd:
        case VuLowerOp::Sqd:
        case VuLowerOp::Ilw:
        case VuLowerOp::Isw:
        case VuLowerOp::Ilwr:
        case VuLowerOp::Iswr: break;
        default: return time;
        }
    }
}

void VuCore::catch_up_program(Tick time) {
    if (!running_ || ending_ || !event_ || event_->time >= time) {
        return;
    }
    const Tick at = event_->time;
    burst_tick_ = at;
    burst_cycle_ = unit_.registers().cycle;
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
    event_ = scheduler_.schedule(
        std::max(at + std::max(cycles, u32{1}) * ticks_per_ee_cycle, scheduler_.now()), run_event_);
}

void VuCore::run() {
    event_.reset();
    const Tick now = scheduler_.now();
    // A burst runs no further than the next write to its memory that's due, so that what it
    // loads after then sees it.
    u32 limit = burst_cycles_;
    if (next_write) {
        if (const std::optional<Tick> due = next_write(); due && *due > now) {
            limit = std::clamp<u32>(static_cast<u32>((*due - now) / ticks_per_ee_cycle), 1, limit);
        } else if (due) {
            // Its VIF is due now and hasn't run: it goes first, as it may write, and this comes
            // back behind it.
            event_ = scheduler_.schedule(now, run_event_);
            return;
        }
    }
    if (run_burst(now, limit) && on_idle) {
        on_idle();
    }
}

// A burst of up to `limit` cycles at `at`, which is the scheduler's time or, in a span, ahead of
// it. Schedules what comes next, and returns whether nothing does: stopped, with PATH1 done.
bool VuCore::run_burst(Tick at, u32 limit) {
    // Fast float arithmetic rounds as the PS2 does only in the host mode set for it.
    std::optional<host_float::Ps2Rounding> rounding;
    if (!exact_vu_floats()) {
        rounding.emplace();
    }
    burst_tick_ = at;
    burst_cycle_ = unit_.registers().cycle;
    if (std::exchange(ending_, false)) {
        running_ = false; // The end of the burst its program ended in
    }
    pump_kick();

    const bool was_running = running_;
    const auto [cycles, stalled] = run_cycles(limit);
    hold_end(was_running && !running_ && cycles > 1);
    if (!running_ || ending_ || stalled) {
        kick_by_time(at + Tick{cycles} * ticks_per_ee_cycle);
    }

    // Stopped, or stalled on an XGKICK, with PATH1 full, it has nothing to do until the GIF
    // makes room, which schedules it again.
    const bool waiting_for_room =
        kick_active_ && gif_output.connected() && gif_output.full() && (!running_ || stalled);
    if (waiting_for_room) {
        return false;
    }
    if ((!running_ || stalled) && kick_by_time_ && kick_reading_ && kick_unsent_.empty()) {
        // Stopped or waiting, with PATH1 still reading: on when a burst's worth has come due, or
        // the packet's end if that's sooner, as a writer lets it read what's due first anyway.
        const u32 next =
            kick_quadwords_left_ == 0 ? 1 : std::min(kick_quadwords_left_, burst_kick_quadwords_);
        // The cycle after it's due, as every event of VU1's falls on a cycle.
        const Tick read_at = kick_due_ + (next - 1) * kick_quadword_ticks;
        const Tick due = read_at - read_at % ticks_per_ee_cycle + ticks_per_ee_cycle;
        schedule_at(at + std::max<Tick>(ticks_per_ee_cycle, due - std::min(due, at)));
        return false;
    }
    if (running_ || kick_active_) {
        const Tick next = at + std::max(cycles, u32{1}) * ticks_per_ee_cycle;
        // In a span, a program that ended in its burst, with PATH1 done, has no event for its
        // end: whoever ran it takes the end up (end_held()) or gives it its event
        // (schedule_held_end()).
        if (holding_ends_ && ending_ && !stalled && !kick_active_) {
            held_end_ = next;
            return false;
        }
        schedule_at(next);
        return false;
    }
    return true;
}

// For a span of its VIF's (docs/granularity.md, C7, stage 4): starts a program and runs its
// first burst there and then, as the event start() schedules would at `at`. Returns when the
// program ended, if it did so in that burst with PATH1 done; its end is then held, with no
// event. Otherwise nothing: it goes on by events, as after start().
std::optional<Tick> VuCore::start_whole(u32 address, Tick at) {
    assert(!running_ && !event_ && !kick_active_ && !held_end_);
    begin_program(address);
    holding_ends_ = true;
    const bool idle = run_burst(at, burst_cycles_);
    holding_ends_ = false;
    if (idle) {
        // It ended within a cycle: held all the same, as it reads as running until `at`.
        running_ = true;
        ending_ = true;
        held_end_ = at;
    }
    return held_end_;
}

// The held end's time has come, for whoever held it: the program has stopped.
void VuCore::end_held() {
    assert(held_end_ && ending_);
    held_end_.reset();
    ending_ = false;
    running_ = false;
}

// The held end gets the event it would have had, where the span is over before it.
void VuCore::schedule_held_end() {
    if (held_end_) {
        schedule_at(*std::exchange(held_end_, std::nullopt));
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
    burst_tick_ = scheduler_.now();
    burst_cycle_ = unit_.registers().cycle;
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
                const u64 ran =
                    jit_->run(*block, this, &unit_.registers(), pc_, most_pairs - pairs);
                pc_ = static_cast<u32>(ran);
                pairs += static_cast<u32>(ran >> 32) - 1;
                continue;
            }
        }
        if (!step()) {
            break; // Waiting for PATH1, which only VU1 has
        }
    }
    if (!running_ || kick_active_) {
        kick_by_time(scheduler_.now());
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

    // The pair waits for what it reads, then for what lands meanwhile.
    DecodedPair& decoded = decoded_[(pc_ & (code_bytes() - 1)) / instruction_size];
    if (!decoded.valid || decoded.lower != lower || decoded.upper != upper) {
        decoded = {
            lower, upper, decode_vu_lower(lower), decode_vu_upper(upper), vu_access(lower, upper),
            true};
    }
    if (decoded.lower_op == VuLowerOp::Xgkick && kick_active_) {
        return false;
    }

    const bool was_stopping = stop_after_next_;
    const bool was_branching = branch_pending_;
    const u32 target = branch_target_;
    const u32 this_pc = pc_;

    branch_pending_ = false;
    pc_ = this_pc + instruction_size;

    const VuAccess& access = decoded.access;
    wait_for_operands(access);
    settle_results();

    if (vu_pair_has_lower(lower, upper)) {
        run_lower(decoded.lower_op, lower);
    }

    if ((upper & 0x7FF) != vu_upper_nop) {
        if (decoded.op.run != nullptr) {
            decoded.op.run(unit_, decoded.op.fields);
        } else if (warned_(upper & 0x7FF)) {
            logging::warn("vu", "unknown upper instruction {:#010x}", upper);
        }
    }
    note_results(access);
    record_flags();

    if ((upper & vu_upper_load_i) != 0) {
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
    } else if ((upper & vu_upper_end) != 0) {
        stop_after_next_ = true;
    }
    return true;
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

// After a wait for Q or P that moved the cycle on from `before`. The history is a ring of eight
// entries placed by their stamps, so a pair ending eight cycles after another, or sixteen,
// takes its place: after a long wait, the entry a test soon after should see, the last pair's
// before the wait, could be gone, and the test saw one older. A wait of four cycles or more
// leaves every entry old enough to be seen, so only the latest can be read again: it's kept
// where a test looks when the ring has nothing old enough, and the ring is emptied.
void VuCore::waited_from(u64 before) {
    VuRegisters& registers = unit_.registers();
    if (registers.cycle < before + flag_latency) {
        return;
    }
    const Flags* latest = nullptr;
    for (const Flags& entry : registers.flag_history) {
        if (entry.stamp != 0 && (latest == nullptr || entry.stamp > latest->stamp)) {
            latest = &entry;
        }
    }
    if (latest != nullptr) {
        flags_at_start_ = *latest;
        registers.flag_history = {};
    }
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
    for (u32 reads = access.vi_reads & 0xFFFEu; reads != 0; reads &= reads - 1) {
        ready = std::max(ready, registers.vi_ready[std::countr_zero(reads)]);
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
    for (u32 loads = access.vi_loads & 0xFFFEu; loads != 0; loads &= loads - 1) {
        registers.vi_ready[std::countr_zero(loads)] = ready;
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
void VuCore::run_lower(VuLowerOp op, u32 lower) {
    VuRegisters& registers = unit_.registers();
    const bool fdiv = vu_lower_divides(op);
    const std::optional<u32> efu = vu_efu_latency(op);

    if ((fdiv || op == VuLowerOp::Waitq) && q_pending_) {
        const u64 before = unit_.registers().cycle;
        unit_.registers().cycle = std::max(before, q_ready_at_);
        waited_from(before);
        land_q();
    }
    if ((efu || op == VuLowerOp::Waitp) && p_pending_) {
        // The EFU takes a new instruction, and lets WAITP go, a cycle before MFP can see its
        // result, unlike the division unit, as a PS2 shows: EFU and WAITP rounds take exactly
        // the latency.
        const u64 before = unit_.registers().cycle;
        unit_.registers().cycle = std::max(before, p_ready_at_ - 1);
        waited_from(before);
        land_p();
    }

    // The flag tests and FCGET read the flags as they were four cycles ago.
    const u32 q_before = registers.q;
    const u32 p_before = registers.p;
    if (vu_lower_reads_flags(op)) {
        const Flags now{
            .mac = registers.mac, .status = registers.status, .clipping = registers.clipping};
        const Flags seen = visible_flags();
        registers.mac = seen.mac;
        registers.status = seen.status;
        registers.clipping = seen.clipping;
        execute_lower(op, lower);
        registers.mac = now.mac;
        registers.status = now.status;
        registers.clipping = now.clipping;
    } else {
        execute_lower(op, lower);
    }
    // FCSET and FSSET write the flags themselves, not through the arithmetic's pipeline, so the
    // tests see what they wrote straight away.
    if (vu_lower_sets_flags(op)) {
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
        q_ready_at_ = unit_.registers().cycle + vu_division_latency(op);
        q_pending_ = true;
    }
    // VU0 has no EFU: on a PS2 its instructions take no time there, and WAITP and MFP don't
    // wait (vu0-hazards). What P then holds isn't measured; here it's the result, at once.
    if (efu && index_ != 0) {
        p_pending_value_ = registers.p;
        registers.p = p_before;
        p_ready_at_ = unit_.registers().cycle + *efu;
        p_pending_ = true;
    }
    update_settle_at();
}

void VuCore::execute_lower(VuLowerOp op, u32 raw) {
    VuRegisters& registers = unit_.registers();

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
    const auto add_to = [&](u32 reg, u32 amount) { set_integer(reg, registers.vi[reg] + amount); };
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
    // The address is read once, and the fields taken are ORed (vu_integer_load_fields()).
    const auto load_integer = [&](u32 address) {
        const u32 fields = vu_integer_load_fields(dest);
        if (fields == 0) {
            return;
        }
        u32 value = 0;
        for (u32 lane = 0; lane < 4; ++lane) {
            if (has_lane(fields, lane)) {
                value |= read_data(address, lane);
            }
        }
        set_integer(it, value);
    };
    const auto store_integer = [&](u32 address) {
        for (u32 lane = 0; lane < 4; ++lane) {
            if (has_lane(dest, lane)) {
                write_data(address, lane, registers.vi[it]);
            }
        }
    };
    const auto link = [&] { set_integer(it, (pc_ + instruction_size) / instruction_size); };

    using Op = VuLowerOp;
    // clang-format off
    switch (op) {
    case Op::Lq: load(ft, registers.vi[is] + imm11); return;
    case Op::Sq: store(registers.vf[fs], registers.vi[it] + imm11); return;
    case Op::Ilw: load_integer(registers.vi[is] + imm11); return;
    case Op::Isw: store_integer(registers.vi[is] + imm11); return;
    case Op::Iaddiu: set_integer(it, registers.vi[is] + imm15); return;
    case Op::Isubiu: set_integer(it, registers.vi[is] - imm15); return;

    case Op::Fceq: set_integer(1, (registers.clipping & clip_mask) == imm24 ? 1 : 0); return;
    case Op::Fcset: registers.clipping = imm24; return;
    case Op::Fcand: set_integer(1, (registers.clipping & imm24) != 0 ? 1 : 0); return;
    case Op::Fcor:
        set_integer(1, ((registers.clipping | imm24) & clip_mask) == clip_mask ? 1 : 0);
        return;
    case Op::Fseq: set_integer(it, (registers.status & status_mask) == imm12 ? 1 : 0); return;
    case Op::Fsset:
        registers.status = (registers.status & ~sticky_mask) | (imm12 & sticky_mask);
        return;
    case Op::Fsand: set_integer(it, registers.status & status_mask & imm12); return;
    case Op::Fsor: set_integer(it, (registers.status & status_mask) | imm12); return;
    case Op::Fmeq: set_integer(it, (registers.mac & 0xFFFF) == registers.vi[is] ? 1 : 0); return;
    case Op::Fmand: set_integer(it, registers.mac & registers.vi[is]); return;
    case Op::Fmor: set_integer(it, (registers.mac & 0xFFFF) | registers.vi[is]); return;
    case Op::Fcget: set_integer(it, registers.clipping & 0xFFF); return;

    case Op::B: jump(branch_to); return;
    case Op::Bal:
        link();
        jump(branch_to);
        return;
    case Op::Jr: jump(registers.vi[is] * instruction_size); return;
    case Op::Jalr: {
        const u32 target = registers.vi[is] * instruction_size;
        link();
        jump(target);
        return;
    }
    // clang-format on
    case Op::Ibeq: branch_if(registers.vi[is] == registers.vi[it]); return;
    case Op::Ibne: branch_if(registers.vi[is] != registers.vi[it]); return;
    case Op::Ibltz: branch_if(signed_vi(is) < 0); return;
    case Op::Ibgtz: branch_if(signed_vi(is) > 0); return;
    case Op::Iblez: branch_if(signed_vi(is) <= 0); return;
    case Op::Ibgez: branch_if(signed_vi(is) >= 0); return;

    case Op::Iadd: set_integer(id, registers.vi[is] + registers.vi[it]); return;
    case Op::Isub: set_integer(id, registers.vi[is] - registers.vi[it]); return;
    case Op::Iaddi:
        set_integer(it, registers.vi[is] + static_cast<u32>(sign_extend<5>(id)));
        return;
    case Op::Iand: set_integer(id, registers.vi[is] & registers.vi[it]); return;
    case Op::Ior: set_integer(id, registers.vi[is] | registers.vi[it]); return;

    case Op::Move: defer_float(ft, dest, registers.vf[fs]); return;
    case Op::Mr32: {
        const VuVector& source = registers.vf[fs];
        defer_float(ft, dest, {source[1], source[2], source[3], source[0]});
        return;
    }
    case Op::Lqi:
        load(ft, registers.vi[is]);
        add_to(is, 1);
        return;
    case Op::Sqi:
        store(registers.vf[fs], registers.vi[it]);
        add_to(it, 1);
        return;
    case Op::Lqd:
        add_to(is, ~u32{0});
        load(ft, registers.vi[is]);
        return;
    case Op::Sqd:
        add_to(it, ~u32{0});
        store(registers.vf[fs], registers.vi[it]);
        return;
    case Op::Mtir: set_integer(it, registers.vf[fs][bits(raw, 22, 21)]); return;
    case Op::Mfir: {
        const auto value = static_cast<u32>(static_cast<s32>(static_cast<s16>(registers.vi[is])));
        defer_float(ft, dest, {value, value, value, value});
        return;
    }
    case Op::Ilwr: load_integer(registers.vi[is]); return;
    case Op::Iswr: store_integer(registers.vi[is]); return;
    case Op::Mfp: {
        const u32 p = registers.p;
        defer_float(ft, dest, {p, p, p, p});
        return;
    }
    case Op::Xtop: set_integer(it, top_); return;
    case Op::Xitop: set_integer(it, itop_); return;
    case Op::Xgkick:
        if (gif_output.connected()) {
            begin_kick(registers.vi[is]);
        }
        return;
    case Op::Waitp:
        return; // Which run_lower() waits for

    // The division unit's, WAITQ and the random numbers, which share the upper instructions'
    // decoding as macro instructions do.
    case Op::Div:
    case Op::Sqrt:
    case Op::Rsqrt:
    case Op::Waitq:
    case Op::Rnext:
    case Op::Rget:
    case Op::Rinit:
    case Op::Rxor: execute_vu_arithmetic(unit_, raw); return;

    case Op::Unknown:
        if (warned_(unknown_lower_key | (bits(raw, 31, 25) << 11) | (raw & 0x7FF))) {
            logging::warn("vu", "unknown lower instruction {:#010x}", raw);
        }
        return;
    default: execute_efu(op, raw); return;
    }
}

namespace {

u32 bits_of(float value) {
    return std::bit_cast<u32>(value);
}

// Which operand of a product comes first matters on a PS2, whose multiplier loses a little by
// the second's bits (ps2_float::multiplier_loss), and the EFU's results say which way round
// its products go: a power times a lower power to step up, and in a term the power times the
// coefficient, but for EATAN (experiments/2026-12-02/multiplier).

// ESIN: S1 x + S2 x^3 + ... + S5 x^9 in PS2 arithmetic, each power the last times x squared,
// the terms added from the lowest. All 480 of vu-probe's values-esin come out a console's.
u32 sine(u32 x) {
    using namespace ps2_float;
    static constexpr float k[] = {1.0f, -0.166666567325592f, 0.008333025500178f,
                                  -0.000198074136279f, 0.000002601886990f};
    const u32 squared = multiply(x, x).value;
    u32 sum = 0;
    u32 power = x;
    for (const float coefficient : k) {
        sum = add(sum, multiply(power, bits_of(coefficient)).value).value;
        power = multiply(power, squared).value;
    }
    return sum;
}

// The EFU's series, as the VU manual gives them.
constexpr float exp_k[] = {1.0f,
                           0.249998688697815f,
                           0.031257584691048f,
                           0.002591371303424f,
                           0.000171562001924f,
                           0.000005430199963f,
                           0.000000690600018f};

// The arctangent of numerator / denominator's ratio to one, as EATAN, EATANxy and EATANxz work
// it out: the manual's series T1 t + T2 t^3 + ... + T8 t^15 in t = (y - x) / (y + x), each
// power the last times t squared, in PS2 arithmetic. The terms are added from the lowest up to
// the seventh, then pi/4, then the eighth term last of all, as EEXP adds its one before its
// last term: of every order of adding the nine parts one at a time, that gives the most of a
// console's results at t set exactly, 2,074 of 2,075 (experiments/2026-12-02/efu/
// eatan-chains.cpp, on experiments/models/eatan-grid.py's answers). The constants are the
// manual's but for pi/4, which a PS2 holds a step lower, cut and not rounded: EATAN(1), where
// t is 0, is 0x3F490FDA.
u32 arctangent(u32 y, u32 x) {
    using namespace ps2_float;
    static constexpr u32 k[] = {0x3F7FFFF5, 0xBEAAA61C, 0x3E4C40A6, 0xBE0E6C63,
                                0x3DC577DF, 0xBD6501C4, 0x3CB31652, 0xBB84D7E7};
    static constexpr u32 quarter_pi = 0x3F490FDA;
    const u32 t = divide(add(y, x ^ 0x80000000).value, add(y, x).value).value;
    const u32 squared = multiply(t, t).value;
    u32 sum = 0;
    u32 power = t;
    for (int i = 0; i < 7; ++i) {
        // The coefficient comes first in these terms and the power first in the last, and t
        // cubed is t squared times t: the one choice of all 32,768 that gives 2,074.
        sum = add(sum, multiply(k[i], power).value).value;
        power = i == 0 ? multiply(squared, power).value : multiply(power, squared).value;
    }
    sum = add(sum, quarter_pi).value;
    return add(sum, multiply(power, k[7]).value).value;
}

} // namespace

void VuCore::execute_efu(VuLowerOp op, u32 raw) {
    VuRegisters& registers = unit_.registers();
    const VuVector& source = registers.vf[bits(raw, 15, 11)];

    // Sums and series in PS2 arithmetic, which rounds toward zero: ESADD and ESUM then match a
    // PS2's in every one of 480 results (scripts/vu-probe's values- suites). Divisions and
    // reciprocal roots by the divider DIV and RSQRT use, which a console's EFU shares
    // (docs/hardware/vu-hardware.md, "The divider"); square roots truncated.
    using namespace ps2_float;
    const u32 rx = source[0], ry = source[1], rz = source[2], rw = source[3];
    const u32 field = source[bits(raw, 22, 21)];
    const u32 sum_of_squares =
        add(add(multiply(rx, rx).value, multiply(ry, ry).value).value, multiply(rz, rz).value)
            .value;

    constexpr u32 one = 0x3F800000;
    const Divider by = vu_divider(); // Stepped with exact floats, cut with fast ones

    using Op = VuLowerOp;
    u32 result = 0;
    switch (op) {
    case Op::Esadd: result = sum_of_squares; break;                         // ESADD
    case Op::Ersadd: result = divide(one, sum_of_squares, by).value; break; // ERSADD
    case Op::Eleng: result = square_root(sum_of_squares, by).value; break;  // ELENG
    case Op::Erleng:
        result = reciprocal_square_root(one, sum_of_squares, by).value;
        break;                                                                      // ERLENG
    case Op::Eatanxy: result = arctangent(ry, rx); break;                           // EATANxy
    case Op::Eatanxz: result = arctangent(rz, rx); break;                           // EATANxz
    case Op::Esum: result = add(add(add(rx, ry).value, rz).value, rw).value; break; // ESUM
    case Op::Esqrt: result = square_root(field, by).value; break;                   // ESQRT
    case Op::Ersqrt: result = reciprocal_square_root(one, field, by).value; break;  // ERSQRT
    case Op::Ercpr: result = divide(one, field, by).value; break;                   // ERCPR
    case Op::Esin: result = sine(field); break;                                     // ESIN
    case Op::Eatan: result = arctangent(field, 0x3F800000); break;                  // EATAN
    case Op::Eexp: {                                                                // EEXP
        // 1 / (1 + E1 x + ... + E6 x^6)^4 as a console works it out: the terms from E1 x to
        // E5 x^5, each power the last times x, then the one, then E6 x^6 last of all, the sum
        // squared twice, and the divider's reciprocal. Of every way of adding the seven parts
        // in pairs, that one gives nearly every sum a console's results pick out
        // (experiments/2026-12-02/efu/eexp-trees.cpp): 5,993 of 6,000 results are this sum's
        // reciprocal, cut or a step more, and the divider's fit gets 5,796 of them.
        u32 sum = 0;
        u32 power = field;
        for (int i = 1; i < 6; ++i) {
            sum = add(sum, multiply(power, bits_of(exp_k[i])).value).value;
            power = multiply(power, field).value;
        }
        sum = add(sum, one).value;
        sum = add(sum, multiply(power, bits_of(exp_k[6])).value).value;
        const u32 squared = multiply(sum, sum).value;
        result = divide(one, multiply(squared, squared).value, by).value;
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
