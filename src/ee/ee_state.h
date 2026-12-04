#pragma once

#include "common/types.h"
#include "ee/ee_timing.h"

#include <array>
#include <functional>

// COP0 register numbers and Status fields, from the EE Core User's Manual.
namespace cop0 {

inline constexpr unsigned index = 0;
inline constexpr unsigned random = 1;
inline constexpr unsigned entry_lo0 = 2;
inline constexpr unsigned entry_lo1 = 3;
inline constexpr unsigned context = 4;
inline constexpr unsigned page_mask = 5;
inline constexpr unsigned wired = 6;
inline constexpr unsigned bad_vaddr = 8;
inline constexpr unsigned count = 9;
inline constexpr unsigned entry_hi = 10;
inline constexpr unsigned compare = 11;
inline constexpr unsigned status = 12;
inline constexpr unsigned cause = 13;
inline constexpr unsigned epc = 14;
inline constexpr unsigned prid = 15;
inline constexpr unsigned config = 16;
inline constexpr unsigned bad_paddr = 23;
inline constexpr unsigned debug = 24;
inline constexpr unsigned perf = 25;
inline constexpr unsigned error_epc = 30;

inline constexpr u32 status_ie = 1u << 0;
inline constexpr u32 status_exl = 1u << 1;
inline constexpr u32 status_erl = 1u << 2;
inline constexpr u32 status_im2 = 1u << 10;
inline constexpr u32 status_im3 = 1u << 11;
inline constexpr u32 status_im7 = 1u << 15;
inline constexpr u32 status_eie = 1u << 16;
inline constexpr u32 status_edi = 1u << 17;
inline constexpr u32 status_cu0 = 1u << 28;
inline constexpr u32 status_cu1 = 1u << 29;
inline constexpr u32 status_cu2 = 1u << 30;
inline constexpr u32 status_bev = 1u << 22;

// INT0 (INTC) on IP[2] and INT1 (DMAC) on IP[3] follows ps2tek. The Core User's Manual's Cause
// table lists them the other way around, so this needs confirming against hardware.
inline constexpr u32 cause_ip2 = 1u << 10;
inline constexpr u32 cause_ip3 = 1u << 11;
inline constexpr u32 cause_ip7 = 1u << 15;
inline constexpr u32 cause_bd = 1u << 31;
// What Cause holds of these from reset, measured: BD2, bit 30, and CE, bits 28 and 29, all set.
// CE changes only when a coprocessor is unusable; nothing here raises what would change BD2.
inline constexpr u32 cause_at_reset = 7u << 28;
// The second level's part of Cause: BD2, and EXC2, which a breakpoint sets to 3.
inline constexpr u32 cause_bd2 = 1u << 30;
inline constexpr u32 cause_exc2_mask = 7u << 16;
inline constexpr u32 cause_exc2_debug = 3u << 16;

// BPC, the breakpoint control register, and where the others are in EeState::debug, which is
// indexed by the low three bits of MFBPC's and its kin's encodings.
namespace bpc {
inline constexpr unsigned control = 0, iab = 2, iabm = 3, dab = 4, dabm = 5, dvb = 6, dvbm = 7;
inline constexpr u32 iae = 1u << 31; // The instruction breakpoint is on
inline constexpr u32 dre = 1u << 30; // The data breakpoint, for loads
inline constexpr u32 dwe = 1u << 29; // and for stores
inline constexpr u32 dve = 1u << 28; // and only for a value
inline constexpr u32 iue = 1u << 26, ise = 1u << 25, ike = 1u << 24, ixe = 1u << 23;
inline constexpr u32 due = 1u << 21, dse = 1u << 20, dke = 1u << 19, dxe = 1u << 18;
inline constexpr u32 bed = 1u << 15; // No breakpoint raises anything
inline constexpr u32 dwb = 1u << 2, drb = 1u << 1, iab_hit = 1u << 0; // What was hit
} // namespace bpc

// Status.IM and Cause.IP share these positions.
inline constexpr u32 interrupt_mask = cause_ip2 | cause_ip3 | cause_ip7;

// The manual fixes the implementation number, and a PS2 reads the revision as 0x20
// (tests/hardware/ee_probe.c).
inline constexpr u32 prid_implementation = 0x2E;
inline constexpr u32 prid_revision = 0x20;

} // namespace cop0

// FPU control and status bits, from the EE Core User's Manual.
namespace fcr31 {

inline constexpr u32 fixed = 0x01000001;
inline constexpr u32 condition = 1u << 23;
inline constexpr u32 invalid = 1u << 17;
inline constexpr u32 divide_by_zero = 1u << 16;
inline constexpr u32 overflow = 1u << 15;
inline constexpr u32 underflow = 1u << 14;
inline constexpr u32 sticky_invalid = 1u << 6;
inline constexpr u32 sticky_divide_by_zero = 1u << 5;
inline constexpr u32 sticky_overflow = 1u << 4;
inline constexpr u32 sticky_underflow = 1u << 3;

} // namespace fcr31

inline constexpr u32 tlb_entry_count = 48;
inline constexpr u32 scratchpad_size = 16 * 1024;

// One TLB entry. It maps an even and odd pair of pages, so `entry_lo` holds one word for each,
// without the G bit. `vpn2` keeps its address bits in place.
inline constexpr u32 fcr0_value = 0x00002E20; // FCR0, as a PS2 reads it (ee_probe.c)

struct EeTlbEntry {
    u32 page_mask;
    u32 vpn2;
    u32 asid;
    bool global;
    std::array<u32, 2> entry_lo;
};

struct EeState;

// A debugger outside the machine (target/): word of a program's exceptions, a hold at the next
// instruction of a program's, and a data breakpoint of its own, by the rules of the EE's
// (ee_exceptions.h) with registers that are the debugger's, so that the guest neither sees it nor
// loses its own to it. A program's instructions are those run in user mode. It isn't the machine's
// state.
struct EeHostDebug {
    // As EeState::debug has the guest's. Of BPC only DRE, DWE, DVE and DUE count.
    std::array<u32, 8> watch{};
    // Hold at the next instruction of a program's that isn't in a delay slot, after letting
    // `pass` of them by.
    bool hold_next = false;
    u32 pass = 0;
    // A load of the watch's value has been made, and the hold comes this many instructions on.
    bool value_hit = false;
    u32 value_hit_after = 0;
    // Called in place of running an instruction, with the state as it was before it. `hit` is
    // 0 for hold_next, or BPC's bit for the load or the store the watch caught. It must send
    // the EE elsewhere.
    std::function<void(EeState&, u32 hit)> hold;
    // Told of each exception of the first level but interrupts, once it has been taken, with
    // its EeException. None is fine.
    std::function<void(EeState&, u32 exception)> exception;

    bool armed() const {
        return hold_next || value_hit || (watch[cop0::bpc::control] & watching) != 0;
    }
    static constexpr u32 watching = (1u << 30) | (1u << 29); // BPC's DRE and DWE
};

// Everything software can see in the EE core. Engines execute this state and hold none of their
// own, so an engine can be swapped at any instruction boundary.
struct EeState {
    EeState() { reset(); }

    // Sets the state the manual defines for the Reset exception. It leaves other registers
    // undefined, and this clears them so that runs are reproducible.
    void reset();

    // Continues at `address`, discarding any pending branch.
    void jump_to(u32 address) {
        pc = address;
        next_pc = address + 4;
        in_delay_slot = false;
    }

    std::array<u128, 32> gpr;
    u128 hi; // The upper half is HI1
    u128 lo; // The upper half is LO1
    u64 sa;
    u32 pc;
    u32 next_pc;
    bool in_delay_slot; // pc is a delay slot, even if its branch wasn't taken
    bool cp0_condition; // The CPCOND[0] signal that BC0 tests
    std::array<u32, 32> cop0;
    std::array<u32, 8> debug;
    std::array<u32, 3> perf;
    std::array<u32, 32> fpr;
    u32 fcr31;
    u32 acc;
    std::array<EeTlbEntry, tlb_entry_count> tlb;
    u32 tlb_generation = 0; // Counts writes to the TLB, so that copies of its answers can expire.
    // The cycles Count and Random have been advanced by since power-on, which software can't
    // change. The EE keeps it level with guest time, so that they count while it's idle too.
    u64 cycles = 0;
    // Cycles the last instruction still waits, which the EE spends before the next one, so that
    // a wait never carries a run past its end.
    u32 stall = 0;
    // The line the uncached-accelerated buffer holds, by physical address over 64.
    u32 accelerated_line = no_accelerated_line;
    static constexpr u32 no_accelerated_line = 0xFFFFFFFF;
    std::array<u8, scratchpad_size> scratchpad;
    // Something that watches a program from outside (target/), or none. It isn't the
    // machine's state: it's neither reset nor carried by a saved state, though it's among the
    // bytes of one, and one pointer is all of it there, so that the form of a state stays.
    EeHostDebug* host_debug = nullptr;
    // The caches and the scoreboard (ee_timing.h), for an engine that charges by them.
    ee_timing::State timing;
};
