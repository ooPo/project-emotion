#pragma once

#include "common/types.h"

#include <array>

// COP0 register numbers and Status fields, from the EE Core User's Manual.
namespace cop0 {

inline constexpr unsigned random = 1;
inline constexpr unsigned status = 12;
inline constexpr unsigned cause = 13;
inline constexpr unsigned prid = 15;
inline constexpr unsigned config = 16;

inline constexpr u32 status_erl = 1u << 2;
inline constexpr u32 status_bev = 1u << 22;

// The manual fixes the implementation number. It doesn't give a revision, so this one is a
// placeholder until it can be checked against hardware.
inline constexpr u32 prid_implementation = 0x2E;
inline constexpr u32 prid_revision = 0x20;

} // namespace cop0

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
    }

    std::array<u128, 32> gpr;
    u128 hi; // The upper half is HI1
    u128 lo; // The upper half is LO1
    u64 sa;
    u32 pc;
    u32 next_pc; // Differs from pc + 4 while a branch's delay slot is pending
    std::array<u32, 32> cop0;
};
