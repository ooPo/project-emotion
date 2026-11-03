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
    };
    std::vector<Load> loads; // Every load in the loop, which must all read something stable
};

// Looks for a poll loop around the load at `load_address`: a short backward branch after it, and
// between the two only loads, integer arithmetic and NOPs, none of which carries a value from
// one pass to the next. `fetch` reads an instruction word, or returns nothing if it can't.
std::optional<EePollLoop> find_ee_poll_loop(u32 load_address,
                                            const std::function<std::optional<u32>(u32)>& fetch);
