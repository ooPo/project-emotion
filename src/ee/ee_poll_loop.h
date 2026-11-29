#pragma once

#include "common/types.h"

#include <functional>
#include <optional>
#include <vector>

// A loop that only waits for something to change, such as
//
//     loop: lw   v0, 0(v1)     ; INTC_STAT
//           andi v0, v0, 4
//           beqz v0, loop
//           nop
//
// Running it again leaves exactly what running it once did, as long as what it reads hasn't
// changed. So when everything it reads can only change between time slices, the rest of the slice
// can be skipped, as a loop of NOPs is.
struct EePollLoop {
    u32 start;  // The branch's target
    u32 branch; // The backward branch that closes the loop; its delay slot follows
    struct Load {
        u32 base;
        s32 offset;
        // Where it reads, if the loop itself makes the base, from constants.
        std::optional<u32> address = std::nullopt;
    };
    std::vector<Load> loads; // Every load in the loop, which must all read something stable
    // For a loop that waits through a call (find_ee_call_poll_loop): the routine it calls, from
    // its first instruction to its return's delay slot. Otherwise both 0.
    u32 callee_start = 0;
    u32 callee_end = 0;
};

// Looks for a poll loop around the load at `load_address`: a short backward branch after it, and
// between the two only loads, integer arithmetic and NOPs, none of which carries a value from
// one pass to the next. `fetch` reads an instruction word, or returns nothing if it can't.
std::optional<EePollLoop> find_ee_poll_loop(u32 load_address,
                                            const std::function<std::optional<u32>(u32)>& fetch);

// The same, for a loop that asks through a call:
//
//     loop: jal  busy          ; busy: lui  v1, 0x1000
//           nop                ;       ori  v1, v1, 0x9000
//           bnez v0, loop      ;       lw   v0, 0(v1)      ; D1_CHCR
//           nop                ;       andi v0, v0, 0x100
//                              ;       jr   ra
//                              ;       nop
//
// The load at `load_address` is in a routine called from just before `return_address`, where a
// branch goes back to the call. The routine is short and has no calls of its own; it only
// loads, does integer arithmetic and branches forward, and returns. Nothing in the loop or the
// routine carries a value from one pass to the next, whichever of its branches are taken, and
// every load's address is either a register the loop leaves alone or made in the loop from
// constants.
std::optional<EePollLoop>
find_ee_call_poll_loop(u32 load_address, u32 return_address,
                       const std::function<std::optional<u32>(u32)>& fetch);
