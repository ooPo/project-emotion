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

namespace {

constexpr u32 routine_at = base + 0x100;
constexpr u32 a0 = 4;
constexpr u32 ra = 31;

constexpr u32 jal(u32 target) {
    return (0x03u << 26) | ((target >> 2) & 0x03FFFFFF);
}
constexpr u32 jr(u32 rs) {
    return (rs << 21) | 0x08;
}
constexpr u32 lui(u32 rt, u32 value) {
    return i_type(0x0F, 0, rt, value);
}
constexpr u32 ori(u32 rt, u32 rs, u32 value) {
    return i_type(0x0D, rs, rt, value);
}
constexpr u32 bnel(u32 rs, u32 rt, s32 words) {
    return i_type(0x15, rs, rt, static_cast<u32>(words));
}
constexpr u32 addu(u32 rd, u32 rs, u32 rt) {
    return (rs << 21) | (rt << 16) | (rd << 11) | 0x21;
}

// A loop at `base` that calls `routine` at routine_at and goes round while it answers; the
// load looked at is the routine's `load`th instruction.
std::optional<EePollLoop> find_call(const std::vector<u32>& loop, const std::vector<u32>& routine,
                                    u32 load) {
    return find_ee_call_poll_loop(
        routine_at + load * 4, base + 8, [&](u32 address) -> std::optional<u32> {
            if (address >= routine_at) {
                const u32 index = (address - routine_at) / 4;
                return index < routine.size() ? std::optional{routine[index]} : std::nullopt;
            }
            const u32 index = (address - base) / 4;
            return address >= base && index < loop.size() ? std::optional{loop[index]}
                                                          : std::nullopt;
        });
}

const std::vector<u32> calling_loop = {jal(routine_at), nop, bne(v0, 0, -3), nop};

} // namespace

TEST_CASE("a loop that asks through a call is a poll loop") {
    // Whether either of two channels is busy, as a game asks it of the DMAC.
    const auto loop = find_call(
        calling_loop,
        {lui(v1, 0x1000), addu(a0, 0, 0), ori(v1, v1, 0x9000), lw(v0, v1, 0), andi(v0, v0, 0x100),
         bnel(v0, 0, 7), addiu(a0, 0, 1), lui(v0, 0x1000), ori(v0, v0, 0xA000), lw(v1, v0, 0),
         andi(v1, v1, 0x100), bnel(v1, 0, 1), addiu(a0, 0, 1), jr(ra), addu(v0, a0, 0)},
        3);

    REQUIRE(loop.has_value());
    CHECK(loop->start == base);
    CHECK(loop->branch == base + 8);
    CHECK(loop->callee_start == routine_at);
    CHECK(loop->callee_end == routine_at + 14 * 4);
    REQUIRE(loop->loads.size() == 2);
    CHECK(loop->loads[0].address == 0x10009000);
    CHECK(loop->loads[1].address == 0x1000A000);
}

TEST_CASE("a called routine that stores, counts or calls isn't a poll loop's") {
    const std::vector<u32> asks = {lw(v0, v1, 0), jr(ra), nop};
    CHECK(find_call(calling_loop, asks, 0).has_value());

    CHECK_FALSE(find_call(calling_loop, {lw(v0, v1, 0), sw(v0, sp, 0), jr(ra), nop}, 0));
    // A count kept in a register from one pass to the next.
    CHECK_FALSE(find_call(calling_loop, {lw(v0, v1, 0), addiu(a0, a0, 1), jr(ra), nop}, 0));
    CHECK_FALSE(find_call(calling_loop, {lw(v0, v1, 0), jal(routine_at), nop, jr(ra), nop}, 0));
    // A branch back inside it.
    CHECK_FALSE(find_call(calling_loop, {lw(v0, v1, 0), bne(v0, 0, -2), nop, jr(ra), nop}, 0));
    // No return in reach.
    CHECK_FALSE(find_call(calling_loop, std::vector<u32>(40, lw(v0, v1, 0)), 0));
}

TEST_CASE("a load whose address the loop makes must make it from constants") {
    CHECK(find_call(calling_loop, {lui(v1, 0x1000), lw(v0, v1, 0), jr(ra), nop}, 1).has_value());
    // The address comes out of memory, which the loop can't be shown to leave alone.
    CHECK_FALSE(find_call(calling_loop, {lw(v1, sp, 0), lw(v0, v1, 0), jr(ra), nop}, 1));
    // A register set on one path only isn't a constant where the paths meet.
    CHECK_FALSE(find_call(calling_loop,
                          {lui(v1, 0x1000), lw(v0, v1, 0), bne(v0, 0, 2), nop, lui(v1, 0x1200),
                           lw(v0, v1, 0), jr(ra), nop},
                          1));
}

TEST_CASE("the branch after the call must go back to it, on what the routine answers") {
    const std::vector<u32> asks = {lw(v0, v1, 0), jr(ra), nop};
    CHECK_FALSE(find_call({jal(routine_at), nop, bne(v0, 0, 2), nop}, asks, 0));
    CHECK_FALSE(find_call({nop, nop, bne(v0, 0, -3), nop}, asks, 0));
    // The call's delay slot sets what the routine reads, each pass: allowed.
    CHECK(find_call({jal(routine_at), lui(v1, 0x1000), bne(v0, 0, -3), nop}, asks, 0).has_value());
    // It counts in the call's delay slot.
    CHECK_FALSE(find_call({jal(routine_at), addiu(a0, a0, 1), bne(v0, 0, -3), nop}, asks, 0));
}
