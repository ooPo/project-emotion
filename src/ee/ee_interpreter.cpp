#include "ee/ee_interpreter.h"

#include "common/bits.h"
#include "ee/ee_exceptions.h"
#include "ee/ee_fpu.h"
#include "ee/ee_mmi.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <format>
#include <limits>
#include <utility>

namespace {

// Unwinds a faulting instruction to step(), before it can write any result. This stays within one
// instruction, so it never crosses a fiber switch.
struct GuestException {
    EeException exception;
};

[[noreturn]] void raise(EeException exception) {
    throw GuestException{exception};
}

// SYSCALL and BREAK always raise their exceptions, and are taken without unwinding, which costs
// far more than the rest of the instruction: games make millions of system calls a second.
bool raises_always(EeOp op) {
    return op == EeOp::Syscall || op == EeOp::Break;
}

EeException raised_by(EeOp op) {
    return op == EeOp::Syscall ? EeException::Syscall : EeException::Break;
}

[[noreturn]] void address_error(EeState& state, u32 address, EeException exception) {
    state.cop0[cop0::bad_vaddr] = address;
    raise(exception);
}

constexpr u64 sign_extend_word(u32 value) {
    return static_cast<u64>(static_cast<s64>(static_cast<s32>(value)));
}

constexpr u64 low_doubleword(const EeState& state, u32 reg) {
    return state.gpr[reg].dwords[0];
}

constexpr u32 low_word(const EeState& state, u32 reg) {
    return state.gpr[reg].words[0];
}

constexpr s64 signed_doubleword(const EeState& state, u32 reg) {
    return static_cast<s64>(low_doubleword(state, reg));
}

constexpr s32 signed_word(const EeState& state, u32 reg) {
    return static_cast<s32>(low_word(state, reg));
}

// 64-bit writes leave the upper half alone. The manual says only 128-bit instructions use it, but
// doesn't state this outright, so it should be confirmed on hardware.
void write_gpr(EeState& state, u32 reg, u64 value) {
    if (reg != 0) {
        state.gpr[reg].dwords[0] = value;
    }
}

void write_word(EeState& state, u32 reg, u32 value) {
    write_gpr(state, reg, sign_extend_word(value));
}

// Where a taken branch or jump at `address` goes. Its delay slot is the word after it, and it
// goes on from there, wherever `state.pc` points.
//
// It points elsewhere when this branch is itself the delay slot of a taken branch. Not valid
// MIPS, and a PS2 does a definite thing that goes by where the two sit, as the EE issues
// instructions in pairs from 8-byte boundaries, and not by the kinds of branch
// (scripts/fpu-probe --set branch: two, three and four of BEQ, BEQL, BC1T, BC1TL and J in a
// row, 104 cases). Three rules give all but eight of them:
//
// - Two branches in one pair, the first not itself a slot: the first is dropped and the second
//   goes as if alone, the word after it its delay slot.
// - A branch that starts a pair and is a taken branch's slot, with something other than a
//   branch after it: its target is taken at once, in place of the first's, and nothing runs
//   between.
// - The same with a branch after it in the pair: both are dropped, and the first branch's
//   target is taken (step() does this one, as it has to look at the next word).
//
// The eight: a likely branch a word past a boundary, then two or three plain ones, where a PS2
// runs nothing marked at all, or the fourth's target.
void go_to(EeState& state, u32 address, u32 target) {
    const bool in_taken_slot = state.pc != address + 4;
    state.in_delay_slot = true;
    state.timing.taken = true;
    if (!in_taken_slot) {
        state.next_pc = target;
    } else if ((address & 4) != 0) { // The first branch on the boundary
        state.pc = address + 4;
        state.next_pc = target;
    } else {
        state.jump_to(target);
    }
}

void branch(EeState& state, EeInstruction in, u32 address, bool taken) {
    state.in_delay_slot = true;
    state.timing.taken = taken; // Even to the word after its slot, which addresses can't tell
    if (taken) {
        go_to(state, address, address + 4 + (static_cast<u32>(in.signed_immediate()) << 2));
    }
}

void jump(EeState& state, u32 address, u32 target) {
    go_to(state, address, target);
}

void branch_likely(EeState& state, EeInstruction in, u32 address, bool taken) {
    if (taken) {
        branch(state, in, address, true);
    } else {
        state.jump_to(state.next_pc);
    }
}

void link(EeState& state, u32 reg, u32 address) {
    write_word(state, reg, address + 8);
}

[[noreturn]] void fault(u32 address, std::string_view reason) {
    throw EeFault{std::format("{} at {:#010x}", reason, address)};
}

EeException mmu_exception(EeMmuFault fault, EeAccess access) {
    const bool storing = access == EeAccess::Store;

    switch (fault) {
    case EeMmuFault::AddressError:
        return storing ? EeException::AddressErrorStore : EeException::AddressErrorLoad;
    case EeMmuFault::TlbRefill:
        return storing ? EeException::TlbRefillStore : EeException::TlbRefillLoad;
    case EeMmuFault::TlbInvalid:
        return storing ? EeException::TlbInvalidStore : EeException::TlbInvalidLoad;
    case EeMmuFault::TlbModified: return EeException::TlbModified;
    }
    return EeException::TlbModified;
}

void trap(bool taken) {
    if (taken) {
        raise(EeException::Trap);
    }
}

[[noreturn]] void coprocessor_unusable(EeState& state, u32 coprocessor) {
    state.cop0[cop0::cause] = with_bits(state.cop0[cop0::cause], 29, 28, coprocessor);
    raise(EeException::CoprocessorUnusable);
}

void require_cop0(EeState& state) {
    if (!ee_kernel_mode(state) && (state.cop0[cop0::status] & cop0::status_cu0) == 0) {
        coprocessor_unusable(state, 0);
    }
}

void require_cop1(EeState& state) {
    if ((state.cop0[cop0::status] & cop0::status_cu1) == 0) {
        coprocessor_unusable(state, 1);
    }
}

void set_interrupts_enabled(EeState& state, bool enabled) {
    u32& status = state.cop0[cop0::status];
    if (ee_kernel_mode(state) || (status & cop0::status_edi) != 0) {
        status = enabled ? status | cop0::status_eie : status & ~cop0::status_eie;
    }
}

void return_from_exception(EeState& state) {
    u32& status = state.cop0[cop0::status];
    if ((status & cop0::status_erl) != 0) {
        change_ee_counting(state, [&] { status &= ~cop0::status_erl; });
        state.jump_to(state.cop0[cop0::error_epc]);
    } else {
        change_ee_counting(state, [&] { status &= ~cop0::status_exl; });
        state.jump_to(state.cop0[cop0::epc]);
    }
}

template <class T> u64 add_checked(T a, T b) {
    T sum;
    if (__builtin_add_overflow(a, b, &sum)) {
        raise(EeException::Overflow);
    }
    return static_cast<u64>(static_cast<s64>(sum));
}

template <class T> u64 subtract_checked(T a, T b) {
    T difference;
    if (__builtin_sub_overflow(a, b, &difference)) {
        raise(EeException::Overflow);
    }
    return static_cast<u64>(static_cast<s64>(difference));
}

} // namespace

namespace {

// What a load waits, measured with scripts/ee-timing (docs/hardware/ee-hardware.md), beyond the
// cycle every instruction takes. Without the full timing, loads that hit or miss the data cache
// aren't modelled: no cache is, so cached memory and the scratchpad cost nothing more. Stores,
// HI and LO and the multipliers wait by ee_timing.h's rules either way.
constexpr u32 register_read_wait = 9;      // INTC, the timers, the DMAC and SIF: 10 in all
constexpr u32 gif_register_read_wait = 15; // GIF_STAT: 16
constexpr u32 gs_register_read_wait = 83;  // The GS's CSR: 84
constexpr u32 uncached_read_wait = 29;     // Main memory, uncached: 30
// Main memory, uncached-accelerated: a whole line comes in at once, about 57 cycles for 16 words
// read in order, then words of that line wait nothing more.
constexpr u32 accelerated_line_wait = 38;

constexpr u32 main_memory_end = 0x10000000;
constexpr u32 gif_registers = 0x10003000;
constexpr u32 gif_registers_end = 0x10003800;
constexpr u32 gs_registers = 0x12000000;
constexpr u32 gs_registers_end = 0x12002000;
constexpr u32 line_bits = 6;

} // namespace

void EeInterpreter::spend(EeState& state, u32 cycles) {
    remaining_cycles_ -= cycles;
    elapsed_cycles_ += cycles;
    advance_ee_cycles(state, cycles);
}

// The realtime machine's licence: a system call from a thread that has been spinning isn't
// made, and the run ends idle with the EE left at the call, to come to it again after whatever
// interrupts it.
bool EeInterpreter::stop_spinning_thread(EeState& state, EeOp op, u32 address, bool in_delay_slot) {
    if (!skip_spinning_ || op != EeOp::Syscall || in_delay_slot || trace_hook_) {
        return false;
    }
    if (!spinning_.about_to_call(state, address)) {
        return false;
    }
    spinning_.not_made();
    state.pc = address;
    state.next_pc = address + 4;
    skip_rest(0);
    ++spinning_stops_;
    return true;
}

bool EeInterpreter::execute_fetched(EeState& state, EeOp op, EeInstruction in, u32 address,
                                    bool in_delay_slot) {
    if (stop_spinning_thread(state, op, address, in_delay_slot)) {
        return false;
    }
    if (raises_always(op)) {
        executing_ = address;
        if (timed_) {
            state.timing.exception();
        }
        take_ee_exception(state, raised_by(op), address, in_delay_slot);
        return false;
    }
    try {
        execute(state, op, in, address);
    } catch (const GuestException& guest) {
        if (timed_) {
            state.timing.exception();
        }
        take_ee_exception(state, guest.exception, address, in_delay_slot);
        return false;
    }
    return true;
}

std::optional<EeTranslation> EeInterpreter::fetch_translation(EeState& state, u32 address) {
    if (address % 4 != 0) {
        return std::nullopt;
    }
    try {
        return translate(state, address, EeAccess::Fetch);
    } catch (const GuestException&) {
        return std::nullopt;
    }
}

std::optional<EeTranslation> EeInterpreter::data_translation(EeState& state, u32 address,
                                                             EeAccess access) {
    try {
        return translate(state, address, access);
    } catch (const GuestException&) {
        return std::nullopt;
    }
}

u64 EeInterpreter::run(EeState& state, u64 max_cycles) {
    remaining_cycles_ = max_cycles;
    if (start_run(state)) {
        return take_elapsed_cycles();
    }

    while (remaining_cycles_ > 0) {
        if (state.stall != 0) {
            spend_stall(state);
            continue;
        }
        if (!timed_) {
            --remaining_cycles_;
            ++elapsed_cycles_;
        }
        step(state); // With timing, it spends its own first cycle, if any
    }
    return take_elapsed_cycles();
}

// A loop of nothing but NOPs can only end with an interrupt, or for BC0 a change in the DMAC,
// which both only happen between time slices, so the rest of this slice can be spent at once.
void EeInterpreter::skip_idle_loop(EeState& state, u32 branch_address) {
    const u32 target = state.next_pc;

    if (trace_hook_ || target > branch_address || branch_address - target > longest_idle_loop) {
        return;
    }
    for (u32 at = target; at <= branch_address + 4; at += 4) {
        if (at != branch_address && load<u32>(state, at, EeAccess::Fetch) != 0) {
            return;
        }
    }

    skip_rest(0);
    ++idle_skips_;
}

void EeInterpreter::spend_stall(EeState& state) {
    const auto cycles = static_cast<u32>(std::min<u64>(state.stall, remaining_cycles_));
    spend(state, cycles);
    state.stall -= cycles;
}

u64 EeInterpreter::take_elapsed_cycles() {
    return std::exchange(elapsed_cycles_, 0);
}

VectorUnits& EeInterpreter::cop2(EeState& state, u32 address) {
    if ((state.cop0[cop0::status] & cop0::status_cu2) == 0) {
        coprocessor_unusable(state, 2);
    }
    if (vector_units_ == nullptr) {
        fault(address, "COP2 instruction, but no vector units are attached");
    }
    return *vector_units_;
}

void EeInterpreter::step(EeState& state) {
    if (breakpoint_ && state.pc == breakpoint_address_) {
        std::exchange(breakpoint_, nullptr)(state);
    }

    const u32 address = state.pc;
    const bool in_delay_slot = std::exchange(state.in_delay_slot, false);

    if (poll_skip_) {
        poll_skip_->fetched(address);
    }

    if (!timed_) {
        tick_ee_cycle(state);
    }

    if (ee_interrupt_pending(state)) {
        if (timed_) {
            spend(state, 1);
            state.timing.exception();
        }
        spinning_.interrupted();
        take_ee_exception(state, EeException::Interrupt, address, in_delay_slot);
        return;
    }

    const bool armed = ee_breakpoints_armed(state);
    if (armed) [[unlikely]] {
        if (std::exchange(value_hit_, false) || value_hit_after_ != 0) {
            // The value of a load some instructions back: measured, two more run after a load
            // that wasn't in a delay slot, and none after one that was.
            if (value_hit_after_ == 0) {
                take_breakpoint(state, address, in_delay_slot, cop0::bpc::drb);
                return;
            }
            --value_hit_after_;
            value_hit_ = true;
        }
        if (ee_instruction_breakpoint(state, address)) {
            value_hit_ = false;
            take_breakpoint(state, address, in_delay_slot, cop0::bpc::iab_hit);
            return;
        }
    } else {
        value_hit_ = false;
    }

    // A debugger outside the machine, for a program's instructions.
    EeHostDebug* const host = state.host_debug;
    const bool host_armed = host != nullptr && host->armed() && ee_user_mode(state);
    if (host_armed) [[unlikely]] {
        u32 hit = 0;
        bool hold = false;
        if (host->value_hit) {
            hold = host->value_hit_after == 0;
            hit = cop0::bpc::drb;
            host->value_hit = !hold;
            host->value_hit_after -= hold ? 0 : 1;
        }
        if (!hold && host->hold_next && !in_delay_slot) {
            hold = host->pass == 0;
            hit = 0;
            host->hold_next = !hold;
            host->pass -= hold ? 0 : 1;
        }
        if (hold) {
            state.in_delay_slot = in_delay_slot; // As it was: the instruction hasn't run
            host->hold(state, hit);
            return;
        }
    }

    bool issued = false;
    try {
        if (address % 4 != 0) {
            address_error(state, address, EeException::AddressErrorLoad);
        }

        const DecodedWord& word = fetch(state, address);
        const EeInstruction in{word.raw};
        const ee_timing::Decoded timing = word.timing;
        EeOp op = word.op;
        // A branch on an 8-byte boundary that is the delay slot of a taken branch, with a
        // branch after it in its pair, does nothing: the taken branch's target comes next,
        // and neither of the pair counts (see go_to()). Within a page, where the next word can
        // be looked at without more ado.
        if (ee_op_branches(op) && (address & 7) == 0 && state.next_pc != address + 4 &&
            in_delay_slot && (address & 0xFFF) != 0xFFC) {
            const EeOp mate = fetch(state, address + 4).op;
            if (ee_op_branches(mate)) {
                op = EeOp::Sll; // Of $zero: nothing
            }
        }
        bool value_after = false;
        if (armed && data_breakpoint(state, state.debug, op, in, value_after)) [[unlikely]] {
            take_breakpoint(state, address, in_delay_slot,
                            ee_op_stores(op) ? cop0::bpc::dwb : cop0::bpc::drb);
            return;
        }
        bool host_value_after = false;
        if (host_armed && data_breakpoint(state, host->watch, op, in, host_value_after))
            [[unlikely]] {
            state.in_delay_slot = in_delay_slot;
            host->hold(state, ee_op_stores(op) ? cop0::bpc::dwb : cop0::bpc::drb);
            return;
        }
        if (timed_) {
            issue(state, address, timing);
            issued = true;
        }

        if (trace_hook_) {
            trace_hook_(state, address, in.raw);
        }

        state.pc = state.next_pc;
        state.next_pc += 4;

        if (stop_spinning_thread(state, op, address, in_delay_slot)) {
            return;
        }
        if (raises_always(op)) {
            executing_ = address;
            if (timed_) {
                state.timing.exception();
            }
            take_ee_exception(state, raised_by(op), address, in_delay_slot);
            return;
        }
        execute(state, op, in, address);
        if (value_after && ee_data_breakpoint_value(state.debug, low_word(state, in.rt())))
            [[unlikely]] {
            value_hit_ = true;
            value_hit_after_ = in_delay_slot ? 0 : 2;
        }
        if (host_value_after && ee_data_breakpoint_value(host->watch, low_word(state, in.rt())))
            [[unlikely]] {
            host->value_hit = true;
            host->value_hit_after = in_delay_slot ? 0 : 2;
        }
        if (timed_) {
            retire(state, timing, address, in_delay_slot);
            if ((state.perf[0] & 0x80000000) != 0) [[unlikely]] {
                count_ee_instruction(state, in_delay_slot, ee_op_branches(op));
            }
        }
    } catch (const GuestException& guest) {
        if (timed_) {
            if (!issued) {
                spend(state, 1); // A fetch that faults
            }
            state.timing.exception();
        }
        take_ee_exception(state, guest.exception, address, in_delay_slot);
    }
}

void EeInterpreter::take_breakpoint(EeState& state, u32 address, bool in_delay_slot, u32 hit) {
    if (timed_) {
        spend(state, 1);
        state.timing.exception();
    }
    spinning_.interrupted();
    take_ee_breakpoint_exception(state, address, in_delay_slot, hit);
}

bool EeInterpreter::data_breakpoint(const EeState& state, const std::array<u32, 8>& debug, EeOp op,
                                    EeInstruction in, bool& value_after) const {
    const bool store = ee_op_stores(op);
    if (!store && !ee_op_loads(op)) {
        return false;
    }
    u32 at = low_word(state, in.rs()) + static_cast<u32>(in.signed_immediate());
    const bool quadword = op == EeOp::Lq || op == EeOp::Sq || op == EeOp::Lqc2 || op == EeOp::Sqc2;
    if (quadword) {
        at &= ~15u; // Where the access is made; an unaligned one wasn't measured
    }
    bool value_too = false;
    if (!ee_data_breakpoint(state, debug, at, store, value_too)) {
        return false;
    }
    if (!value_too) {
        return true;
    }
    // A value is a general register's low word: the coprocessors' weren't measured, and are let
    // by. A store's is known before it's made, a load's only after.
    const bool general =
        op != EeOp::Lwc1 && op != EeOp::Swc1 && op != EeOp::Lqc2 && op != EeOp::Sqc2;
    if (!general) {
        return false;
    }
    if (!store) {
        value_after = true;
        return false;
    }
    u32 value = low_word(state, in.rt());
    if (op == EeOp::Sb) {
        value &= 0xFF;
    } else if (op == EeOp::Sh) {
        value &= 0xFFFF;
    }
    return ee_data_breakpoint_value(debug, value);
}

const EeInterpreter::DecodedWord& EeInterpreter::fetch(EeState& state, u32 address) {
    constexpr u32 offset_mask = (1u << page_bits) - 1;
    constexpr u32 mode_mask = 0x1F; // KSU, ERL and EXL, as translate() keys its answers.
    constexpr u32 asid_mask = 0xFF;

    const u32 page = address >> page_bits;
    const u32 context =
        (state.cop0[cop0::status] & mode_mask) << 8 | (state.cop0[cop0::entry_hi] & asid_mask);
    if (fetch_page_.page != page || fetch_page_.context != context ||
        fetch_page_.tlb_generation != state.tlb_generation) {
        const EeTranslation target = translate(state, address, EeAccess::Fetch);
        const u32 frame = target.address & ~offset_mask;
        const u8* host = target.scratchpad ? nullptr : bus_.host(frame);
        if (host == nullptr) {
            fetch_page_.page = no_page;
            const u32 raw = load<u32>(state, address, EeAccess::Fetch);
            uncached_word_ = {raw, true, decode_ee(EeInstruction{raw}), ee_timing::decode(raw)};
            return uncached_word_;
        }
        std::vector<DecodedWord>& decoded = decoded_pages_[frame >> page_bits];
        if (decoded.empty()) {
            decoded.resize(words_per_page);
        }
        fetch_page_ = {page, context,       state.tlb_generation, frame, cached_fetch(target),
                       host, decoded.data()};
    }

    const u32 offset = address & offset_mask;
    if (timed_) {
        fetch_address_ = fetch_page_.frame | offset;
        fetch_cached_ = fetch_page_.cached;
    }
    u32 raw;
    std::memcpy(&raw, fetch_page_.host + offset, sizeof(raw));
    DecodedWord& word = fetch_page_.decoded[offset / 4];
    if (!word.valid || word.raw != raw) {
        word = {raw, true, decode_ee(EeInstruction{raw}), ee_timing::decode(raw)};
    }
    return word;
}

// The BIOS's ROM is taken to be cached however it's reached, as its timing isn't measured.
bool EeInterpreter::cached_fetch(const EeTranslation& target) const {
    return target.address >= main_memory_end ||
           (target.cache == EeCacheMode::Cached && !target.scratchpad &&
            bus_.host(target.address) != nullptr);
}

void EeInterpreter::issue(EeState& state, u32 address, const ee_timing::Decoded& decoded) {
    const bool alone_so_far = state.timing.can_pair;
    const ee_timing::Issue issue =
        state.timing.issue(decoded, address, state.cycles, fetch_address_, fetch_cached_);
    if ((state.perf[0] & 0x80000000) != 0) [[unlikely]] {
        // This one joined the last in its cycle, or left it to have issued alone.
        if (issue.spent == 0) {
            count_ee_issue(state, true);
        } else if (alone_so_far) {
            count_ee_issue(state, false);
        }
    }
    if (issue.spent != 0) {
        spend(state, 1);
    }
    state.stall += issue.wait;
    state.timing.stall_at_issue = state.stall;
}

namespace {

// How the program went on from the instruction at `address`, as it left the state.
ee_timing::Flow flow_after(const EeState& state, u32 address, bool in_delay_slot) {
    using ee_timing::Flow;
    if (state.in_delay_slot) {
        return Flow::Branch;
    }
    if (in_delay_slot) {
        return Flow::Slot;
    }
    return state.pc != address + 4 ? Flow::Skipped : Flow::Sequential;
}

} // namespace

void EeInterpreter::retire(EeState& state, const ee_timing::Decoded& d, u32 address,
                           bool in_delay_slot) {
    state.timing.retire(d, address, state.stall, flow_after(state, address, in_delay_slot));
}

EeTranslation EeInterpreter::translate(EeState& state, u32 address, EeAccess access) {
    constexpr u32 offset_mask = (1u << page_bits) - 1;
    constexpr u32 mode_mask = 0x1F; // KSU, ERL and EXL.
    constexpr u32 asid_mask = 0xFF;

    const u32 page = address >> page_bits;
    TranslatedPage& known =
        translated_pages_[static_cast<std::size_t>(access)][page % remembered_pages];
    const u32 context =
        (state.cop0[cop0::status] & mode_mask) << 8 | (state.cop0[cop0::entry_hi] & asid_mask);

    if (known.page == page && known.context == context &&
        known.tlb_generation == state.tlb_generation) {
        return {known.frame | (address & offset_mask), known.scratchpad, known.cache};
    }

    u32& hint = access == EeAccess::Fetch ? fetch_tlb_hint_ : data_tlb_hint_;

    const auto translation = translate_ee(state, address, access, hint);
    if (!translation) {
        record_ee_mmu_fault(state, address, translation.error());
        raise(mmu_exception(translation.error(), access));
    }

    known = {page,
             context,
             state.tlb_generation,
             translation->address & ~offset_mask,
             translation->scratchpad,
             translation->cache};
    return *translation;
}

ee_timing::Memory EeInterpreter::memory_kind(const EeTranslation& target) const {
    using Kind = ee_timing::Memory;
    if (target.scratchpad) {
        return Kind::Scratchpad;
    }
    if (target.address >= main_memory_end || bus_.host(target.address) == nullptr) {
        return Kind::Other;
    }
    switch (target.cache) {
    case EeCacheMode::Cached: return Kind::Cached;
    case EeCacheMode::Uncached: return Kind::Uncached;
    default: return Kind::Accelerated;
    }
}

u32 EeInterpreter::load_wait(const EeTranslation& target, u32& accelerated_line) const {
    const u32 at = target.address;
    if (bus_.host(at) == nullptr) {
        // Registers. Those not measured are taken to wait as INTC's do.
        if (at >= gs_registers && at < gs_registers_end) {
            return gs_register_read_wait;
        }
        if (at >= gif_registers && at < gif_registers_end) {
            return gif_register_read_wait;
        }
        return register_read_wait;
    }
    if (at >= main_memory_end || target.cache == EeCacheMode::Cached) {
        return 0; // The caches, and the BIOS's ROM, whose timing isn't measured
    }
    if (target.cache == EeCacheMode::Uncached) {
        return uncached_read_wait;
    }
    const u32 line = at >> line_bits;
    if (std::exchange(accelerated_line, line) == line) {
        return 0;
    }
    return accelerated_line_wait;
}

void EeInterpreter::wait_for_multiplier(EeState& state, u32 raw) {
    // ee_timing.h's rules for HI and LO and the two multiplier pipes alone, on its scoreboard:
    // an instruction that reads HI and LO waits for them, a MULT for its pipe, not for the last
    // MULT's result. The wait is counted as the instruction's own, after it, which takes the
    // same time.
    const ee_timing::Decoded d = ee_timing::decode(raw);
    ee_timing::State& t = state.timing;
    const u64 now = state.cycles + state.stall;
    u64 at = now;
    for (const u8 source : d.sources) {
        if (source == ee_timing::hilo_register && t.ready[source] > at) {
            at = t.ready[source];
        }
    }
    if (d.multiplier != 0 && t.multiplier_free[d.multiplier - 1] > at) {
        at = t.multiplier_free[d.multiplier - 1];
    }
    state.stall += static_cast<u32>(at - now);
    if (d.multiplier != 0) {
        t.multiplier_free[d.multiplier - 1] = at + ee_timing::multiplier_busy;
    }
    if (d.hilo_latency != 0) {
        t.ready[ee_timing::hilo_register] = at + d.hilo_latency;
    } else if (d.destination == ee_timing::hilo_register) {
        t.ready[ee_timing::hilo_register] = at + d.latency; // MTHI and MTLO
    }
}

template <class T> T EeInterpreter::load(EeState& state, u32 address, EeAccess access) {
    if (address % sizeof(T) != 0) {
        address_error(state, address,
                      access == EeAccess::Store ? EeException::AddressErrorStore
                                                : EeException::AddressErrorLoad);
    }

    const EeTranslation target = translate(state, address, access);
    if (timed_ && access == EeAccess::Fetch) {
        fetch_address_ = target.address;
        fetch_cached_ = cached_fetch(target);
    }
    T value;
    if (target.scratchpad) {
        std::memcpy(&value, state.scratchpad.data() + target.address, sizeof(T));
    } else {
        if (poll_skip_ && !trace_hook_ && access == EeAccess::Load &&
            bus_.host(target.address) == nullptr && pollable_register(target.address)) {
            poll_skip_->read_status(state, executing_);
        }
        value = bus_.read<T>(target.address);
        if (access == EeAccess::Load && !timed_) {
            state.stall += load_wait(target, state.accelerated_line);
        }
    }
    if (timed_ && access != EeAccess::Fetch) {
        // A read for a store, as SWL's, is a read here: its store follows.
        u32 accelerated_line = state.accelerated_line;
        const u32 wait =
            target.scratchpad || access != EeAccess::Load ? 0 : load_wait(target, accelerated_line);
        ee_timing::State& t = state.timing;
        state.stall += t.data(memory_kind(target), target.address, false, sizeof(T), wait,
                              t.issued_at + (state.stall - t.stall_at_issue));
    }
    if constexpr (sizeof(T) <= sizeof(u64)) {
        if (poll_skip_ && access == EeAccess::Load) {
            poll_skip_->loaded(address, sizeof(T), static_cast<u64>(value));
        }
    }
    return value;
}

template <class T> void EeInterpreter::store(EeState& state, u32 address, T value) {
    if (address % sizeof(T) != 0) {
        address_error(state, address, EeException::AddressErrorStore);
    }

    const EeTranslation target = translate(state, address, EeAccess::Store);
    if (timed_) {
        ee_timing::State& t = state.timing;
        state.stall += t.data(memory_kind(target), target.address, true, sizeof(T), 0,
                              t.issued_at + (state.stall - t.stall_at_issue));
    } else if (!target.scratchpad && target.cache != EeCacheMode::Cached) {
        // Without the caches, a store to uncached memory still waits for the bus, and one to
        // uncached-accelerated memory for its buffer, by the same rules.
        state.stall += state.timing.data(memory_kind(target), target.address, true, sizeof(T), 0,
                                         state.cycles + state.stall);
    }
    if (target.scratchpad) {
        std::memcpy(state.scratchpad.data() + target.address, &value, sizeof(T));
    } else {
        bus_.write<T>(target.address, value);
    }
}

void EeInterpreter::load_left(EeState& state, EeInstruction in, u32 address, bool doubleword) {
    const u32 shift = (address % (doubleword ? 8 : 4)) * 8;

    if (doubleword) {
        const u64 memory = load<u64>(state, address & ~7u);
        const u64 kept = low_doubleword(state, in.rt()) & (0x00FFFFFFFFFFFFFF >> shift);
        write_gpr(state, in.rt(), (memory << (56 - shift)) | kept);
    } else {
        const u32 memory = load<u32>(state, address & ~3u);
        const u32 kept = low_word(state, in.rt()) & (0x00FFFFFFu >> shift);
        write_word(state, in.rt(), (memory << (24 - shift)) | kept);
    }
}

void EeInterpreter::load_right(EeState& state, EeInstruction in, u32 address, bool doubleword) {
    const u32 shift = (address % (doubleword ? 8 : 4)) * 8;

    if (doubleword) {
        const u64 memory = load<u64>(state, address & ~7u);
        const u64 kept = low_doubleword(state, in.rt()) & ~(~u64{0} >> shift);
        write_gpr(state, in.rt(), (memory >> shift) | kept);
    } else {
        const u32 memory = load<u32>(state, address & ~3u);
        const u32 kept = low_word(state, in.rt()) & ~(~u32{0} >> shift);
        const u32 merged = (memory >> shift) | kept;

        // Only a load of the whole word reaches the sign bit, so only that one extends it.
        if (shift == 0) {
            write_word(state, in.rt(), merged);
        } else if (in.rt() != 0) {
            state.gpr[in.rt()].words[0] = merged;
        }
    }
}

void EeInterpreter::store_left(EeState& state, EeInstruction in, u32 address, bool doubleword) {
    const u32 shift = (address % (doubleword ? 8 : 4)) * 8;

    if (doubleword) {
        const u32 aligned = address & ~7u;
        const u64 written_mask = ~u64{0} >> (56 - shift);
        const u64 value = low_doubleword(state, in.rt()) >> (56 - shift);
        store<u64>(state, aligned,
                   value | (load<u64>(state, aligned, EeAccess::Store) & ~written_mask));
    } else {
        const u32 aligned = address & ~3u;
        const u32 written_mask = ~u32{0} >> (24 - shift);
        const u32 value = low_word(state, in.rt()) >> (24 - shift);
        store<u32>(state, aligned,
                   value | (load<u32>(state, aligned, EeAccess::Store) & ~written_mask));
    }
}

void EeInterpreter::store_right(EeState& state, EeInstruction in, u32 address, bool doubleword) {
    const u32 shift = (address % (doubleword ? 8 : 4)) * 8;

    if (doubleword) {
        const u32 aligned = address & ~7u;
        const u64 written_mask = ~u64{0} << shift;
        const u64 value = low_doubleword(state, in.rt()) << shift;
        store<u64>(state, aligned,
                   value | (load<u64>(state, aligned, EeAccess::Store) & ~written_mask));
    } else {
        const u32 aligned = address & ~3u;
        const u32 written_mask = ~u32{0} << shift;
        const u32 value = low_word(state, in.rt()) << shift;
        store<u32>(state, aligned,
                   value | (load<u32>(state, aligned, EeAccess::Store) & ~written_mask));
    }
}

void EeInterpreter::execute(EeState& state, EeOp op, EeInstruction in, u32 address) {
    executing_ = address;
    const u32 rs = in.rs();
    const u32 rt = in.rt();
    const u32 rd = in.rd();
    const u32 sa = in.sa();
    const u64 rs_value = low_doubleword(state, rs);
    const u64 rt_value = low_doubleword(state, rt);
    const s64 rs_signed = signed_doubleword(state, rs);
    const s64 rt_signed = signed_doubleword(state, rt);
    const s64 immediate = in.signed_immediate();
    const auto immediate_unsigned = static_cast<u64>(immediate);
    const u32 effective = static_cast<u32>(rs_value + immediate_unsigned);

    if (!timed_) {
        // clang-format off
        switch (op) {
        case EeOp::Mfhi: case EeOp::Mthi: case EeOp::Mflo: case EeOp::Mtlo:
        case EeOp::Mult: case EeOp::Multu: case EeOp::Div: case EeOp::Divu:
        case EeOp::Madd: case EeOp::Maddu: case EeOp::Mult1: case EeOp::Multu1:
        case EeOp::Div1: case EeOp::Divu1: case EeOp::Madd1: case EeOp::Maddu1:
            wait_for_multiplier(state, in.raw);
            break;
        default: break;
        }
        // clang-format on
    }

    switch (op) {
    case EeOp::Sll: write_word(state, rd, low_word(state, rt) << sa); break;
    case EeOp::Srl: write_word(state, rd, low_word(state, rt) >> sa); break;
    case EeOp::Sra: write_word(state, rd, static_cast<u32>(signed_word(state, rt) >> sa)); break;
    case EeOp::Sllv: write_word(state, rd, low_word(state, rt) << (rs_value & 31)); break;
    case EeOp::Srlv: write_word(state, rd, low_word(state, rt) >> (rs_value & 31)); break;
    case EeOp::Srav:
        write_word(state, rd, static_cast<u32>(signed_word(state, rt) >> (rs_value & 31)));
        break;

    case EeOp::Jr: jump(state, address, static_cast<u32>(rs_value)); break;
    case EeOp::Jalr:
        jump(state, address, static_cast<u32>(rs_value));
        link(state, rd, address);
        break;

    case EeOp::Movz:
        if (rt_value == 0) {
            write_gpr(state, rd, rs_value);
        }
        break;
    case EeOp::Movn:
        if (rt_value != 0) {
            write_gpr(state, rd, rs_value);
        }
        break;

    case EeOp::Syscall: raise(EeException::Syscall);
    case EeOp::Break: raise(EeException::Break);

    case EeOp::Cache:
        if (timed_) {
            // Taken as physical without translating it, which could fault: right for kseg0 and
            // kseg1, and for the user space games map onto memory as it lies.
            const u32 at = low_word(state, in.rs()) + static_cast<u32>(in.signed_immediate());
            state.stall += state.timing.cache_op(in.rt(), at & 0x1FFFFFFF);
        }
        break;
    case EeOp::Sync:
    case EeOp::Pref: break;

    case EeOp::Mfhi: write_gpr(state, rd, state.hi.dwords[0]); break;
    case EeOp::Mthi: state.hi.dwords[0] = rs_value; break;
    case EeOp::Mflo: write_gpr(state, rd, state.lo.dwords[0]); break;
    case EeOp::Mtlo: state.lo.dwords[0] = rs_value; break;

    case EeOp::Dsllv: write_gpr(state, rd, rt_value << (rs_value & 63)); break;
    case EeOp::Dsrlv: write_gpr(state, rd, rt_value >> (rs_value & 63)); break;
    case EeOp::Dsrav: write_gpr(state, rd, static_cast<u64>(rt_signed >> (rs_value & 63))); break;

    case EeOp::Mult:
        store_ee_product(
            state, 0, rd,
            static_cast<u64>(s64{signed_word(state, rs)} * s64{signed_word(state, rt)}));
        break;
    case EeOp::Multu:
        store_ee_product(state, 0, rd, u64{low_word(state, rs)} * u64{low_word(state, rt)});
        break;
    case EeOp::Div:
        divide_ee_signed(state, 0, signed_word(state, rs), signed_word(state, rt));
        break;
    case EeOp::Divu: divide_ee_unsigned(state, 0, low_word(state, rs), low_word(state, rt)); break;

    case EeOp::Add:
        write_gpr(state, rd, add_checked<s32>(signed_word(state, rs), signed_word(state, rt)));
        break;
    case EeOp::Addu: write_word(state, rd, low_word(state, rs) + low_word(state, rt)); break;
    case EeOp::Sub:
        write_gpr(state, rd, subtract_checked<s32>(signed_word(state, rs), signed_word(state, rt)));
        break;
    case EeOp::Subu: write_word(state, rd, low_word(state, rs) - low_word(state, rt)); break;
    case EeOp::And: write_gpr(state, rd, rs_value & rt_value); break;
    case EeOp::Or: write_gpr(state, rd, rs_value | rt_value); break;
    case EeOp::Xor: write_gpr(state, rd, rs_value ^ rt_value); break;
    case EeOp::Nor: write_gpr(state, rd, ~(rs_value | rt_value)); break;

    // SA holds a count of bytes, 0 to 15, and MFSA reads that back: MTSA keeps the low four
    // bits of what it's given, MTSAB a count of bytes and MTSAH twice a count of halfwords, as
    // a PS2 shows them (ps2autotests' cpu/ee_simd/funnel).
    case EeOp::Mfsa: write_gpr(state, rd, state.sa); break;
    case EeOp::Mtsa: state.sa = rs_value & 15; break;
    case EeOp::Mtsab: state.sa = (rs_value ^ in.immediate()) & 15; break;
    case EeOp::Mtsah: state.sa = ((rs_value ^ in.immediate()) & 7) * 2; break;

    case EeOp::Slt: write_gpr(state, rd, rs_signed < rt_signed ? 1 : 0); break;
    case EeOp::Sltu: write_gpr(state, rd, rs_value < rt_value ? 1 : 0); break;

    case EeOp::Dadd: write_gpr(state, rd, add_checked<s64>(rs_signed, rt_signed)); break;
    case EeOp::Daddu: write_gpr(state, rd, rs_value + rt_value); break;
    case EeOp::Dsub: write_gpr(state, rd, subtract_checked<s64>(rs_signed, rt_signed)); break;
    case EeOp::Dsubu: write_gpr(state, rd, rs_value - rt_value); break;

    case EeOp::Tge: trap(rs_signed >= rt_signed); break;
    case EeOp::Tgeu: trap(rs_value >= rt_value); break;
    case EeOp::Tlt: trap(rs_signed < rt_signed); break;
    case EeOp::Tltu: trap(rs_value < rt_value); break;
    case EeOp::Teq: trap(rs_value == rt_value); break;
    case EeOp::Tne: trap(rs_value != rt_value); break;
    case EeOp::Tgei: trap(rs_signed >= immediate); break;
    case EeOp::Tgeiu: trap(rs_value >= immediate_unsigned); break;
    case EeOp::Tlti: trap(rs_signed < immediate); break;
    case EeOp::Tltiu: trap(rs_value < immediate_unsigned); break;
    case EeOp::Teqi: trap(rs_signed == immediate); break;
    case EeOp::Tnei: trap(rs_signed != immediate); break;

    case EeOp::Dsll: write_gpr(state, rd, rt_value << sa); break;
    case EeOp::Dsrl: write_gpr(state, rd, rt_value >> sa); break;
    case EeOp::Dsra: write_gpr(state, rd, static_cast<u64>(rt_signed >> sa)); break;
    case EeOp::Dsll32: write_gpr(state, rd, rt_value << (sa + 32)); break;
    case EeOp::Dsrl32: write_gpr(state, rd, rt_value >> (sa + 32)); break;
    case EeOp::Dsra32: write_gpr(state, rd, static_cast<u64>(rt_signed >> (sa + 32))); break;

    case EeOp::Bltz:
        branch(state, in, address, rs_signed < 0);
        skip_poll_loop(state, address);
        break;
    case EeOp::Bgez:
        branch(state, in, address, rs_signed >= 0);
        skip_poll_loop(state, address);
        break;
    case EeOp::Bltzl: branch_likely(state, in, address, rs_signed < 0); break;
    case EeOp::Bgezl: branch_likely(state, in, address, rs_signed >= 0); break;
    case EeOp::Bltzal:
        branch(state, in, address, rs_signed < 0);
        link(state, 31, address);
        break;
    case EeOp::Bgezal:
        branch(state, in, address, rs_signed >= 0);
        link(state, 31, address);
        break;
    case EeOp::Bltzall:
        branch_likely(state, in, address, rs_signed < 0);
        link(state, 31, address);
        break;
    case EeOp::Bgezall:
        branch_likely(state, in, address, rs_signed >= 0);
        link(state, 31, address);
        break;

    case EeOp::J: jump(state, address, ((address + 4) & 0xF0000000) | (in.target() << 2)); break;
    case EeOp::Jal:
        jump(state, address, ((address + 4) & 0xF0000000) | (in.target() << 2));
        link(state, 31, address);
        break;
    case EeOp::Beq:
        branch(state, in, address, rs_value == rt_value);
        if (in.rs() == 0 && in.rt() == 0) {
            skip_idle_loop(state, address);
        }
        skip_poll_loop(state, address);
        break;
    case EeOp::Bne:
        branch(state, in, address, rs_value != rt_value);
        skip_poll_loop(state, address);
        break;
    case EeOp::Blez:
        branch(state, in, address, rs_signed <= 0);
        skip_poll_loop(state, address);
        break;
    case EeOp::Bgtz:
        branch(state, in, address, rs_signed > 0);
        skip_poll_loop(state, address);
        break;
    case EeOp::Beql: branch_likely(state, in, address, rs_value == rt_value); break;
    case EeOp::Bnel: branch_likely(state, in, address, rs_value != rt_value); break;
    case EeOp::Blezl: branch_likely(state, in, address, rs_signed <= 0); break;
    case EeOp::Bgtzl: branch_likely(state, in, address, rs_signed > 0); break;

    case EeOp::Addi:
        write_gpr(state, rt, add_checked<s32>(signed_word(state, rs), in.signed_immediate()));
        break;
    case EeOp::Addiu:
        write_word(state, rt, low_word(state, rs) + static_cast<u32>(in.signed_immediate()));
        break;
    case EeOp::Slti: write_gpr(state, rt, rs_signed < immediate ? 1 : 0); break;
    case EeOp::Sltiu: write_gpr(state, rt, rs_value < immediate_unsigned ? 1 : 0); break;
    case EeOp::Andi: write_gpr(state, rt, rs_value & in.immediate()); break;
    case EeOp::Ori: write_gpr(state, rt, rs_value | in.immediate()); break;
    case EeOp::Xori: write_gpr(state, rt, rs_value ^ in.immediate()); break;
    case EeOp::Lui: write_word(state, rt, in.immediate() << 16); break;
    case EeOp::Daddi: write_gpr(state, rt, add_checked<s64>(rs_signed, immediate)); break;
    case EeOp::Daddiu: write_gpr(state, rt, rs_value + immediate_unsigned); break;

    case EeOp::Lb:
        write_gpr(state, rt, static_cast<u64>(s64{static_cast<s8>(load<u8>(state, effective))}));
        break;
    case EeOp::Lh:
        write_gpr(state, rt, static_cast<u64>(s64{static_cast<s16>(load<u16>(state, effective))}));
        break;
    case EeOp::Lw: write_word(state, rt, load<u32>(state, effective)); break;
    case EeOp::Lbu: write_gpr(state, rt, load<u8>(state, effective)); break;
    case EeOp::Lhu: write_gpr(state, rt, load<u16>(state, effective)); break;
    case EeOp::Lwu: write_gpr(state, rt, load<u32>(state, effective)); break;
    case EeOp::Ld: write_gpr(state, rt, load<u64>(state, effective)); break;

    case EeOp::Lq: {
        // The manual masks the address, so LQ and SQ can't be misaligned.
        const u128 value = load<u128>(state, effective & ~15u);
        if (rt != 0) {
            state.gpr[rt] = value;
        }
        break;
    }

    case EeOp::Lwl: load_left(state, in, effective, false); break;
    case EeOp::Lwr: load_right(state, in, effective, false); break;
    case EeOp::Ldl: load_left(state, in, effective, true); break;
    case EeOp::Ldr: load_right(state, in, effective, true); break;

    case EeOp::Sb: store<u8>(state, effective, static_cast<u8>(rt_value)); break;
    case EeOp::Sh: store<u16>(state, effective, static_cast<u16>(rt_value)); break;
    case EeOp::Sw: store<u32>(state, effective, low_word(state, rt)); break;
    case EeOp::Sd: store<u64>(state, effective, rt_value); break;
    case EeOp::Sq: store<u128>(state, effective & ~15u, state.gpr[rt]); break;

    case EeOp::Swl: store_left(state, in, effective, false); break;
    case EeOp::Swr: store_right(state, in, effective, false); break;
    case EeOp::Sdl: store_left(state, in, effective, true); break;
    case EeOp::Sdr: store_right(state, in, effective, true); break;

    case EeOp::Mfc0:
        require_cop0(state);
        write_word(state, rt, read_cop0(state, rd, in.raw));
        break;
    case EeOp::Mtc0:
        require_cop0(state);
        write_cop0(state, rd, in.raw, low_word(state, rt));
        break;
    // CPCOND only changes when the DMAC does, at an event, so waiting on it is an idle loop.
    case EeOp::Bc0f:
        require_cop0(state);
        branch(state, in, address, !state.cp0_condition);
        skip_idle_loop(state, address);
        break;
    case EeOp::Bc0t:
        require_cop0(state);
        branch(state, in, address, state.cp0_condition);
        skip_idle_loop(state, address);
        break;
    case EeOp::Bc0fl:
        require_cop0(state);
        branch_likely(state, in, address, !state.cp0_condition);
        break;
    case EeOp::Bc0tl:
        require_cop0(state);
        branch_likely(state, in, address, state.cp0_condition);
        break;
    case EeOp::Eret:
        require_cop0(state);
        return_from_exception(state);
        break;
    case EeOp::Ei: set_interrupts_enabled(state, true); break;
    case EeOp::Di: set_interrupts_enabled(state, false); break;

    case EeOp::Tlbr:
        require_cop0(state);
        read_ee_tlb(state);
        break;
    case EeOp::Tlbwi:
        require_cop0(state);
        write_ee_tlb(state, state.cop0[cop0::index]);
        break;
    case EeOp::Tlbwr:
        require_cop0(state);
        write_ee_tlb(state, state.cop0[cop0::random]);
        break;
    case EeOp::Tlbp:
        require_cop0(state);
        probe_ee_tlb(state);
        break;

    case EeOp::Unimplemented:
        fault(address, std::format("unimplemented instruction {:#010x}", in.raw));

    case EeOp::Reserved: raise(EeException::ReservedInstruction);

    case EeOp::Lwc1:
        require_cop1(state);
        state.fpr[rt] = load<u32>(state, effective);
        break;
    case EeOp::Swc1:
        require_cop1(state);
        store<u32>(state, effective, state.fpr[rt]);
        break;

    case EeOp::Bc1f:
        require_cop1(state);
        branch(state, in, address, (state.fcr31 & fcr31::condition) == 0);
        break;
    case EeOp::Bc1t:
        require_cop1(state);
        branch(state, in, address, (state.fcr31 & fcr31::condition) != 0);
        break;
    case EeOp::Bc1fl:
        require_cop1(state);
        branch_likely(state, in, address, (state.fcr31 & fcr31::condition) == 0);
        break;
    case EeOp::Bc1tl:
        require_cop1(state);
        branch_likely(state, in, address, (state.fcr31 & fcr31::condition) != 0);
        break;

    case EeOp::Qmfc2: {
        VectorUnits& units = cop2(state, address);
        if ((in.raw & 1) != 0) {
            units.wait_for_vu0(); // QMFC2.I
        }
        const VuVector& value = units.vu0().registers().vf[rd];
        if (rt != 0) {
            state.gpr[rt].words = value;
        }
        break;
    }
    case EeOp::Qmtc2:
    case EeOp::Cfc2:
    case EeOp::Ctc2: {
        // With their I bit, transfers wait for VU0's microprogram to end.
        VectorUnits& units = cop2(state, address);
        if ((in.raw & 1) != 0) {
            units.wait_for_vu0();
        }
        if (op == EeOp::Qmtc2) {
            units.vu0().write_float(rd, state.gpr[rt].words);
        } else if (op == EeOp::Cfc2) {
            write_word(state, rt, units.read_control(rd, address, state.cycles + state.stall));
        } else {
            units.write_control(rd, low_word(state, rt), address, state.cycles + state.stall);
        }
        break;
    }
    case EeOp::Lqc2: {
        VectorUnits& units = cop2(state, address);
        units.vu0().write_float(rt, load<u128>(state, effective & ~15u).words);
        break;
    }
    case EeOp::Sqc2: {
        u128 value{};
        value.words = cop2(state, address).vu0().registers().vf[rt];
        store<u128>(state, effective & ~15u, value);
        break;
    }
    case EeOp::Cop2Macro:
        if (!cop2(state, address).execute_macro(in.raw)) {
            fault(address, std::format("unimplemented instruction {:#010x}", in.raw));
        }
        break;

    case EeOp::Bc2f: branch(state, in, address, !cop2(state, address).vu0_busy()); break;
    case EeOp::Bc2t: branch(state, in, address, cop2(state, address).vu0_busy()); break;
    case EeOp::Bc2fl: branch_likely(state, in, address, !cop2(state, address).vu0_busy()); break;
    case EeOp::Bc2tl: branch_likely(state, in, address, cop2(state, address).vu0_busy()); break;

#define X(op, name) case EeOp::op:
        EE_MMI_OPS(X)
#undef X
        execute_ee_mmi(state, op, in);
        break;

#define X(op, name) case EeOp::op:
        EE_FPU_OPS(X)
#undef X
        require_cop1(state);
        execute_ee_fpu(state, op, in);
        break;
    }
}
