#pragma once

#include "common/types.h"
#include "ee/ee_state.h"

#include <array>

// Finds a thread that only spins on system calls, for the realtime machine's licence not to run
// it (docs/realtime-mode.md). Shadow of the Colossus's idle thread is one: each turn it locks a
// semaphore, asks which thread it is, finds nothing to do and unlocks, 170,000 turns a second.
//
// A turn is known by its system calls: the same ones, from the same places, with every general
// register the same, some turns running, all of them calls that only ask or that lock and unlock
// (GetThreadId, WaitSema, PollSema, SignalSema), and no interrupt taken meanwhile. With the
// registers the same at each call and nothing from outside between, each turn goes the way the
// last did, unless it counts in memory: that's what the licence gives up. Such a thread is
// stopped at its call until the next interrupt, and then run until it's seen to spin again, so
// that it sees whatever the interrupt left.
class EeSpinningThread {
public:
    // An interrupt was taken: whatever spins must be seen to again.
    void interrupted() { filled_ = 0; }

    // A system call is about to be made at `address`. Returns whether the thread making it has
    // been spinning, so that the call isn't made and the EE goes idle there.
    bool about_to_call(const EeState& state, u32 address) {
        const u32 number = state.gpr[3].words[0] & 0xFF;
        const bool waits = number == get_thread_id || number == wait_sema || number == poll_sema ||
                           number == signal_sema;
        if (!waits) {
            filled_ = 0;
            return false;
        }
        u64 signature = address;
        for (const auto& reg : state.gpr) {
            signature = (signature ^ reg.dwords[0]) * 0x100000001B3ull;
        }
        calls_[next_ % calls_.size()] = signature;
        ++next_;
        filled_ = std::min<u32>(filled_ + 1, static_cast<u32>(calls_.size()));

        // The shortest turn that the calls so far repeat `turns` times over.
        for (u32 period = 1; period <= longest_turn; ++period) {
            if (filled_ < period * turns) {
                break;
            }
            bool repeats = true;
            for (u32 back = 0; repeats && back < period * (turns - 1); ++back) {
                repeats = call(back) == call(back + period);
            }
            if (repeats) {
                return true;
            }
        }
        return false;
    }

    // The call wasn't made, so it will be come to again: it isn't to be counted twice.
    void not_made() {
        --next_;
        --filled_;
    }

private:
    // The kernel's numbers for the calls a spinning turn may make.
    static constexpr u32 get_thread_id = 47;
    static constexpr u32 signal_sema = 66;
    static constexpr u32 wait_sema = 68;
    static constexpr u32 poll_sema = 69;
    static constexpr u32 longest_turn = 8; // System calls
    static constexpr u32 turns = 4;

    u64 call(u32 back) const { return calls_[(next_ - 1 - back) % calls_.size()]; }

    std::array<u64, longest_turn * turns> calls_{};
    u32 next_ = 0;
    u32 filled_ = 0;
};
