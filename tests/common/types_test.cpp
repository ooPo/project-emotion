#include "common/types.h"

#include <catch2/catch_test_macros.hpp>

TEST_CASE("u128 lanes share little-endian storage") {
    u128 value{};
    value.dwords = {0x0706050403020100, 0x0f0e0d0c0b0a0908};

    CHECK(value.bytes[0] == 0x00);
    CHECK(value.bytes[15] == 0x0f);
    CHECK(value.words[1] == 0x07060504);
    CHECK(value.halves[7] == 0x0f0e);
}

TEST_CASE("chip clocks keep their hardware ratios") {
    CHECK(ticks_per_bus_cycle / ticks_per_ee_cycle == 2);
    CHECK(ticks_per_iop_cycle / ticks_per_ee_cycle == 8);
}
