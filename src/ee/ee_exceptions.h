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
