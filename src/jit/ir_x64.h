#pragma once

#include "common/types.h"
#include "jit/ir.h"
#include "jit/ir_runtime.h"

#include <cstddef>
#include <memory>
#include <optional>
#include <span>

// The IR's x86-64 back end (docs/jit-ir.md), through AsmJit's assembler. Compiled blocks run in
// the frame the guest JIT's trampoline sets up: RBX holds the state, RBP the JIT, R14 the cycles
// already reported, as counted minus R14 is what isn't, and R15 the fast-page tables. A dynamic
// exit leaves its target in R12 for the link check, and calls a link check with its link in RCX
// and the cycles it counted in EDX. RSP stays put at the frame's slots (ir_runtime.h).
namespace ir {

// Compiles blocks, keeping AsmJit's buffers from one to the next.
class X64Backend {
public:
    X64Backend();
    ~X64Backend();
    X64Backend(const X64Backend&) = delete;
    X64Backend& operator=(const X64Backend&) = delete;

    // The block's code, written into `into`, where it runs, or nothing if it can't be compiled,
    // as when it needs more spill slots than there are or more room than `into` has.
    std::optional<Placed> compile(const Block& block, const Runtime& runtime,
                                  std::span<u8> into);

private:
    struct Buffers;
    std::unique_ptr<Buffers> buffers_;
};

} // namespace ir
