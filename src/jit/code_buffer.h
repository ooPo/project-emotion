#pragma once

#include "common/types.h"

#include <cstddef>
#include <span>
#include <vector>

// Memory for a JIT's code, which both the EE's and the VUs' JITs use: mapped writable and
// executable, with the routines and any data at its head, and blocks placed one after another
// behind them until it's full, when the guest's JIT forgets them all and starts again. Every
// block runs in the frame the routines set up (ir_x64.h, ir_a64.h), so one record of unwind
// information covers them all, and a C++ exception from a call out passes through them.
namespace ir {

class CodeBuffer {
public:
    explicit CodeBuffer(std::size_t size);
    ~CodeBuffer();
    CodeBuffer(const CodeBuffer&) = delete;
    CodeBuffer& operator=(const CodeBuffer&) = delete;

    u8* data() { return memory_.data(); }
    std::span<u8> all() { return memory_; }

    // Blocks start at `offset`, past the routines and any data, which are written by then.
    // Flushes the head to the instruction cache, and registers the frame for what follows.
    void start_blocks(std::size_t offset);
    const u8* blocks_start() const { return memory_.data() + blocks_start_; }

    // Whether `bytes` more fit, and the room for them where the next block goes.
    bool fits(std::size_t bytes) const { return memory_.size() - used_ >= bytes; }
    std::span<u8> room(std::size_t bytes) { return memory_.subspan(used_, bytes); }
    // Takes `bytes` just written into room(): flushed to the instruction cache, and the next
    // block after them, aligned. Returns where they start.
    const u8* place(std::size_t bytes);
    // Every block forgotten: the next goes at the start again.
    void forget() { used_ = blocks_start_; }

    // Code just written must reach the instruction cache, which AArch64 doesn't do of itself, as
    // x86-64 does.
    static void flush(const u8* code, std::size_t size);

private:
    std::span<u8> memory_;
    std::size_t blocks_start_ = 0;
    std::size_t used_ = 0;
    std::vector<u8> unwind_info_;
};

} // namespace ir
