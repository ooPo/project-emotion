// The interpreter's timing with ee_timing.h's rules: what one more instruction costs a short
// program, by the cycles two programs take to reach their end, so that their cold start cancels.

#include "bus/bus.h"
#include "ee/ee_interpreter.h"
#include "ee/ee_timing.h"

#include <catch2/catch_test_macros.hpp>
#include <vector>

namespace {

constexpr u32 code_base = 0x80100000; // kseg0: cached, unmapped
constexpr u32 data_base = 0x80200000;
constexpr u32 uncached_data = 0xA0200000;

constexpr u32 i_type(u32 opcode, u32 rs, u32 rt, u32 immediate) {
    return (opcode << 26) | (rs << 21) | (rt << 16) | (immediate & 0xFFFF);
}
constexpr u32 r_type(u32 funct, u32 rs, u32 rt, u32 rd) {
    return (rs << 21) | (rt << 16) | (rd << 11) | funct;
}
constexpr u32 addu(u32 rd, u32 rs, u32 rt) {
    return r_type(0x21, rs, rt, rd);
}
constexpr u32 lw(u32 rt, u32 base, u32 offset) {
    return i_type(0x23, base, rt, offset);
}
constexpr u32 sw(u32 rt, u32 base, u32 offset) {
    return i_type(0x2B, base, rt, offset);
}
constexpr u32 bne(u32 rs, u32 rt, u32 offset) {
    return i_type(0x05, rs, rt, offset);
}
constexpr u32 mult(u32 rd, u32 rs, u32 rt) {
    return r_type(0x18, rs, rt, rd);
}
constexpr u32 mult1(u32 rd, u32 rs, u32 rt) {
    return (0x1Cu << 26) | r_type(0x18, rs, rt, rd);
}
constexpr u32 bnel(u32 rs, u32 rt, u32 offset) {
    return i_type(0x15, rs, rt, offset);
}
constexpr u32 nop = 0;
constexpr u32 spin = i_type(0x04, 0, 0, 0xFFFF); // beq $0, $0, itself

// The cycles from reset to the end of `code`, run with timing: when the instruction after it
// starts, before it issues.
u64 cycles_for(const std::vector<u32>& code) {
    Memory ram{4 * 1024 * 1024};
    Bus bus;
    bus.map_memory(0, ram, Bus::Access::ReadWrite);
    EeState state;
    state.gpr[2].dwords[0] = static_cast<u64>(static_cast<s64>(static_cast<s32>(data_base)));
    state.gpr[3].dwords[0] = static_cast<u64>(static_cast<s64>(static_cast<s32>(uncached_data)));
    state.jump_to(code_base);
    u32 address = code_base & 0x1FFFFFFF;
    for (const u32 word : code) {
        bus.write<u32>(address, word);
        address += 4;
    }
    bus.write<u32>(address, spin);

    EeInterpreter interpreter{bus};
    interpreter.use_timing(true);
    u64 reached = 0;
    interpreter.set_breakpoint(code_base + static_cast<u32>(code.size()) * 4,
                               [&reached](EeState& at) { reached = at.cycles; });
    interpreter.run(state, 10'000);
    REQUIRE(reached != 0);
    return reached;
}

// What `added` costs on top of `before`.
s64 cost(const std::vector<u32>& before, const std::vector<u32>& added) {
    std::vector<u32> longer = before;
    longer.insert(longer.end(), added.begin(), added.end());
    return static_cast<s64>(cycles_for(longer)) - static_cast<s64>(cycles_for(before));
}

// The NOP takes the first fetch's miss, after which nothing pairs.
const std::vector<u32> start = {nop, addu(10, 10, 0)};

} // namespace

TEST_CASE("two independent ALU instructions issue in one cycle") {
    CHECK(cost(start, {addu(8, 8, 0), addu(9, 9, 0)}) == 1);
    CHECK(cost(start, {addu(8, 8, 0), addu(9, 9, 0), addu(11, 11, 0), addu(12, 12, 0)}) == 2);
}

TEST_CASE("an instruction that needs the one before's result issues a cycle later") {
    // Independent, the second pairs with the first, and the third with the fourth; dependent,
    // the second waits for the first and pairs with the third, and the fourth goes alone.
    const s64 independent = cost(start, {addu(8, 9, 0), addu(11, 11, 0), addu(12, 12, 0)});
    const s64 dependent = cost(start, {addu(8, 10, 0), addu(11, 11, 0), addu(12, 12, 0)});
    CHECK(dependent - independent == 1);
}

TEST_CASE("a load's result is ready two cycles after it issues") {
    // The first load brings the line in, and the ADDU waits for it.
    const std::vector<u32> load = {lw(12, 2, 0), addu(12, 12, 0), lw(8, 2, 4)};
    CHECK(cost(load, {addu(9, 8, 0)}) - cost(load, {addu(9, 11, 0)}) == 1);
}

TEST_CASE("a load from a line still being filled waits for it") {
    // The second load issues a cycle after the first, and its value comes with the first's.
    const std::vector<u32> load = {lw(12, 2, 0), lw(8, 2, 4)};
    CHECK(cost(load, {addu(9, 8, 0)}) == ee_timing::load_miss + ee_timing::page_miss - 1);
}

TEST_CASE("work that doesn't need a missing load's value goes on while it's fetched") {
    // The load pairs with the instruction before; its line is in RDRAM's closed page.
    std::vector<u32> load = start;
    load.push_back(lw(8, 2, 0));
    CHECK(cost(load, {addu(9, 9, 0), addu(11, 11, 0)}) == 1);
    CHECK(cost(load, {addu(9, 8, 0)}) == ee_timing::load_miss + ee_timing::page_miss);
}

TEST_CASE("stores to uncached memory take the bus one at a time") {
    // The first pairs with the instruction before and doesn't wait; the second waits for it.
    CHECK(cost(start, {sw(0, 3, 0)}) == 0);
    CHECK(cost(start, {sw(0, 3, 0), sw(0, 3, 4)}) == ee_timing::uncached_store);
}

TEST_CASE("each multiplier takes a MULT every two cycles") {
    // The first pairs with the instruction before; the second waits for its pipe.
    CHECK(cost(start, {mult(8, 12, 13), mult(11, 12, 13)}) == ee_timing::multiplier_busy);
    CHECK(cost(start, {mult(8, 12, 13), mult1(11, 12, 13)}) == 1);
}

TEST_CASE("a branch-likely that skips its delay slot costs as a wrong guess") {
    // Both pair with the instruction before; BNE's slot then takes a cycle.
    CHECK(cost(start, {bnel(0, 0, 1), nop}) - cost(start, {bne(0, 0, 1), nop}) ==
          ee_timing::likely_skipped - 1);
}
