#pragma once

#include "common/state_archive.h"
#include "common/types.h"

// How long a PS2's drive takes to read a DVD, from measurements of one console's drive reading a
// single-layer disc, at the maximum spindle speed (docs/hardware/iop-hardware.md has them). The
// drive keeps a window of 64 sectors, four ECC blocks of 16, starting at the block where a read
// began after a seek. It fills the window as it arrives, and reads on through it at the disc's
// rate, which grows with the radius. A read that starts in the window waits only for its sectors;
// as reads go on through the window, it moves forward 32 sectors at a time. Any other read seeks,
// which takes longer the farther it goes. Each read also costs the command's own time and the
// transfer's.
//
// What this leaves out, measured but not understood: reads that start partway into a block
// stream at a quarter of the speed; a read that starts just past a window the last read filled
// is sometimes quick; changing the spindle speed costs a seek of its own; and the drive stops
// after a while unused, then takes 1.5 seconds to spin up.
class DvdTiming {
public:
    void serialize(StateArchive& archive) {
        archive(valid_, anchor_, end_, position_, position_time_, last_start_, last_count_);
    }

    // When a read of `count` sectors from `start`, asked for at `now`, has its data. Times are
    // in IOP cycles. `layer_start` is the first sector of a dual-layer disc's second layer, or 0.
    u64 read(u64 now, u32 start, u32 count, u32 layer_start);

    // When a seek to `sector`, asked for at `now`, is done. The drive then waits there with
    // nothing read, so a read that follows still costs the shortest seek.
    u64 seek(u64 now, u32 sector);

    static constexpr u64 cycles_per_millisecond = 36'864;

private:
    bool valid_ = false;
    u32 anchor_ = 0;        // The window's first sector
    u32 end_ = 0;           // The sector after the last the drive may read ahead to
    u32 position_ = 0;      // The next sector the drive reads
    u64 position_time_ = 0; // When the drive reaches `position_`
    u32 last_start_ = 0;
    u32 last_count_ = 0;
};
