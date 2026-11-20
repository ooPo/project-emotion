#pragma once

#include "common/state_archive.h"
#include "common/types.h"

#include <array>

// What the IOP's instructions cost beyond a cycle each, as measured on a console by
// scripts/iop-timing (docs/hardware/iop-hardware.md, "The core's timing"). All in IOP cycles.
//
// - Fetches go through an instruction cache of 8 KB, taken to be direct-mapped with lines of 16
//   bytes, on main memory and the ROM through KUSEG and KSEG0. A miss costs 4 cycles from main
//   memory. Through KSEG1 every fetch costs 5 more from main memory.
// - Loads through KUSEG and KSEG0 go through a data cache of 1 KB, taken to be direct-mapped with
//   lines of 16 bytes. Stores write through to memory and don't fill it.
// - A slow load (a miss, or one that doesn't go through the cache) of `wait` cycles stalls the
//   pipeline `wait - 1` at once; the next 3 instructions pay one more if one reads its register;
//   and the bus stays busy for a cycle more, or for the rest of a line fill, so a memory access
//   in that time waits for it.
// - Stores to anything but the scratchpad go through a buffer of two, which empties a store every
//   2 cycles.
// - MFHI and MFLO wait for MULT and DIV: MULT's result is ready 7, 10 or 14 cycles after it
//   issues, by the size of its first operand, and DIV's after 37.
//
// What wasn't measured is taken as noted where it's used. An instruction's device access is seen
// at the cycle it issues, and all its waits are charged after it.
class IopTiming {
public:
    void serialize(StateArchive& archive) {
        archive(cycle_, hilo_ready_, bus_free_, stores_, slow_register_, slow_window_,
                instruction_tags_, data_tags_);
        before_ = after_ = 0;
    }

    // The cycle the next instruction issues on, counting only this core's own cycles.
    u64 cycle() const { return cycle_; }

    // An instruction's start: where it's fetched from, and the registers it reads, a bit each,
    // for a slow load's late result.
    void begin(u32 address, u32 reads);
    // What it does, as it does it.
    void load(u32 address, u32 destination);
    void store(u32 address);
    void multiply(u32 rs, bool is_signed);
    void divide();
    void read_hilo();
    void write_hilo() { hilo_ready_ = 0; }
    // Its end: the cycles it took beyond its one, after which the next one issues.
    u32 finish();
    // Cycles that passed without instructions, as when an idle loop is skipped.
    void pass(u64 cycles);

private:
    static constexpr u32 line_bits = 4;
    static constexpr u32 instruction_lines = 8 * 1024 >> line_bits;
    static constexpr u32 data_lines = 1024 >> line_bits;
    static constexpr u32 no_tag = 0xFFFFFFFF;

    u64 cycle_ = 0;
    u32 before_ = 0; // Cycles this instruction waits before it can go: a late operand, the bus
    u32 after_ = 0;  // Cycles it holds the pipeline once it's gone
    u64 hilo_ready_ = 0;
    u64 bus_free_ = 0;
    std::array<u64, 2> stores_{}; // When each store in the buffer has gone, oldest first; 0 empty
    u32 slow_register_ = 0;       // A slow load's destination, while its result is late
    u32 slow_window_ = 0;         // Instructions after it that would still pay for reading it
    std::array<u32, instruction_lines> instruction_tags_ = filled<instruction_lines>();
    std::array<u32, data_lines> data_tags_ = filled<data_lines>();

    template <std::size_t N> static constexpr std::array<u32, N> filled() {
        std::array<u32, N> tags{};
        tags.fill(no_tag);
        return tags;
    }

    void wait_for_bus();
    void slow(u32 wait, u32 busy, u32 destination);
};
