#pragma once

#include "common/types.h"
#include "target/frames.h"

#include <expected>
#include <span>
#include <vector>

// A SEQUENCE's steps as code for the EE to run (docs/ps2mcp-target.md, "Sequences"): each step
// a few instructions, a repeat a loop, each result stored to a slot of 16 bytes. Because the EE
// runs it, the cycles between one access and the next come from the same timing everything else
// is charged by.
namespace target {

// The target's own memory, where a PS2 has none: the code, its constants and its results live
// here, so a program's memory isn't written. Reached through kseg0, in kernel mode.
namespace own {
inline constexpr u32 physical = 0x1B000000;
inline constexpr u32 size = 16 * 1024 * 1024;
inline constexpr u32 base = 0x80000000 | physical;
// Where the EE waits while it's nobody's: a loop of one branch.
inline constexpr u32 spin = base;
// What the code leaves when it ends: that it has, the steps done, where its results end and
// how it ended, 4 bytes each.
inline constexpr u32 done = base + 0x10;
inline constexpr u32 steps_done = base + 0x14;
inline constexpr u32 results_end = base + 0x18;
inline constexpr u32 ended = base + 0x1C;
inline constexpr u32 code = base + 0x100;
inline constexpr u32 code_size = 0x100000 - 0x100;
inline constexpr u32 results = base + 0x100000;
inline constexpr u32 stack_size = 0x10000; // For a CALL's code, at the top
inline constexpr u32 stack_top = base + size - 16;
inline constexpr u32 result_slot = 16;
inline constexpr u32 most_results = (size - 0x100000 - stack_size) / result_slot;
// The registers the code keeps things in, which a called function leaves alone.
inline constexpr u32 result_register = 20; // Where the next result goes
inline constexpr u32 steps_register = 21;  // The steps done
} // namespace own

inline constexpr u32 ended_ok = 0;
inline constexpr u32 ended_timeout = 1; // A WAIT's time passed

struct Sequence {
    std::vector<u32> code;       // For own::code, its constants after its instructions
    std::vector<u8> widths;      // Each result's width in bytes, in the order they're made
    u64 steps = 0;               // How many steps it does if it runs to its end
    bool interrupts_off = false; // The header's flag
};

// Translates a SEQUENCE's payload. The status says what's wrong with one that can't be: its
// form, an address misaligned for its width, a processor that isn't the EE, or more results than
// it allows itself or than there's room for.
std::expected<Sequence, Status> assemble_sequence(std::span<const u8> payload);

// The two instructions at own::spin.
inline constexpr u32 spin_branch = 0x1000FFFF; // beq $zero, $zero, itself
inline constexpr u32 spin_slot = 0;

} // namespace target
