#pragma once

#include "common/types.h"
#include "ee/ee_state.h"
#include <functional>

// Level 1 exception causes. The low bits are the Cause.ExcCode value. Refills share their code with
// other TLB exceptions, so a higher bit marks them for their own vector.
enum class EeException : u32 {
    Interrupt = 0,
    TlbModified = 1,
    TlbInvalidLoad = 2,
    TlbInvalidStore = 3,
    TlbRefillLoad = 0x100 | 2,
    TlbRefillStore = 0x100 | 3,
    AddressErrorLoad = 4,
    AddressErrorStore = 5,
    Syscall = 8,
    Break = 9,
    ReservedInstruction = 10,
    CoprocessorUnusable = 11,
    Overflow = 12,
    Trap = 13,
};

bool ee_kernel_mode(const EeState& state);
bool ee_interrupt_pending(const EeState& state);

// Enters a level 1 exception, following the manual's Level1_exception_base. `address` is the
// instruction being cancelled.
void take_ee_exception(EeState& state, EeException exception, u32 address, bool in_delay_slot);

// The breakpoint registers (docs/hardware/ee-hardware.md, "The breakpoint registers"), all of it
// measured. Whether any breakpoint could raise an exception as BPC stands: only then is there
// anything to check, and only the interpreter checks.
inline bool ee_breakpoints_armed(const EeState& state) {
    const u32 control = state.debug[cop0::bpc::control];
    return (control & (cop0::bpc::iae | cop0::bpc::dre | cop0::bpc::dwe)) != 0 &&
           (control & cop0::bpc::bed) == 0;
}
// Whether anything checks each instruction: the guest's breakpoints, or a debugger outside.
inline bool ee_debug_armed(const EeState& state) {
    return ee_breakpoints_armed(state) ||
           (state.host_debug != nullptr && state.host_debug->armed());
}
// Whether the EE is in user mode, where a program's instructions run.
inline bool ee_user_mode(const EeState& state) {
    constexpr u32 mode_mask = 0x1E; // KSU, ERL and EXL
    constexpr u32 user = 2u << 3;
    return (state.cop0[cop0::status] & mode_mask) == user;
}
// Whether the instruction at `address` is the instruction breakpoint's, in the mode it's on for.
bool ee_instruction_breakpoint(const EeState& state, u32 address);
// Whether a load from or a store to `address` is the data breakpoint's, by address alone.
// `value_too` says whether the value has to match as well (ee_data_breakpoint_value).
// `debug` is the registers the breakpoint is in: the guest's, or a debugger's of its own.
bool ee_data_breakpoint(const EeState& state, const std::array<u32, 8>& debug, u32 address,
                        bool store, bool& value_too);
bool ee_data_breakpoint_value(const std::array<u32, 8>& debug, u32 value);
// Enters the second level of exception for a breakpoint: ERL set, the return address in
// ErrorEPC, the vector at 0x80000100. `hit` is BPC's bit for what was hit.
void take_ee_breakpoint_exception(EeState& state, u32 address, bool in_delay_slot, u32 hit);

// Advances Count and Random by one cycle, raising the timer interrupt when Count reaches Compare.
void tick_ee_cycle(EeState& state);

// Has the same effect as `cycles` calls to tick_ee_cycle(), in constant time.
void advance_ee_cycles(EeState& state, u32 cycles);

// Counts an instruction that has just run for the performance counters, where one is set to
// an event that counts instructions. Only worth calling with PCCR's top bit, CTE, set.
void count_ee_instruction(EeState& state, bool in_delay_slot, bool branch);
// And one that issued alone, or a pair that issued in one cycle.
void count_ee_issue(EeState& state, bool pair);

// Makes a change to PCCR or to the mode, keeping the performance counters right across it.
void change_ee_counting(EeState& state, const std::function<void()>& change);

// Applies each register's writable bits. Registers 24 and 25 are the debug and performance
// groups, selected by the low bits of `raw`.
u32 read_cop0(const EeState& state, u32 reg, u32 raw);
void write_cop0(EeState& state, u32 reg, u32 raw, u32 value);
