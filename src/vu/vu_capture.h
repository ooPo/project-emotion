#pragma once

#include "common/types.h"
#include "vu/vector_unit.h"

#include <filesystem>
#include <optional>
#include <type_traits>
#include <vector>

// VU1's programs as games run them, saved to replay through the interpreter and the JIT, which
// must agree (tests/vu/vu_capture_test.cpp). With PS2EMU_VU_CAPTURE naming a folder, each
// program's start saves VU1's code and data memory, its registers, TOP and ITOP: of each program,
// by start address and code, its 1st, 2nd, 10th, 100th, 1,000th and 10,000th start, so that the
// same code is seen with different data, up to most_captures files. They hold a game's code and
// data, so they stay outside the tree, and go once used (scripts/vu-captures).
static_assert(std::is_trivially_copyable_v<VuRegisters>);

struct VuCapture {
    u32 pc = 0;
    u32 top = 0;
    u32 itop = 0;
    std::vector<u8> code;
    std::vector<u8> data;
    VuRegisters registers;
};

// Saves VU1's start at `pc`, if captures are wanted and this start is one to keep.
void capture_vu_program(VectorUnit& unit, u32 pc, u32 top, u32 itop);

// A capture saved by capture_vu_program(), or nothing if the file isn't one of this build's.
std::optional<VuCapture> read_vu_capture(const std::filesystem::path& path);
