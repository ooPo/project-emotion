#include "ee/ee_poll_loop.h"

#include <catch2/catch_test_macros.hpp>
#include <optional>
#include <vector>

namespace {

constexpr u32 base = 0x00100000;

constexpr u32 i_type(u32 opcode, u32 rs, u32 rt, u32 immediate) {
    return (opcode << 26) | (rs << 21) | (rt << 16) | (immediate & 0xFFFF);
}

constexpr u32 lw(u32 rt, u32 rs, u32 offset) {
    return i_type(0x23, rs, rt, offset);
}
constexpr u32 sw(u32 rt, u32 rs, u32 offset) {
    return i_type(0x2B, rs, rt, offset);
}
constexpr u32 andi(u32 rt, u32 rs, u32 value) {
    return i_type(0x0C, rs, rt, value);
}
constexpr u32 addiu(u32 rt, u32 rs, u32 value) {
    return i_type(0x09, rs, rt, value);
}
constexpr u32 beq(u32 rs, u32 rt, s32 words) {
    return i_type(0x04, rs, rt, static_cast<u32>(words));
}
constexpr u32 bne(u32 rs, u32 rt, s32 words) {
    return i_type(0x05, rs, rt, static_cast<u32>(words));
}
constexpr u32 nop = 0;
constexpr u32 v0 = 2;
constexpr u32 v1 = 3;
constexpr u32 sp = 29;

std::optional<EePollLoop> find(const std::vector<u32>& code) {
    return find_ee_poll_loop(base, [&](u32 address) -> std::optional<u32> {
        const u32 index = (address - base) / 4;
        if (address < base || index >= code.size()) {
            return std::nullopt;
        }
        return code[index];
    });
}

} // namespace

TEST_CASE("a loop waiting on a status bit is a poll loop") {
    const auto loop = find({lw(v0, v1, 0), andi(v0, v0, 4), beq(v0, 0, -3), nop});

    REQUIRE(loop.has_value());
    CHECK(loop->start == base);
    CHECK(loop->branch == base + 8);
    REQUIRE(loop->loads.size() == 1);
    CHECK(loop->loads[0].base == v1);
}

TEST_CASE("a poll loop may leave early") {
    const auto loop = find(
        {lw(v0, v1, 0), andi(v0, v0, 4), bne(v0, 0, 4), nop, lw(v0, sp, 0), beq(v0, 0, -6), nop});

    REQUIRE(loop.has_value());
    CHECK(loop->branch == base + 20);
    CHECK(loop->loads.size() == 2);
}

TEST_CASE("a loop that counts isn't a poll loop") {
    // A timeout changes on every pass, so passes can't be skipped.
    CHECK_FALSE(find({lw(v0, v1, 0), addiu(5, 5, 1), andi(v0, v0, 4), beq(v0, 0, -4), nop}));
}

TEST_CASE("a loop that stores isn't a poll loop") {
    CHECK_FALSE(find({lw(v0, v1, 0), sw(v0, sp, 0), beq(v0, 0, -3), nop}));
}

TEST_CASE("a loop whose address changes isn't a poll loop") {
    CHECK_FALSE(find({lw(v0, v1, 0), addiu(v1, v1, 4), beq(v0, 0, -3), nop}));
}

TEST_CASE("a loop that needs its delay slot from the last pass isn't a poll loop") {
    // The delay slot writes what the next pass reads first.
    CHECK_FALSE(find({lw(v0, v1, 0), beq(v0, 0, -2), addiu(v1, v0, 0)}));
}
