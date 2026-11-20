#pragma once

#include "common/types.h"

#include <array>

// What a pair of instructions reads and writes that can make a later pair wait, as a PS2's VU1
// does (docs/hardware/vu-hardware.md): each field of a float register written by arithmetic, a load,
// MOVE, MR32, MFIR, MFP or the random number instructions is ready four cycles after it issues,
// and whatever reads it sooner, any unit, stalls until then. So is a VI loaded by ILW or ILWR.
// The accumulator, Q, P and the integer unit's own results don't wait.
struct VuAccess {
    struct Fields {
        u8 reg;
        u8 lanes; // As DEST: X is 8
    };
    std::array<Fields, 4> reads{};
    u32 read_count = 0;
    std::array<Fields, 2> writes{};
    u32 write_count = 0;
    u16 vi_reads = 0;  // A bit for each VI read
    u16 vi_loads = 0;  // A bit for each VI loaded, ready four cycles on

    void read(u32 reg, u32 lanes);
    void write(u32 reg, u32 lanes);
    void read_vi(u32 reg);
    void load_vi(u32 reg);
};

inline constexpr u64 vu_result_latency = 4;

// The pair's accesses. With the upper instruction's I bit, the lower word is I's value.
VuAccess vu_access(u32 lower, u32 upper);
