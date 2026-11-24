#include "ee/ee_link.h"
#include "jit/ir_a64.h"
#include "jit/ir_x64.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <array>
#include <random>
#include <span>
#include <vector>

// The back ends for a host other than this one can't run here, but they can be held to
// assembling what they're given, which AsmJit checks instruction by instruction.

TEST_CASE("the EE JIT's AArch64 routines assemble") {
    std::vector<u8> buffer(64 * 1024);
    u64 epoch = 0;
    u64 remaining = 0;
    u64 linked = 0;
    u64 instructions = 0;
    const EeLinkCheck check{0,    8,   16, 20, 24, &epoch, &remaining, &linked, &instructions,
                            1000, 1004};
    const EeRoutines at = assemble_ee_routines_a64(buffer, check, 64, &epoch);
    CHECK(at.size > 0);
    CHECK(at.exit > at.enter);
    CHECK(at.link_checks[0] > at.exit);
    CHECK(at.link_checks[1] > at.link_checks[0]);
    CHECK(at.unlinked > at.link_checks[1]);
    CHECK(at.size % 4 == 0); // Whole AArch64 instructions
}

namespace {

u64 dummy(u64, u64, u64, u64, u64, u64) {
    return 1;
}

// A well-formed block of every kind of operation, at random: values used only after they're
// made, groups closed, compares often straight before a guard, an exit or a select that tests
// them, and an exit at the end.
ir::Block random_block(std::mt19937& random, u32 reach) {
    using ir::Op;
    const auto pick = [&](u32 count) { return static_cast<u32>(random() % count); };
    ir::Block block;
    std::vector<ir::Value> values;
    // Operands come from the last `reach` values: a few, as the front end's are short-lived, or
    // more, as values kept across a block are, which needs more than the registers there are.
    const auto any = [&] {
        const auto recent = static_cast<u32>(std::min<std::size_t>(values.size(), reach));
        return values[values.size() - 1 - pick(recent)];
    };
    const auto add = [&](ir::Operation o) {
        o.counted = static_cast<u32>(block.operations.size());
        const ir::Value v = block.add(o);
        return v;
    };
    const auto constant = [&] {
        static constexpr std::array<u64, 10> interesting{
            0, 1, 4095, 4096, 0x12345, 0xFFFFFFFF, 0xFFFFFFF0, ~u64{0}, u64{1} << 40, 0x8000};
        return pick(2) == 0 ? interesting[pick(10)] : (u64{static_cast<u32>(random())} << pick(33));
    };
    const ir::Args call_args{{ir::Arg::Kind::jit, 0},           {ir::Arg::Kind::state, 0},
                             {ir::Arg::Kind::constant, 0x1234}, {ir::Arg::Kind::constant, 0x100000},
                             {ir::Arg::Kind::unreported, 0},    {ir::Arg::Kind::constant, 3}};
    const auto fn = reinterpret_cast<const void*>(&dummy);
    for (u32 i = 0; i < 4; ++i) {
        values.push_back(add({.op = Op::Const, .imm = constant()}));
        values.push_back(add({.op = Op::Load,
                              .size = static_cast<u8>(1u << pick(4)),
                              .sign = pick(2) == 0,
                              .imm = pick(20000)}));
    }
    static constexpr std::array binaries{Op::Add,   Op::Sub,   Op::And,   Op::Or,    Op::Xor,
                                         Op::Shl,   Op::Shr,   Op::Sar,   Op::Add32, Op::Sub32,
                                         Op::Shl32, Op::Shr32, Op::Sar32, Op::Mul};
    static constexpr std::array compares{Op::Lt, Op::Ltu, Op::Gtu,       Op::Eq,
                                         Op::Ne, Op::Ge,  Op::Overflow32};
    const u32 length = 10 + pick(60);
    for (u32 n = 0; n < length; ++n) {
        switch (pick(12)) {
        case 0: values.push_back(add({.op = Op::Const, .imm = constant()})); break;
        case 1:
            add({.op = Op::Store,
                 .size = static_cast<u8>(1u << pick(4)),
                 .a = any(),
                 .imm = pick(20000)});
            break;
        case 2: {
            const Op unary = std::array{Op::Not, Op::Sext32, Op::Zext32}[pick(3)];
            values.push_back(add({.op = unary, .a = any()}));
            break;
        }
        case 3: {
            const ir::Value test =
                add({.op = compares[pick(compares.size())], .a = any(), .b = any()});
            values.push_back(add({.op = Op::Select, .a = test, .b = any(), .c = any()}));
            break;
        }
        case 4: {
            const ir::Value test =
                add({.op = compares[pick(compares.size())], .a = any(), .b = any()});
            add({.op = Op::ExitIf, .b = test, .imm = 0x100000 + pick(64) * 4});
            break;
        }
        case 5:
            add({.op = Op::Interpret,
                 .a = pick(2) == 0 ? any() : ir::none,
                 .imm = 0x100000,
                 .call = fn,
                 .call_args = call_args});
            break;
        case 6: {
            // A group: a guard on a compare, a memory access, and a call.
            add({.op = Op::Begin,
                 .a = pick(2) == 0 ? any() : ir::none,
                 .imm = 0x100000,
                 .call = fn,
                 .call_args = call_args});
            const ir::Value test =
                add({.op = compares[pick(compares.size())], .a = any(), .b = any()});
            add({.op = Op::Guard, .a = test});
            const u8 size = static_cast<u8>(1u << pick(5));
            const bool store = pick(2) == 0;
            const ir::Value host =
                add({.op = Op::HostAddr, .size = size, .sign = store, .a = any()});
            if (size == 16) {
                const ir::Value held = add({.op = Op::StateAddr, .imm = pick(512) * 16});
                add(store ? ir::Operation{.op = Op::Copy16, .a = held, .b = host}
                          : ir::Operation{.op = Op::Copy16, .a = host, .b = held});
            } else if (store) {
                add({.op = Op::StoreHost, .size = size, .a = host, .b = any()});
            } else {
                values.push_back(
                    add({.op = Op::LoadHost, .size = size, .sign = pick(2) == 0, .a = host}));
            }
            const ir::Value called =
                add({.op = Op::Call, .call = fn, .call_args = {{ir::Arg::Kind::constant, 7}}});
            add({.op = Op::Guard, .a = called});
            add({.op = Op::End});
            break;
        }
        case 7: values.push_back(add({.op = Op::Unreported})); break;
        default:
            values.push_back(add({.op = binaries[pick(binaries.size())], .a = any(), .b = any()}));
            break;
        }
    }
    if (pick(2) == 0) {
        add({.op = Op::Exit, .a = any()});
    } else {
        add({.op = Op::Exit, .imm = 0x100000});
    }
    return block;
}

} // namespace

TEST_CASE("both back ends compile any well-formed block") {
    std::vector<u8> buffer(256 * 1024);
    u64 links = 0;
    const ir::X64Runtime runtime{0x228,
                                 0x22C,
                                 0,
                                 0x10000,
                                 12,
                                 4096,
                                 buffer.data(),
                                 {buffer.data() + 16, buffer.data() + 32},
                                 buffer.data() + 48,
                                 [&] { return reinterpret_cast<u64>(&links) + 8 * links++; }};
    ir::X64Backend x64;
    ir::A64Backend a64;
    const u32 reach = GENERATE(6u, 16u);
    INFO("operands from the last " << reach << " values");
    for (u32 seed = 1; seed <= 2000; ++seed) {
        INFO("seed " << seed);
        std::mt19937 random{seed};
        const ir::Block block = random_block(random, reach);
        INFO(ir::describe(block));
        const auto on_x64 = x64.compile(block, runtime, std::span{buffer}.subspan(1024));
        const auto on_a64 = a64.compile(block, runtime, std::span{buffer}.subspan(1024));
        // Nothing here keeps more values alive than registers and slots hold together.
        REQUIRE(on_x64);
        REQUIRE(on_a64);
        CHECK(on_a64->size % 4 == 0);
    }
}
