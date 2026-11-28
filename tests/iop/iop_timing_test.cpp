#include "iop/iop_timing.h"

#include <catch2/catch_test_macros.hpp>

// What IopTiming charges, against what scripts/iop-timing measured on a console
// (docs/hardware/iop-hardware.md, "The core's timing").

namespace {

constexpr u32 code = 0x80001000; // KSEG0, through the instruction cache
constexpr u32 data = 0x00010000; // KUSEG, through the data cache

// An instruction at `address` that does nothing timed, for the cycles it took beyond its one.
u32 plain(IopTiming& timing, u32 address, u32 reads = 0) {
    timing.begin(address, reads);
    return timing.finish();
}

} // namespace

TEST_CASE("IOP timing: a line of code misses once, then hits") {
    IopTiming timing;
    CHECK(plain(timing, code) == 4);
    CHECK(plain(timing, code + 4) == 0);
    CHECK(plain(timing, code + 12) == 0);
    CHECK(plain(timing, code + 16) == 4); // The next line
}

TEST_CASE("IOP timing: code through KSEG1 waits on every fetch") {
    IopTiming timing;
    CHECK(plain(timing, code | 0x20000000) == 5);
    CHECK(plain(timing, (code | 0x20000000) + 4) == 5);
}

TEST_CASE("IOP timing: MFLO waits for MULT by the size of its first operand, and for DIV") {
    const auto mult_then_mflo = [](u32 rs, bool is_signed) {
        IopTiming timing;
        plain(timing, code); // The line's miss out of the way
        timing.begin(code + 4, 0);
        timing.multiply(rs, is_signed);
        timing.finish();
        timing.begin(code + 8, 0);
        timing.read_hilo();
        return timing.finish();
    };
    CHECK(mult_then_mflo(3, true) == 6);
    CHECK(mult_then_mflo(0xFFFFF800, true) == 6); // -2,048
    CHECK(mult_then_mflo(0x800, true) == 9);
    CHECK(mult_then_mflo(0xFFFFF7FF, true) == 9);
    CHECK(mult_then_mflo(0x100000, true) == 13);
    CHECK(mult_then_mflo(0xFFFFFFFF, false) == 13);
    CHECK(mult_then_mflo(0x7FF, false) == 6);

    IopTiming timing;
    plain(timing, code);
    timing.begin(code + 4, 0);
    timing.divide();
    timing.finish();
    timing.begin(code + 8, 0);
    timing.read_hilo();
    CHECK(timing.finish() == 36);
}

TEST_CASE("IOP timing: loads through KUSEG hit the data cache once a line is in") {
    IopTiming timing;
    plain(timing, code);
    timing.begin(code + 4, 0);
    timing.load(data, 8);
    CHECK(timing.finish() == 5); // A miss: 6, less the cycle the next instruction overlaps

    // The line fills for 10 cycles from the miss, so a load in it waits for the rest.
    timing.begin(code + 8, 0);
    timing.load(data + 4, 9);
    CHECK(timing.finish() == 4);
    timing.begin(code + 12, 0);
    timing.load(data + 8, 9);
    CHECK(timing.finish() == 0);
}

TEST_CASE("IOP timing: a slow load's result is a cycle late for the next three instructions") {
    IopTiming timing;
    plain(timing, code);
    timing.begin(code + 4, 0);
    timing.load(0xBF801074, 8); // The INTC's mask: a register read, 4 cycles
    CHECK(timing.finish() == 3);
    CHECK(plain(timing, code + 8) == 0);
    CHECK(plain(timing, code + 12, 1u << 8) == 1); // Reads it, so waits a cycle
    CHECK(plain(timing, code + 4, 1u << 8) == 0);  // Once
}

TEST_CASE("IOP timing: register reads wait by device") {
    const auto wait = [](u32 address) {
        IopTiming timing;
        plain(timing, code);
        timing.begin(code + 4, 0);
        timing.load(address, 8);
        return timing.finish() + 1;
    };
    CHECK(wait(0xBF801074) == 4);  // INTC
    CHECK(wait(0xBF402005) == 6);  // CDVD
    CHECK(wait(0xBD000030) == 7);  // SIF
    CHECK(wait(0xBF90019A) == 37); // SPU2
    CHECK(wait(0xA0010000) == 6);  // Main memory, uncached
    CHECK(wait(0xBFC00000) == 33); // The ROM, uncached
    CHECK(wait(0x1F800000) == 1);  // The scratchpad doesn't wait: this is the cycle added back
}

TEST_CASE("IOP timing: stores go through a buffer of two that empties every 2 cycles") {
    IopTiming timing;
    plain(timing, code);
    u32 waited = 0;
    for (u32 i = 0; i < 16; ++i) {
        timing.begin(code + 4 + i * 4 % 12, 0);
        timing.store(data + i * 4);
        waited += timing.finish();
    }
    // Three go at once, the first having gone by the third, then each waits a cycle: 2 cycles
    // a store.
    CHECK(waited == 13);

    // With work between, they don't wait.
    IopTiming spaced;
    plain(spaced, code);
    waited = 0;
    for (u32 i = 0; i < 8; ++i) {
        spaced.begin(code + 4, 0);
        spaced.store(data);
        waited += spaced.finish();
        waited += plain(spaced, code + 8);
    }
    CHECK(waited == 0);
}
