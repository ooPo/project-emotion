#include "common/host_float.h"
#include "ee/ee_link.h"
#include "jit/ir_eval.h"
#include "jit/ir_host.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <sys/mman.h>

#include <algorithm>
#include <array>
#include <cstring>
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
    const EeRoutines at = assemble_ee_routines_a64(buffer, check, &epoch);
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
    const ir::Runtime runtime{0x228,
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

namespace {

// Floats a lane may start with: zeros, denormals, and normal values of every size, but no
// infinities or NaNs, which the float operations aren't given.
u32 random_float(std::mt19937& random) {
    const auto next = [&] { return static_cast<u32>(random()); };
    const u32 sign = (next() & 1) << 31;
    switch (next() % 6) {
    case 0: return sign;
    case 1: return sign | (next() & 0x7FFFFF); // Denormal, or zero
    case 2: return sign | ((1 + next() % 254) << 23) | (next() & 0x7FFFFF);
    case 3: return sign | ((120 + next() % 16) << 23) | (next() & 0x7FFFFF); // Near one
    case 4: return sign | ((150 + next() % 10) << 23);                       // Near 2^31
    default: return sign | ((250 + next() % 5) << 23) | (next() & 0x7FFFFF); // Huge
    }
}

// A block of vector operations at random, over a state of 64 quadwords whose first 32 hold
// floats and the rest anything: floats come only from there and from float operations, which give
// no infinities or NaNs in the PS2's mode, and everything else is stored, compared or masked.
ir::Block random_vector_block(std::mt19937& random) {
    using ir::Op;
    const auto pick = [&](u32 count) { return static_cast<u32>(random() % count); };
    ir::Block block;
    std::vector<ir::Value> floats;
    std::vector<ir::Value> vectors;
    const auto add = [&](ir::Operation o) { return block.add(o); };
    const auto recent = [&](const std::vector<ir::Value>& from) {
        return from[from.size() - 1 -
                    pick(static_cast<u32>(std::min<std::size_t>(from.size(), 4)))];
    };
    const auto any_float = [&] { return recent(floats); };
    const auto any_vector = [&] {
        return pick(2) == 0 || vectors.empty() ? any_float() : recent(vectors);
    };
    const auto fn = reinterpret_cast<const void*>(&dummy);
    for (u32 i = 0; i < 4; ++i) {
        floats.push_back(add({.op = Op::VLoad, .imm = pick(32) * 16}));
    }
    const u32 length = 10 + pick(60);
    for (u32 n = 0; n < length; ++n) {
        switch (pick(16)) {
        case 0: floats.push_back(add({.op = Op::VLoad, .imm = pick(32) * 16})); break;
        case 1: vectors.push_back(add({.op = Op::VLoad, .imm = (32 + pick(32)) * 16})); break;
        case 2: add({.op = Op::VStore, .a = any_vector(), .imm = (32 + pick(32)) * 16}); break;
        case 3: {
            const ir::Value at = add({.op = Op::StateAddr, .imm = (32 + pick(32)) * 16});
            if (pick(2) == 0) {
                add({.op = Op::VStoreHost, .a = at, .b = any_vector()});
            } else {
                vectors.push_back(add({.op = Op::VLoadHost, .a = at}));
            }
            break;
        }
        case 4: {
            const ir::Value word = add({.op = Op::Load, .size = 4, .imm = pick(128) * 4});
            floats.push_back(add({.op = Op::VSplat, .a = word}));
            break;
        }
        case 5:
            floats.push_back(add({.op = Op::VShuffle, .a = any_float(), .imm = pick(256)}));
            break;
        case 6: {
            const Op op = std::array{Op::VAddF, Op::VSubF, Op::VMulF}[pick(3)];
            floats.push_back(add({.op = op, .a = any_float(), .b = any_float()}));
            break;
        }
        case 7: {
            const Op op = std::array{Op::VEqF, Op::VNeF}[pick(2)];
            vectors.push_back(add({.op = op, .a = any_float(), .b = any_float()}));
            break;
        }
        case 8: {
            const Op op = std::array{Op::VAnd,  Op::VOr,   Op::VXor,  Op::VAndNot,
                                     Op::VEq32, Op::VGt32, Op::VSub32}[pick(7)];
            vectors.push_back(add({.op = op, .a = any_vector(), .b = any_vector()}));
            break;
        }
        case 9:
            vectors.push_back(add({.op = Op::VSar32, .a = any_vector(), .imm = pick(32)}));
            break;
        case 10: vectors.push_back(add({.op = Op::VToInt, .a = any_float()})); break;
        case 11: floats.push_back(add({.op = Op::VFromInt, .a = any_vector()})); break;
        case 12: {
            const ir::Value mask = add({.op = Op::VMask, .a = any_vector()});
            add({.op = Op::Store, .size = 8, .a = mask, .imm = 0x400 + pick(64) * 8});
            break;
        }
        case 13:
            vectors.push_back(add({.op = Op::VNarrow, .a = any_vector(), .b = any_vector()}));
            break;
        case 14: {
            const ir::Value narrowed =
                add({.op = Op::VNarrow, .a = any_vector(), .b = any_vector()});
            const ir::Value mask = add({.op = Op::VMaskNibbles, .a = narrowed, .b = any_vector()});
            add({.op = Op::Store, .size = 8, .a = mask, .imm = 0x400 + pick(64) * 8});
            break;
        }
        default:
            // Nothing outlives a call in a register, so the vectors live on go to their slots.
            add({.op = Op::Call,
                 .size = 0,
                 .call = fn,
                 .call_args = {{ir::Arg::Kind::constant, 1}}});
            break;
        }
    }
    // The last floats kept, so that the float operations' results are seen.
    for (std::size_t n = floats.size() >= 4 ? floats.size() - 4 : 0; n < floats.size(); ++n) {
        add({.op = Op::VStore, .a = floats[n], .imm = (32 + pick(32)) * 16});
    }
    add({.op = Op::Return, .a = add({.op = Op::Const, .imm = 0})});
    return block;
}

} // namespace

TEST_CASE("the host's vector operations do what the evaluator does") {
    constexpr std::size_t code_size = 1024 * 1024;
    void* memory = mmap(nullptr, code_size, PROT_READ | PROT_WRITE | PROT_EXEC,
                        MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    REQUIRE(memory != MAP_FAILED);
    const std::span<u8> code{static_cast<u8*>(memory), code_size};

    // Blocks are functions here, returning through the host's routines.
    const ir::Routines at = ir::assemble_function_routines(code);
    ir::HostBackend backend;
    using Enter = u64 (*)(u8*, void*, const u8*);
    const auto enter = reinterpret_cast<Enter>(code.data() + at.enter);
    ir::Runtime runtime;
    runtime.exit = code.data() + at.exit;
    u8* const block_code = code.data() + 64 * 1024;

    for (u32 seed = 1; seed <= 2000; ++seed) {
        INFO("seed " << seed);
        std::mt19937 random{seed};
        const ir::Block block = random_vector_block(random);
        INFO(ir::describe(block));

        std::array<u32, 512> start{};
        for (u32 n = 0; n < 128; ++n) {
            start[n] = random_float(random);
        }
        for (u32 n = 128; n < 512; ++n) {
            start[n] = static_cast<u32>(random());
        }
        std::array<u32, 512> evaluated = start;
        std::array<u32, 512> compiled = start;

        const auto placed = backend.compile(block, runtime, code.subspan(64 * 1024));
        REQUIRE(placed);
        __builtin___clear_cache(reinterpret_cast<char*>(block_code),
                                reinterpret_cast<char*>(block_code + placed->size));
        const host_float::Mode mode{host_float::ps2_mode};
        const ir::EvalContext context{
            reinterpret_cast<u8*>(evaluated.data()), nullptr, nullptr, -1, -1, 0, 0, 12, 1};
        ir::evaluate(block, context);
        enter(reinterpret_cast<u8*>(compiled.data()), nullptr, block_code);
        for (u32 n = 0; n < 512; ++n) {
            INFO("word " << n);
            REQUIRE(evaluated[n] == compiled[n]);
        }
    }
    munmap(memory, code_size);
}

namespace {

// A block of labelled stretches at random that branch among themselves, forwards and back, and
// end when a count in the state's first word runs out: each stretch counts it down, works on the
// state's other words with values of its own, and branches on one of them, or on.
ir::Block random_labelled_block(std::mt19937& random) {
    using ir::Op;
    const auto pick = [&](u32 count) { return static_cast<u32>(random() % count); };
    ir::Block block;
    const auto add = [&](ir::Operation o) { return block.add(o); };
    const auto constant = [&](u64 value) { return add({.op = Op::Const, .imm = value}); };
    const u32 stretches = 2 + pick(6);
    const u32 end = stretches;
    const auto fn = reinterpret_cast<const void*>(&dummy);
    for (u32 stretch = 0; stretch < stretches; ++stretch) {
        add({.op = Op::Label, .imm = stretch});
        const ir::Value count =
            add({.op = Op::Sub, .a = add({.op = Op::Load, .size = 4, .imm = 0}), .b = constant(1)});
        add({.op = Op::Store, .size = 4, .a = count, .imm = 0});
        add({.op = Op::Branch, .a = add({.op = Op::Eq, .a = count, .b = constant(0)}), .imm = end});
        std::vector<ir::Value> values{count};
        for (u32 n = 1 + pick(12); n > 0; --n) {
            const auto any = [&] {
                return values[values.size() - 1 -
                              pick(std::min<u32>(static_cast<u32>(values.size()), 4))];
            };
            switch (pick(6)) {
            case 0:
                values.push_back(add({.op = Op::Load, .size = 4, .imm = (1 + pick(63)) * 4}));
                break;
            case 1: add({.op = Op::Store, .size = 4, .a = any(), .imm = (1 + pick(63)) * 4}); break;
            case 2: values.push_back(add({.op = Op::Add, .a = any(), .b = any()})); break;
            case 3:
                values.push_back(add({.op = Op::Xor, .a = any(), .b = constant(random())}));
                break;
            case 4:
                values.push_back(add({.op = Op::Shr, .a = any(), .b = constant(pick(8))}));
                break;
            default:
                // Values living on go to their slots, which must be free again at the next label.
                add({.op = Op::Call,
                     .size = 0,
                     .call = fn,
                     .call_args = {{ir::Arg::Kind::constant, 1}}});
                break;
            }
        }
        const ir::Value test = add({.op = Op::And, .a = values.back(), .b = constant(1)});
        add({.op = Op::Store, .size = 4, .a = values.back(), .imm = (1 + pick(63)) * 4});
        add({.op = Op::Branch, .a = test, .imm = pick(stretches)});
        add({.op = Op::Branch, .imm = pick(2) == 0 ? (stretch + 1) % stretches : pick(stretches)});
    }
    add({.op = Op::Label, .imm = end});
    add({.op = Op::Return, .a = constant(0)});
    return block;
}

} // namespace

namespace {

// A fallback that leaves the caller-saved registers other than they were.
u64 clobbering_fallback(u64, u64, u64, u64, u64, u64) {
    static std::array<u8, 4096> scratch;
    volatile u8 fill = 0x5A;
    std::memset(scratch.data(), fill, scratch.size());
    volatile double sum = 0;
    for (int n = 1; n < 64; ++n) {
        sum = sum + 1.0 / n;
    }
    return 1;
}

} // namespace

TEST_CASE("values living past a group are as they were after its fallback runs") {
    constexpr std::size_t code_size = 1024 * 1024;
    void* memory = mmap(nullptr, code_size, PROT_READ | PROT_WRITE | PROT_EXEC,
                        MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    REQUIRE(memory != MAP_FAILED);
    const std::span<u8> code{static_cast<u8*>(memory), code_size};
    const ir::Routines at = ir::assemble_function_routines(code);
    ir::HostBackend backend;
    using Enter = u64 (*)(u8*, void*, const u8*);
    const auto enter = reinterpret_cast<Enter>(code.data() + at.enter);
    ir::Runtime runtime;
    runtime.exit = code.data() + at.exit;
    u8* const block_code = code.data() + 64 * 1024;

    // More values than either pool has registers, made before a group whose guard sends it to
    // its fallback, or not, and all used after it.
    using ir::Op;
    ir::Block block;
    std::vector<ir::Value> scalars;
    std::vector<ir::Value> vectors;
    for (u32 n = 0; n < 10; ++n) {
        scalars.push_back(block.add({.op = Op::Load, .size = 8, .imm = 8 + n * 8}));
    }
    for (u32 n = 0; n < 15; ++n) {
        vectors.push_back(block.add({.op = Op::VLoad, .imm = 256 + n * 16}));
    }
    block.add({.op = Op::Begin,
               .call = reinterpret_cast<const void*>(&clobbering_fallback),
               .call_args = {{ir::Arg::Kind::constant, 0}}});
    block.add({.op = Op::Guard, .a = block.add({.op = Op::Load, .size = 4, .imm = 0})});
    block.add({.op = Op::End});
    for (u32 n = 0; n < scalars.size(); ++n) {
        block.add({.op = Op::Store, .size = 8, .a = scalars[n], .imm = 1024 + n * 8});
    }
    for (u32 n = 0; n < vectors.size(); ++n) {
        block.add({.op = Op::VStore, .a = vectors[n], .imm = 1280 + n * 16});
    }
    block.add({.op = Op::Return, .a = block.add({.op = Op::Const, .imm = 0})});

    const auto placed = backend.compile(block, runtime, code.subspan(64 * 1024));
    REQUIRE(placed);
    __builtin___clear_cache(reinterpret_cast<char*>(block_code),
                            reinterpret_cast<char*>(block_code + placed->size));
    for (const u32 falls_back : {1u, 0u}) {
        INFO("falls back " << falls_back);
        std::mt19937 random{falls_back + 7};
        std::array<u32, 512> start{};
        for (u32& word : start) {
            word = static_cast<u32>(random());
        }
        start[0] = falls_back;
        std::array<u32, 512> evaluated = start;
        std::array<u32, 512> compiled = start;
        const ir::EvalContext context{
            reinterpret_cast<u8*>(evaluated.data()), nullptr, nullptr, -1, -1, 0, 0, 12, 1};
        ir::evaluate(block, context);
        enter(reinterpret_cast<u8*>(compiled.data()), nullptr, block_code);
        CHECK(evaluated == compiled);
        CHECK(std::equal(start.begin() + 2, start.begin() + 22, compiled.begin() + 256));
    }
    munmap(memory, code_size);
}

TEST_CASE("the host's labels and branches go where the evaluator's do") {
    constexpr std::size_t code_size = 1024 * 1024;
    void* memory = mmap(nullptr, code_size, PROT_READ | PROT_WRITE | PROT_EXEC,
                        MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    REQUIRE(memory != MAP_FAILED);
    const std::span<u8> code{static_cast<u8*>(memory), code_size};
    const ir::Routines at = ir::assemble_function_routines(code);
    ir::HostBackend backend;
    using Enter = u64 (*)(u8*, void*, const u8*);
    const auto enter = reinterpret_cast<Enter>(code.data() + at.enter);
    ir::Runtime runtime;
    runtime.exit = code.data() + at.exit;
    u8* const block_code = code.data() + 64 * 1024;

    for (u32 seed = 1; seed <= 2000; ++seed) {
        INFO("seed " << seed);
        std::mt19937 random{seed};
        const ir::Block block = random_labelled_block(random);
        INFO(ir::describe(block));
        std::array<u32, 64> start{};
        for (u32& word : start) {
            word = static_cast<u32>(random());
        }
        start[0] = 1 + static_cast<u32>(random() % 200); // Stretches to run
        std::array<u32, 64> evaluated = start;
        std::array<u32, 64> compiled = start;

        const auto placed = backend.compile(block, runtime, code.subspan(64 * 1024));
        REQUIRE(placed);
        __builtin___clear_cache(reinterpret_cast<char*>(block_code),
                                reinterpret_cast<char*>(block_code + placed->size));
        const ir::EvalContext context{
            reinterpret_cast<u8*>(evaluated.data()), nullptr, nullptr, -1, -1, 0, 0, 12, 1};
        ir::evaluate(block, context);
        enter(reinterpret_cast<u8*>(compiled.data()), nullptr, block_code);
        CHECK(evaluated == compiled);
        CHECK(compiled[0] == 0);
    }

    // A value made before a label and used after it isn't held anywhere on the ways in, and the
    // block isn't compiled.
    ir::Block crossing;
    const ir::Value early = crossing.add({.op = ir::Op::Load, .size = 4, .imm = 4});
    crossing.add({.op = ir::Op::Label, .imm = 0});
    crossing.add({.op = ir::Op::Store, .size = 4, .a = early, .imm = 8});
    crossing.add({.op = ir::Op::Return, .a = early});
    CHECK_FALSE(backend.compile(crossing, runtime, code.subspan(64 * 1024)));
    munmap(memory, code_size);
}
