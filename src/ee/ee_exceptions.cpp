#include "ee/ee_exceptions.h"

#include "common/bits.h"
#include "common/types.h"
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

// The selector for MFPS and MTPS is zero, and a performance counter's has its low bit set.
u32 perf_index(u32 raw) {
    return (raw & 1) == 0 ? 0 : 1 + bits(raw, 2, 1);
}

} // namespace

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

void take_ee_exception(EeState& state, EeException exception, u32 address, bool in_delay_slot) {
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
        status |= cop0::status_exl;

        if (exception == EeException::Interrupt) {
            vector = interrupt_vector;
        } else if ((code & refill_flag) != 0) {
            vector = tlb_refill_vector;
        }
    }

    const bool bootstrap = (status & cop0::status_bev) != 0;
    state.jump_to((bootstrap ? bootstrap_vector_base : normal_vector_base) + vector);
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
    case cop0::perf: return state.perf[perf_index(raw)];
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

    case cop0::status: state.cop0[reg] = value & status_writable; break;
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
    case cop0::perf: state.perf[perf_index(raw)] = value; break;

    default: state.cop0[reg] = value; break;
    }
}
