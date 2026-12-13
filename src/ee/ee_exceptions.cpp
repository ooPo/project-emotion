#include "ee/ee_exceptions.h"

#include <algorithm>
#include <functional>
#include <string>

#include "common/bits.h"
#include "common/types.h"
#include "common/usage.h"
#include "sim/det_log.h"

namespace {

constexpr u32 normal_vector_base = 0x80000000;
constexpr u32 bootstrap_vector_base = 0xBFC00200;
constexpr u32 tlb_refill_vector = 0x000;
constexpr u32 common_vector = 0x180;
constexpr u32 interrupt_vector = 0x200;

constexpr unsigned exc_code_high = 6;
constexpr unsigned exc_code_low = 2;

constexpr unsigned ksu_high = 4;
constexpr unsigned ksu_low = 3;

constexpr u32 status_writable = 0xF0C79C1F;
constexpr u32 index_writable = 0x0000003F;
constexpr u32 wired_writable = 0x0000003F;
constexpr u32 entry_lo0_writable = 0x83FFFFFF;
constexpr u32 entry_lo1_writable = 0x03FFFFFF;
constexpr u32 page_mask_writable = 0x01FFE000;
constexpr u32 entry_hi_writable = 0xFFFFE0FF;
constexpr u32 context_writable = 0xFF800000;

constexpr u32 tlb_random_upper_bound = tlb_entry_count - 1;

constexpr u32 exc_code_mask = 0x1F;
constexpr u32 refill_flag = 0x100;

// The performance group, as our console has it (scripts/fpu-probe's counters set). The low bit
// of an instruction says which: clear for the control register, PCCR, which MFPS reads by any
// number and MTPS writes only by an even one; set for a counter, by the next bit, so every
// even number is PCR0 and every odd one PCR1.
constexpr u32 pccr_writable = 0x800FFBFE; // CTE, and for each counter four modes and an event
constexpr u32 pccr_counting = 1u << 31;
constexpr u32 event_cycles = 1;

u32 perf_index(u32 raw) {
    return (raw & 1) == 0 ? 0 : 1 + bits(raw, 1, 1);
}

// Whether a counter is counting cycles now: counting is on, its event is the processor's
// cycles, and its bit for the present mode is set. The four bits, from the counter's lowest,
// are for EXL, kernel, supervisor and user.
bool counts_event(const EeState& state, u32 counter, u32 event) {
    const u32 control = state.perf[0] >> (counter * 10);
    if ((state.perf[0] & pccr_counting) == 0 || bits(control, 9, 5) != event) {
        return false;
    }
    const u32 status = state.cop0[cop0::status];
    const u32 mode = (status & (cop0::status_exl | cop0::status_erl)) != 0
                         ? 0
                         : 1 + std::min(bits(status, ksu_high, ksu_low), u32{2});
    return bit(control, 1 + mode);
}

bool counts_cycles(const EeState& state, u32 counter) {
    return counts_event(state, counter, event_cycles);
}

} // namespace

// A counter that's counting cycles is kept as its value less Count, so that nothing need be
// done as cycles pass: its value is that plus Count whenever it's wanted. Whether one is
// counting depends on PCCR and the mode alone, so whatever changes either goes through here,
// which turns each counter back into its value before the change and into the difference
// after, if it's counting then. The other events aren't counted (docs/hardware/ee-hardware.md
// has what a PS2 counts for each), and nor is the exception a counter's top bit raises.
void change_ee_counting(EeState& state, const std::function<void()>& change) {
    const u32 count = state.cop0[cop0::count];
    for (u32 counter = 0; counter < 2; ++counter) {
        if (counts_cycles(state, counter)) {
            state.perf[1 + counter] += count;
        }
    }
    change();
    for (u32 counter = 0; counter < 2; ++counter) {
        if (counts_cycles(state, counter)) {
            state.perf[1 + counter] -= count;
        }
    }
}

// The events that count instructions, as our console counts them over a loop of 1,541
// (docs/hardware/ee-hardware.md, "The performance counters"): 12 every instruction, 13 those
// not in a delay slot, and branches by event 3 on counter 0 and event 0 on counter 1. Cycles
// are kept above and how instructions issue below; a mispredicted branch (3 on counter 1)
// and event 4 aren't counted.
void count_ee_instruction(EeState& state, bool in_delay_slot, bool branch) {
    constexpr u32 event_branches[2] = {3, 0};
    for (u32 counter = 0; counter < 2; ++counter) {
        if (counts_event(state, counter, 12) ||
            (!in_delay_slot && counts_event(state, counter, 13)) ||
            (branch && counts_event(state, counter, event_branches[counter]))) {
            ++state.perf[1 + counter];
        }
    }
}

// Event 2, how instructions issue: counter 0 counts one issued alone and counter 1 a pair
// issued in one cycle, 2 and 771 for the console's 1,541.
void count_ee_issue(EeState& state, bool pair) {
    if (counts_event(state, pair ? 1 : 0, 2)) {
        ++state.perf[1 + (pair ? 1 : 0)];
    }
}

bool ee_kernel_mode(const EeState& state) {
    const u32 status = state.cop0[cop0::status];
    return (status & (cop0::status_exl | cop0::status_erl)) != 0 ||
           bits(status, ksu_high, ksu_low) == 0;
}

bool ee_interrupt_pending(const EeState& state) {
    constexpr u32 enabled = cop0::status_ie | cop0::status_eie;
    constexpr u32 blocked = cop0::status_exl | cop0::status_erl;

    const u32 status = state.cop0[cop0::status];
    return (status & enabled) == enabled && (status & blocked) == 0 &&
           (status & state.cop0[cop0::cause] & cop0::interrupt_mask) != 0;
}

namespace {

// The census of what's asked of the BIOS (common/usage.h): each system call by its number, as
// $v1 has it, negative for the forms made with interrupts off, and by who makes it: the
// kernel itself, the code it keeps under the first megabyte for programs to run, or a program.
// SetSyscall's are counted again by the number they replace.
void note_system_call(const EeState& state, u32 address) {
    const u32 number = state.gpr[3].words[0];
    const u32 caller = address >= 0x8000'0000 ? 2 : (address & 0x1FFF'FFFF) < 0x10'0000 ? 1 : 0;
    constexpr const char* callers[] = {"program", "low", "kernel"};
    const auto named = [&](u32 value) {
        const auto wide = static_cast<s32>(value);
        return std::string{wide < 0 ? "-" : ""} + std::to_string(wide < 0 ? -wide : wide);
    };
    const bool before = usage::before_program();
    usage::note(before ? "bios.before.syscall" : "bios.syscall", u64{caller} << 32 | number,
                [&] { return named(number) + " " + callers[caller]; });
    if (number == 0x74) { // SetSyscall
        const u32 replaced = state.gpr[4].words[0];
        usage::note(before ? "bios.before.set-syscall" : "bios.set-syscall",
                    u64{caller} << 32 | replaced,
                    [&] { return named(replaced) + " " + callers[caller]; });
    }
}

} // namespace

void take_ee_exception(EeState& state, EeException exception, u32 address, bool in_delay_slot) {
    if (exception == EeException::Syscall && usage::enabled()) [[unlikely]] {
        note_system_call(state, address);
    }
    det_log::note(det_log::ee_exception, state.cycles * ticks_per_ee_cycle,
                  static_cast<u32>(exception), state.pc, address, in_delay_slot ? 1 : 0);
    u32& status = state.cop0[cop0::status];
    u32& cause = state.cop0[cop0::cause];

    const auto code = static_cast<u32>(exception);
    cause = with_bits(cause, exc_code_high, exc_code_low, code & exc_code_mask);

    u32 vector = common_vector;
    if ((status & cop0::status_exl) == 0) {
        state.cop0[cop0::epc] = in_delay_slot ? address - 4 : address;
        cause = in_delay_slot ? cause | cop0::cause_bd : cause & ~cop0::cause_bd;
        change_ee_counting(state, [&] { status |= cop0::status_exl; });

        if (exception == EeException::Interrupt) {
            vector = interrupt_vector;
        } else if ((code & refill_flag) != 0) {
            vector = tlb_refill_vector;
        }
    }

    const bool bootstrap = (status & cop0::status_bev) != 0;
    state.jump_to((bootstrap ? bootstrap_vector_base : normal_vector_base) + vector);
    if (state.host_debug != nullptr && state.host_debug->exception &&
        exception != EeException::Interrupt) [[unlikely]] {
        state.host_debug->exception(state, static_cast<u32>(exception));
    }
}

namespace {

// Which of a breakpoint's four mode bits the EE's mode now answers to: none with ERL set.
// `user` is the user mode's bit; supervisor's, kernel's and EXL's follow it downwards.
u32 breakpoint_mode_bit(const EeState& state, u32 user) {
    const u32 status = state.cop0[cop0::status];
    if ((status & cop0::status_erl) != 0) {
        return 0;
    }
    if ((status & cop0::status_exl) != 0) {
        return user >> 3;
    }
    switch ((status >> 3) & 3) {
    case 2: return user;
    case 1: return user >> 1;
    default: return user >> 2;
    }
}

} // namespace

bool ee_instruction_breakpoint(const EeState& state, u32 address) {
    const u32 control = state.debug[cop0::bpc::control];
    if ((control & cop0::bpc::iae) == 0 ||
        (control & breakpoint_mode_bit(state, cop0::bpc::iue)) == 0) {
        return false;
    }
    // The address's low two bits don't count: IAB + 2 stops the instruction at IAB.
    const u32 mask = state.debug[cop0::bpc::iabm] & ~3u;
    return ((address ^ state.debug[cop0::bpc::iab]) & mask) == 0;
}

bool ee_data_breakpoint(const EeState& state, const std::array<u32, 8>& debug, u32 address,
                        bool store, bool& value_too) {
    const u32 control = debug[cop0::bpc::control];
    if ((control & (store ? cop0::bpc::dwe : cop0::bpc::dre)) == 0 ||
        (control & breakpoint_mode_bit(state, cop0::bpc::due)) == 0) {
        return false;
    }
    value_too = (control & cop0::bpc::dve) != 0;
    // The whole address, as the instruction gives it: a byte's own, LWL's unaligned.
    return ((address ^ debug[cop0::bpc::dab]) & debug[cop0::bpc::dabm]) == 0;
}

bool ee_data_breakpoint_value(const std::array<u32, 8>& debug, u32 value) {
    return ((value ^ debug[cop0::bpc::dvb]) & debug[cop0::bpc::dvbm]) == 0;
}

void take_ee_breakpoint_exception(EeState& state, u32 address, bool in_delay_slot, u32 hit) {
    constexpr u32 debug_vector = 0x100;
    constexpr u32 bootstrap_debug_vector = 0xBFC00300; // The manual's; not measured
    det_log::note(det_log::ee_exception, state.cycles * ticks_per_ee_cycle, 0x200 | hit, state.pc,
                  address, in_delay_slot ? 1 : 0);
    state.debug[cop0::bpc::control] |= hit;
    u32& status = state.cop0[cop0::status];
    u32& cause = state.cop0[cop0::cause];
    state.cop0[cop0::error_epc] = in_delay_slot ? address - 4 : address;
    cause = (cause & ~(cop0::cause_bd2 | cop0::cause_exc2_mask)) | cop0::cause_exc2_debug |
            (in_delay_slot ? cop0::cause_bd2 : 0);
    const bool bootstrap = (status & cop0::status_bev) != 0;
    change_ee_counting(state, [&] { status |= cop0::status_erl; });
    state.jump_to(bootstrap ? bootstrap_debug_vector : normal_vector_base + debug_vector);
}

void tick_ee_cycle(EeState& state) {
    ++state.cycles;
    u32& random = state.cop0[cop0::random];
    random = random <= state.cop0[cop0::wired] ? tlb_random_upper_bound : random - 1;

    if (++state.cop0[cop0::count] == state.cop0[cop0::compare]) {
        state.cop0[cop0::cause] |= cop0::cause_ip7;
    }
}

void advance_ee_cycles(EeState& state, u32 cycles) {
    if (cycles == 0) {
        return;
    }
    state.cycles += cycles;

    // Random counts down from the upper bound to Wired, then starts again.
    u32& random = state.cop0[cop0::random];
    const u32 wired = state.cop0[cop0::wired];
    u32 left = cycles;
    if (wired >= tlb_random_upper_bound) {
        random = tlb_random_upper_bound;
    } else {
        if (random <= wired) {
            random = tlb_random_upper_bound;
            --left;
        }
        if (left <= random - wired) {
            random -= left;
        } else {
            left -= random - wired + 1;
            random = tlb_random_upper_bound - left % (tlb_random_upper_bound - wired + 1);
        }
    }

    // Count reaches Compare on one of these cycles if Compare is from 1 to `cycles` ahead.
    u32& count = state.cop0[cop0::count];
    if (state.cop0[cop0::compare] - count - 1 < cycles) {
        state.cop0[cop0::cause] |= cop0::cause_ip7;
    }
    count += cycles;
}

u32 read_cop0(const EeState& state, u32 reg, u32 raw) {
    switch (reg) {
    case cop0::debug: return state.debug[raw & 7];
    case cop0::perf: {
        const u32 index = perf_index(raw);
        const bool counting = index != 0 && counts_cycles(state, index - 1);
        return state.perf[index] + (counting ? state.cop0[cop0::count] : 0);
    }
    default: return state.cop0[reg];
    }
}

void write_cop0(EeState& state, u32 reg, u32 raw, u32 value) {
    switch (reg) {
    case cop0::random:
    case cop0::bad_vaddr:
    case cop0::cause:
    case cop0::prid:
    case cop0::bad_paddr: break;

    case cop0::status:
        change_ee_counting(state, [&] { state.cop0[reg] = value & status_writable; });
        break;
    case cop0::index: state.cop0[reg] = value & index_writable; break;
    case cop0::entry_lo0: state.cop0[reg] = value & entry_lo0_writable; break;
    case cop0::entry_lo1: state.cop0[reg] = value & entry_lo1_writable; break;
    case cop0::page_mask: state.cop0[reg] = value & page_mask_writable; break;
    case cop0::entry_hi: state.cop0[reg] = value & entry_hi_writable; break;

    case cop0::context:
        state.cop0[reg] = (state.cop0[reg] & ~context_writable) | (value & context_writable);
        break;

    case cop0::wired:
        state.cop0[reg] = value & wired_writable;
        state.cop0[cop0::random] = tlb_random_upper_bound;
        break;

    case cop0::compare:
        state.cop0[reg] = value;
        state.cop0[cop0::cause] &= ~cop0::cause_ip7;
        break;

    case cop0::debug: state.debug[raw & 7] = value; break;
    case cop0::perf:
        change_ee_counting(state, [&] {
            if (const u32 index = perf_index(raw); index != 0) {
                state.perf[index] = value;
            } else if (!bit(raw, 1)) {
                state.perf[0] = value & pccr_writable;
            }
        });
        break;

    default: state.cop0[reg] = value; break;
    }
}
