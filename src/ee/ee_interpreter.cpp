#include "ee/ee_interpreter.h"

#include "common/bits.h"
#include "ee/ee_exceptions.h"
#include "ee/ee_fpu.h"
#include "ee/ee_mmi.h"
#include "ee/ee_cost_model.h"
#include "ee/ee_poll_loop.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <format>
#include <limits>
#include <utility>

namespace {

// ee_cost_model.h's summary goes out at exit; and whether the last fetch went through the cache.
struct CostModelReport {
    ~CostModelReport() { ee_cost_model::report(); }
} cost_model_report;
bool cost_model_fetch_cached = true;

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

// `state.pc` already points at the delay slot when these run.
void branch(EeState& state, EeInstruction in, bool taken) {
    state.in_delay_slot = true;
    state.timing.taken = taken; // Even to the word after its slot, which addresses can't tell
    if (taken) {
        state.next_pc = state.pc + (static_cast<u32>(in.signed_immediate()) << 2);
    }
}

void jump(EeState& state, u32 target) {
    state.next_pc = target;
    state.in_delay_slot = true;
    state.timing.taken = true;
}

void branch_likely(EeState& state, EeInstruction in, bool taken) {
    if (taken) {
        branch(state, in, true);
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
        status &= ~cop0::status_erl;
        state.jump_to(state.cop0[cop0::error_epc]);
    } else {
        status &= ~cop0::status_exl;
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

// What the EE waits, measured with scripts/ee-timing (docs/ee-hardware.md), beyond the cycle
// every instruction takes. Loads that hit or miss the data cache aren't modelled yet: no cache
// is, so cached memory and the scratchpad cost nothing more.
constexpr u32 register_read_wait = 9;     // INTC, the timers, the DMAC and SIF: 10 in all
constexpr u32 gif_register_read_wait = 15; // GIF_STAT: 16
constexpr u32 gs_register_read_wait = 83;  // The GS's CSR: 84
constexpr u32 uncached_read_wait = 29;     // Main memory, uncached: 30
// Main memory, uncached-accelerated: a whole line comes in at once, about 57 cycles for 16 words
// read in order, then words of that line wait nothing more.
constexpr u32 accelerated_line_wait = 38;
constexpr u32 multiply_cycles = 4; // MULT's result, after its issue
constexpr u32 divide_cycles = 37;  // DIV's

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

void EeInterpreter::execute_fetched(EeState& state, EeOp op, EeInstruction in, u32 address,
                                    bool in_delay_slot) {
    if (raises_always(op)) {
        executing_ = address;
        take_ee_exception(state, raised_by(op), address, in_delay_slot);
        return;
    }
    try {
        execute(state, op, in, address);
    } catch (const GuestException& guest) {
        take_ee_exception(state, guest.exception, address, in_delay_slot);
    }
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
    ended_idle_ = false;
    polls_remote_ = false;
    skipped_cycles_ = 0;
    no_poll_loop_at_.reset();
    if (skip_known_poll(state)) {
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
    constexpr u32 longest_idle_loop = 64;

    const u32 target = state.next_pc;

    if (trace_hook_ || target > branch_address || branch_address - target > longest_idle_loop) {
        return;
    }
    for (u32 at = target; at <= branch_address + 4; at += 4) {
        if (at != branch_address && load<u32>(state, at, EeAccess::Fetch) != 0) {
            return;
        }
    }

    skipped_cycles_ = remaining_cycles_;
    elapsed_cycles_ += remaining_cycles_;
    remaining_cycles_ = 0;
    ended_idle_ = true;
    ++idle_skips_;
}

namespace {

// Status registers that only change when an event runs, and that reading doesn't change: the
// INTC's, SIF's, DMAC's, GIF's and VIFs', and the GS's CSR. A timer's count changes with time, and
// a FIFO's reads take data, so neither is here.
bool stable_status_register(u32 address) {
    return address == 0x1000F000 || address == 0x1000F010 ||
           (address >= 0x1000F200 && address < 0x1000F250) ||
           (address >= 0x1000F520 && address < 0x1000F5A0) ||
           (address >= 0x10008000 && address < 0x1000E070) || address == 0x10003020 ||
           address == 0x10003800 || address == 0x10003C00 || address == 0x12001000;
}

} // namespace

// Looks for a poll loop around the running load, or remembers what it found last time.
std::optional<EePollLoop> EeInterpreter::find_poll_loop(EeState& state) {
    const auto host_of = [&](u32 address) -> const u8* {
        u32 hint = fetch_tlb_hint_;
        const auto translation = translate_ee(state, address, EeAccess::Fetch, hint);
        return translation && !translation->scratchpad ? bus_.host(translation->address) : nullptr;
    };
    const auto fetch = [&](u32 address) -> std::optional<u32> {
        const u8* host = host_of(address);
        if (host == nullptr) {
            return std::nullopt;
        }
        u32 word;
        std::memcpy(&word, host, sizeof(word));
        return word;
    };

    // The search looks no further than 64 bytes either side of the load. Those words come from
    // one page of plain memory, or the answer isn't kept.
    constexpr u32 reach = 64;
    const u32 first = executing_ - reach;
    PollLoopAnswer answer;
    constexpr auto window_bytes = static_cast<u32>(sizeof(answer.words));
    const bool one_page = (first >> 12) == ((first + window_bytes - 1) >> 12) && first < executing_;
    const u8* host = one_page ? host_of(first) : nullptr;
    if (host == nullptr) {
        return find_ee_poll_loop(executing_, fetch);
    }

    std::memcpy(answer.words.data(), host, window_bytes);
    if (const auto found = poll_loop_answers_.find(executing_);
        found != poll_loop_answers_.end() && found->second.words == answer.words) {
        return found->second.loop;
    }

    constexpr std::size_t most_answers = 4096;
    if (poll_loop_answers_.size() >= most_answers) {
        poll_loop_answers_.clear();
    }
    answer.loop = find_ee_poll_loop(executing_, fetch);
    return poll_loop_answers_.insert_or_assign(executing_, answer).first->second.loop;
}

// Called on a read of a stable status register, which may be a poll loop's.
void EeInterpreter::arm_poll_loop(EeState& state) {
    if (trace_hook_ || poll_loop_ || no_poll_loop_at_ == executing_) {
        return;
    }

    const auto loop = find_poll_loop(state);
    if (!loop) {
        no_poll_loop_at_ = executing_;
        return;
    }
    const auto stable = [&](const EePollLoop::Load& load) {
        u32 hint = data_tlb_hint_;
        const u32 address = state.gpr[load.base].words[0] + static_cast<u32>(load.offset);
        const auto translation = translate_ee(state, address, EeAccess::Load, hint);
        return translation && (translation->scratchpad || bus_.host(translation->address) ||
                               stable_status_register(translation->address));
    };

    if (loop && std::ranges::all_of(loop->loads, stable)) {
        poll_loop_ = ArmedLoop{loop->start, loop->branch, loop->loads.size()};
        poll_reads_.clear();
        reads_at_arm_ = remote_reads_ ? remote_reads_() : 0;
    }
}

// At an armed loop's branch: going round again would only read the same again until an event
// runs, which happens between slices, so the rest of the slice is spent at once.
void EeInterpreter::skip_poll_loop(EeState& state, u32 branch_address) {
    if (!poll_loop_ || poll_loop_->branch != branch_address) {
        return;
    }
    known_poll_.reset();
    if (state.in_delay_slot && state.next_pc == poll_loop_->start) {
        skipped_cycles_ = remaining_cycles_;
        elapsed_cycles_ += remaining_cycles_;
        remaining_cycles_ = 0;
        ended_idle_ = true;
        polls_remote_ = remote_reads_ && remote_reads_() != reads_at_arm_;
        ++poll_skips_;
        if (poll_reads_.size() == poll_loop_->loads) {
            known_poll_ =
                KnownPoll{poll_loop_->start, poll_loop_->branch, poll_reads_, polls_remote_};
        }
    }
    poll_loop_.reset();
}

// A load as the poll loop would make it, without its side effects on the interpreter. Poll loops
// only read memory and status registers, which reading doesn't change.
std::optional<u64> EeInterpreter::peek(EeState& state, u32 address, u32 bytes) {
    u32 hint = data_tlb_hint_;
    const auto translation = translate_ee(state, address, EeAccess::Load, hint);
    if (!translation) {
        return std::nullopt;
    }
    if (translation->scratchpad) {
        u64 value = 0;
        std::memcpy(&value, state.scratchpad.data() + translation->address, bytes);
        return value;
    }
    switch (bytes) {
    case 1: return bus_.read<u8>(translation->address);
    case 2: return bus_.read<u16>(translation->address);
    case 4: return bus_.read<u32>(translation->address);
    case 8: return bus_.read<u64>(translation->address);
    default: return std::nullopt;
    }
}

bool EeInterpreter::skip_known_poll(EeState& state) {
    if (!known_poll_ || trace_hook_ || breakpoint_ || state.stall != 0) {
        return false;
    }
    const KnownPoll& known = *known_poll_;
    // Reading another domain a few cycles early, at the pass's start rather than its load, could
    // change what it answers and when the EE looks again, so such a loop runs its pass.
    if (known.remote) {
        known_poll_.reset();
        return false;
    }
    if (!state.in_delay_slot || state.pc != known.branch + 4 || state.next_pc != known.start ||
        ee_interrupt_pending(state)) {
        known_poll_.reset();
        return false;
    }

    // The pass would run the delay slot, then the loop up to its branch, ticking each, and
    // its loads would wait as they did; it must get that far without Count reaching Compare.
    const u32 instructions = 1 + (known.branch - known.start) / 4 + 1;
    u32 accelerated_line = state.accelerated_line;
    u32 waits = 0;
    for (const PollRead& read : known.reads) {
        u32 hint = data_tlb_hint_;
        const auto translation = translate_ee(state, read.address, EeAccess::Load, hint);
        if (translation && !translation->scratchpad) {
            waits += load_wait(*translation, accelerated_line);
        }
    }
    const u32 pass = instructions + waits;
    const u32 until_compare = state.cop0[cop0::compare] - state.cop0[cop0::count] - 1;
    if (until_compare < pass) {
        known_poll_.reset();
        return false;
    }
    const u64 reads_before = remote_reads_ ? remote_reads_() : 0;
    for (const PollRead& read : known.reads) {
        if (peek(state, read.address, read.bytes) != read.value) {
            known_poll_.reset();
            return false;
        }
    }
    // Reading a device can change the budget, so this comes after.
    if (remaining_cycles_ < pass) {
        known_poll_.reset();
        return false;
    }

    for (u32 i = 0; i < instructions; ++i) {
        tick_ee_cycle(state);
    }
    advance_ee_cycles(state, waits);
    state.accelerated_line = accelerated_line;
    skipped_cycles_ = remaining_cycles_ - pass; // The pass counts as run
    elapsed_cycles_ += remaining_cycles_;
    remaining_cycles_ = 0;
    ended_idle_ = true;
    ++poll_skips_;
    ++known_poll_skips_;
    polls_remote_ = remote_reads_ && remote_reads_() != reads_before;
    return true;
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

    // A poll loop is only armed while it's running.
    if (poll_loop_ && (address < poll_loop_->start || address > poll_loop_->branch + 4)) {
        poll_loop_.reset();
    }

    if (!timed_) {
        tick_ee_cycle(state);
    }

    if (ee_interrupt_pending(state)) {
        if (timed_) {
            spend(state, 1);
            state.timing.exception();
        }
        take_ee_exception(state, EeException::Interrupt, address, in_delay_slot);
        return;
    }

    bool issued = false;
    try {
        if (address % 4 != 0) {
            address_error(state, address, EeException::AddressErrorLoad);
        }

        // The cost model, an instrument switched on by PS2EMU_EE_MODEL, sees each instruction
        // after it runs, with what it fetched and touched, and the waits it was charged.
        ee_cost_model::Model* const cost = ee_cost_model::model();
        if (cost != nullptr) {
            cost->access_count = 0;
        }
        const EeInstruction in{load<u32>(state, address, EeAccess::Fetch)};
        ee_timing::Decoded timing;
        if (timed_) {
            timing = issue(state, address, in.raw);
            issued = true;
        }
        const u32 stall_before = state.stall;

        if (trace_hook_) {
            trace_hook_(state, address, in.raw);
        }

        state.pc = state.next_pc;
        state.next_pc += 4;

        const EeOp op = decode_ee(in);
        if (raises_always(op)) {
            executing_ = address;
            if (timed_) {
                state.timing.exception();
            }
            take_ee_exception(state, raised_by(op), address, in_delay_slot);
            return;
        }
        execute(state, op, in, address);
        if (timed_) {
            retire(state, timing, address, in_delay_slot);
        }
        if (cost != nullptr) {
            cost->instruction(address, in.raw, cost_model_fetch_cached, state.stall - stall_before,
                              state.cycles);
            if (op == EeOp::Cache) {
                cost->cache_op(in.rt(), low_word(state, in.rs()) + static_cast<u32>(in.signed_immediate()));
            }
            if ((in.raw & 0xFFE0FFFF) == 0x40004800) { // MFC0 rt, Count
                if (std::FILE* f = ee_cost_model::counts_file()) {
                    std::fprintf(f, "count %08x model %llu emulator %u\n", address,
                                 (unsigned long long)cost->cycle, state.cop0[cop0::count]);
                }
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

ee_timing::Decoded EeInterpreter::issue(EeState& state, u32 address, u32 raw) {
    using namespace ee_timing;
    State& t = state.timing;
    const Decoded d = decode(raw);

    // The last instruction issued in the cycle before this one, `now`.
    const u64 now = state.cycles;

    // When it was fetched: with the doubleword before, or a cycle after it, or after a taken
    // branch, or as soon as it's wanted after anything else.
    const u32 doubleword = address >> 3;
    u64 fetched = now;
    if (t.redirected) {
        fetched = t.target_at - (doubleword == t.slot_doubleword ? 1 : 0);
        t.redirected = false;
    } else if (doubleword == t.fetched) {
        fetched = t.fetched_at;
    } else if (doubleword == t.fetched + 1) {
        fetched = t.fetched_at + 1;
    }

    u64 ready = fetched; // When its operands are ready, it has been fetched, and its pipe is free
    for (const u8 source : d.sources) {
        ready = std::max(ready, t.ready[source]);
    }
    if (d.multiplier != 0) {
        ready = std::max(ready, t.multiplier_free[d.multiplier - 1]);
    }

    const bool sequential = address == t.last_pc + 4;
    u64 at = now;
    u32 spent = 1;
    if (t.can_pair && sequential && d.kind != Class::System && t.last_kind != Class::System &&
        (d.kind != t.last_kind || d.kind == Class::Alu) && ready < now) {
        at = now - 1;
        spent = 0;
        t.can_pair = false;
    } else {
        at = std::max(at, ready);
        t.can_pair = true;
    }

    // A fetch looks in the instruction cache when it starts a line, or follows a jump. The BIOS's
    // ROM is taken to be cached however it's reached, as its timing isn't measured.
    if ((address & 63) == 0 || !sequential) {
        const EeTranslation& from = fetch_target_;
        const bool cached = from.address >= main_memory_end ||
                            (from.cache == EeCacheMode::Cached && !from.scratchpad &&
                             bus_.host(from.address) != nullptr);
        bool wrote_back = false;
        if (cached && !t.icache.access(from.address, false, wrote_back)) {
            at += fetch_miss;
            fetched = at;
            t.can_pair = false;
        }
    }
    t.fetched = doubleword;
    t.fetched_at = fetched;

    if (d.multiplier != 0) {
        t.multiplier_free[d.multiplier - 1] = at + multiplier_busy;
    }
    if (spent != 0) {
        spend(state, 1);
    }
    state.stall += static_cast<u32>(at - (now - 1 + spent));
    t.issue = at;
    t.stall_at_issue = state.stall;
    t.loaded_at = 0;
    t.last_pc = address;
    t.last_kind = d.kind;
    return d;
}

void EeInterpreter::retire(EeState& state, const ee_timing::Decoded& d, u32 address,
                           bool in_delay_slot) {
    using namespace ee_timing;
    State& t = state.timing;
    u64 done = t.issue + (state.stall - t.stall_at_issue); // After what memory held it for
    if (d.sync_p) {
        state.stall += sync_p;
        done += sync_p;
    }
    if (done != t.issue) {
        t.can_pair = false; // A wait holds the whole pipeline
    }
    if (d.destination != 0) {
        u64 ready = done + d.latency;
        if (d.load) {
            ready = std::max(done + load_latency, t.loaded_at);
        }
        t.ready[d.destination] = ready;
    }
    if (d.hilo_latency != 0) {
        t.ready[65] = done + d.hilo_latency;
    }
    t.ready[0] = 0;

    const u32 doubleword = address >> 3;
    if (state.in_delay_slot) {
        t.branch_doubleword = doubleword; // A branch, with its slot next
        t.register_jump = d.register_jump;
    } else if (in_delay_slot) {
        if (t.taken) {
            // The target is fetched a cycle after the slot, or two when the slot was in the
            // doubleword after the branch's, and one more after JR or JALR.
            t.redirected = true;
            t.slot_doubleword = doubleword;
            t.target_at = t.fetched_at + 1 + (doubleword != t.branch_doubleword ? 1 : 0) +
                          (t.register_jump ? register_jump : 0);
        }
    } else if (state.pc != address + 4) {
        // A branch-likely that skipped its slot, as a wrong guess, or ERET.
        if (d.kind == Class::Branch) {
            state.stall += likely_skipped;
        }
        t.can_pair = false;
        t.fetched = 0xFFFFFFFF;
    }
}

EeTranslation EeInterpreter::translate(EeState& state, u32 address, EeAccess access) {
    constexpr u32 page_bits = 12;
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

    known = {page, context, state.tlb_generation, translation->address & ~offset_mask,
             translation->scratchpad, translation->cache};
    return *translation;
}


ee_cost_model::Kind EeInterpreter::cost_kind(const EeTranslation& target) const {
    using ee_cost_model::Kind;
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

void EeInterpreter::wait_for_hilo(EeState& state) {
    if (timed_) {
        return; // HI and LO are on the timing's scoreboard
    }
    // Counted as the instruction's own wait, after it, which takes the same time.
    // With timing, the stall may already hold a wait to issue, which goes first.
    const u64 now = state.cycles + state.stall;
    if (state.hilo_ready > now) {
        state.stall += static_cast<u32>(state.hilo_ready - now);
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
        fetch_target_ = target;
    }
    if (ee_cost_model::Model* const cost = ee_cost_model::model()) {
        const ee_cost_model::Kind kind = cost_kind(target);
        if (access == EeAccess::Fetch) {
            cost_model_fetch_cached =
                kind == ee_cost_model::Kind::Cached || target.address >= main_memory_end;
        } else {
            cost->data({target.address, access == EeAccess::Store, kind});
        }
    }
    T value;
    if (target.scratchpad) {
        std::memcpy(&value, state.scratchpad.data() + target.address, sizeof(T));
    } else {
        if (access == EeAccess::Load && bus_.host(target.address) == nullptr &&
            stable_status_register(target.address)) {
            arm_poll_loop(state);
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
        state.stall += t.data(cost_kind(target), target.address, false, sizeof(T), wait,
                              t.issue + (state.stall - t.stall_at_issue));
    }
    if constexpr (sizeof(T) <= sizeof(u64)) {
        if (poll_loop_ && access == EeAccess::Load) {
            poll_reads_.push_back({address, sizeof(T), static_cast<u64>(value)});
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
        state.stall += t.data(cost_kind(target), target.address, true, sizeof(T), 0,
                              t.issue + (state.stall - t.stall_at_issue));
    }
    if (ee_cost_model::Model* const cost = ee_cost_model::model()) {
        cost->data({target.address, true, cost_kind(target)});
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

    switch (op) {
    case EeOp::Sll: write_word(state, rd, low_word(state, rt) << sa); break;
    case EeOp::Srl: write_word(state, rd, low_word(state, rt) >> sa); break;
    case EeOp::Sra: write_word(state, rd, static_cast<u32>(signed_word(state, rt) >> sa)); break;
    case EeOp::Sllv: write_word(state, rd, low_word(state, rt) << (rs_value & 31)); break;
    case EeOp::Srlv: write_word(state, rd, low_word(state, rt) >> (rs_value & 31)); break;
    case EeOp::Srav:
        write_word(state, rd, static_cast<u32>(signed_word(state, rt) >> (rs_value & 31)));
        break;

    case EeOp::Jr: jump(state, static_cast<u32>(rs_value)); break;
    case EeOp::Jalr:
        jump(state, static_cast<u32>(rs_value));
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

    case EeOp::Mfhi:
        wait_for_hilo(state);
        write_gpr(state, rd, state.hi.dwords[0]);
        break;
    case EeOp::Mthi:
        wait_for_hilo(state);
        state.hi.dwords[0] = rs_value;
        break;
    case EeOp::Mflo:
        wait_for_hilo(state);
        write_gpr(state, rd, state.lo.dwords[0]);
        break;
    case EeOp::Mtlo:
        wait_for_hilo(state);
        state.lo.dwords[0] = rs_value;
        break;

    case EeOp::Dsllv: write_gpr(state, rd, rt_value << (rs_value & 63)); break;
    case EeOp::Dsrlv: write_gpr(state, rd, rt_value >> (rs_value & 63)); break;
    case EeOp::Dsrav: write_gpr(state, rd, static_cast<u64>(rt_signed >> (rs_value & 63))); break;

    case EeOp::Mult:
        wait_for_hilo(state);
        store_ee_product(
            state, 0, rd,
            static_cast<u64>(s64{signed_word(state, rs)} * s64{signed_word(state, rt)}));
        state.hilo_ready = state.cycles + state.stall + multiply_cycles;
        break;
    case EeOp::Multu:
        wait_for_hilo(state);
        store_ee_product(state, 0, rd, u64{low_word(state, rs)} * u64{low_word(state, rt)});
        state.hilo_ready = state.cycles + state.stall + multiply_cycles;
        break;
    case EeOp::Div:
        wait_for_hilo(state);
        divide_ee_signed(state, 0, signed_word(state, rs), signed_word(state, rt));
        state.hilo_ready = state.cycles + state.stall + divide_cycles;
        break;
    case EeOp::Divu:
        wait_for_hilo(state);
        divide_ee_unsigned(state, 0, low_word(state, rs), low_word(state, rt));
        state.hilo_ready = state.cycles + state.stall + divide_cycles;
        break;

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

    case EeOp::Mfsa: write_gpr(state, rd, state.sa); break;
    case EeOp::Mtsa: state.sa = rs_value; break;
    case EeOp::Mtsab: state.sa = ((rs_value ^ in.immediate()) & 15) * 8; break;
    case EeOp::Mtsah: state.sa = ((rs_value ^ in.immediate()) & 7) * 16; break;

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
        branch(state, in, rs_signed < 0);
        skip_poll_loop(state, address);
        break;
    case EeOp::Bgez:
        branch(state, in, rs_signed >= 0);
        skip_poll_loop(state, address);
        break;
    case EeOp::Bltzl: branch_likely(state, in, rs_signed < 0); break;
    case EeOp::Bgezl: branch_likely(state, in, rs_signed >= 0); break;
    case EeOp::Bltzal:
        branch(state, in, rs_signed < 0);
        link(state, 31, address);
        break;
    case EeOp::Bgezal:
        branch(state, in, rs_signed >= 0);
        link(state, 31, address);
        break;
    case EeOp::Bltzall:
        branch_likely(state, in, rs_signed < 0);
        link(state, 31, address);
        break;
    case EeOp::Bgezall:
        branch_likely(state, in, rs_signed >= 0);
        link(state, 31, address);
        break;

    case EeOp::J: jump(state, (state.pc & 0xF0000000) | (in.target() << 2)); break;
    case EeOp::Jal:
        jump(state, (state.pc & 0xF0000000) | (in.target() << 2));
        link(state, 31, address);
        break;
    case EeOp::Beq:
        branch(state, in, rs_value == rt_value);
        if (in.rs() == 0 && in.rt() == 0) {
            skip_idle_loop(state, address);
        }
        skip_poll_loop(state, address);
        break;
    case EeOp::Bne:
        branch(state, in, rs_value != rt_value);
        skip_poll_loop(state, address);
        break;
    case EeOp::Blez:
        branch(state, in, rs_signed <= 0);
        skip_poll_loop(state, address);
        break;
    case EeOp::Bgtz:
        branch(state, in, rs_signed > 0);
        skip_poll_loop(state, address);
        break;
    case EeOp::Beql: branch_likely(state, in, rs_value == rt_value); break;
    case EeOp::Bnel: branch_likely(state, in, rs_value != rt_value); break;
    case EeOp::Blezl: branch_likely(state, in, rs_signed <= 0); break;
    case EeOp::Bgtzl: branch_likely(state, in, rs_signed > 0); break;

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
        branch(state, in, !state.cp0_condition);
        skip_idle_loop(state, address);
        break;
    case EeOp::Bc0t:
        require_cop0(state);
        branch(state, in, state.cp0_condition);
        skip_idle_loop(state, address);
        break;
    case EeOp::Bc0fl:
        require_cop0(state);
        branch_likely(state, in, !state.cp0_condition);
        break;
    case EeOp::Bc0tl:
        require_cop0(state);
        branch_likely(state, in, state.cp0_condition);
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
        branch(state, in, (state.fcr31 & fcr31::condition) == 0);
        break;
    case EeOp::Bc1t:
        require_cop1(state);
        branch(state, in, (state.fcr31 & fcr31::condition) != 0);
        break;
    case EeOp::Bc1fl:
        require_cop1(state);
        branch_likely(state, in, (state.fcr31 & fcr31::condition) == 0);
        break;
    case EeOp::Bc1tl:
        require_cop1(state);
        branch_likely(state, in, (state.fcr31 & fcr31::condition) != 0);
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
            write_word(state, rt, units.read_control(rd));
        } else {
            units.write_control(rd, low_word(state, rt));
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

    case EeOp::Bc2f: branch(state, in, !cop2(state, address).vu0_busy()); break;
    case EeOp::Bc2t: branch(state, in, cop2(state, address).vu0_busy()); break;
    case EeOp::Bc2fl: branch_likely(state, in, !cop2(state, address).vu0_busy()); break;
    case EeOp::Bc2tl: branch_likely(state, in, cop2(state, address).vu0_busy()); break;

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
