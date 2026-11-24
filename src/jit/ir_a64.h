#pragma once

#include "common/types.h"
#include "jit/ir.h"
#include "jit/ir_x64.h"

#include <memory>
#include <optional>
#include <span>

// The IR's AArch64 back end (docs/jit-ir.md), through AsmJit's assembler, as ir_x64.h's for
// x86-64. Compiled blocks run in the frame the guest JIT's routines set up, with these registers,
// all callee-saved, so that calls out leave them be:
//
//   X19  the state                 X20  the JIT
//   X21  an exit's target          W23  the cycles already reported, as R14 on x86-64
//   X24  the fast-page tables
//
// An exit passes its link in X9 and the cycles counted in W10, as RCX and EDX on x86-64. X16 and
// X17 are scratch. SP stays put, with `spill_slots` eight-byte slots at its bottom.
namespace ir {

namespace a64_reg {
inline constexpr u32 state = 19;
inline constexpr u32 jit = 20;
inline constexpr u32 target = 21;
inline constexpr u32 scratch = 22;
inline constexpr u32 reported = 23;
inline constexpr u32 pages = 24;
inline constexpr u32 link = 9;
inline constexpr u32 counted = 10;
} // namespace a64_reg

// What the guest's JIT provides, as for x86-64: the same fields, with the routines' AArch64
// conventions.
using A64Runtime = X64Runtime;

class A64Backend {
public:
    A64Backend();
    ~A64Backend();
    A64Backend(const A64Backend&) = delete;
    A64Backend& operator=(const A64Backend&) = delete;

    using Placed = X64Backend::Placed;
    std::optional<Placed> compile(const Block& block, const A64Runtime& runtime,
                                  std::span<u8> into);

private:
    struct Buffers;
    std::unique_ptr<Buffers> buffers_;
};

} // namespace ir
