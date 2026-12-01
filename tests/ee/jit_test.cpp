#include "bus/bus.h"
#include "common/host_float.h"
#include "ee/ee_decoder.h"
#include "ee/ee_exceptions.h"
#include "ee/ee_interpreter.h"
#include "ee/ee_jit.h"
#include "ee/ee_mmu.h"
#include "vu/vector_unit.h"
#include "vu/vu_arithmetic.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <memory>
#include <optional>
#include <random>
#include <vector>

// The JIT must leave exactly what the interpreter leaves, cycle for cycle, so these run the same
// code through both and compare everything.

namespace {

constexpr u32 code_base = 0x00100000;
constexpr u32 data_base = 0x00200000;
constexpr u32 base_reg = 28; // Holds data_base, and nothing writes it
constexpr u32 code_reg = 30; // Holds code_base, and nothing writes it
constexpr u32 data_size = 0x800;

constexpr u32 i_type(u32 opcode, u32 rs, u32 rt, u32 immediate) {
    return (opcode << 26) | (rs << 21) | (rt << 16) | (immediate & 0xFFFF);
}
constexpr u32 r_type(u32 funct, u32 rs, u32 rt, u32 rd, u32 sa = 0) {
    return (rs << 21) | (rt << 16) | (rd << 11) | ((sa & 31) << 6) | funct;
}
constexpr u32 regimm(u32 kind, u32 rs, u32 immediate) {
    return i_type(0x01, rs, kind, immediate);
}
constexpr u32 jump(u32 opcode, u32 address) {
    return (opcode << 26) | ((address >> 2) & 0x03FFFFFF);
}

// Whether the JIT's blocks are compiled, or their IR evaluated (docs/jit-ir.md), as every test runs
// them.
enum class Path { compiled, evaluated };
Path compile_path = Path::compiled;

// One machine, running one engine.
struct Rig {
    explicit Rig(bool jit, VectorUnits* vector_units = nullptr, bool unit_costs = true) {
        bus.map_memory(0, ram, Bus::Access::ReadWrite);
        if (jit) {
            // One cycle an instruction, as the interpreter charges, so that both stop at the same
            // instruction and their results can be compared exactly.
            auto compiled = std::make_unique<EeJit>(bus, vector_units);
            compiled->use_unit_costs(unit_costs);
            compiled->evaluate_ir(compile_path == Path::evaluated);
            compiled->compile_fpu_branches(true); // The realtime machine's; else the interpreter's
            engine = std::move(compiled);
        } else {
            engine = std::make_unique<EeInterpreter>(bus, vector_units);
        }
        state.jump_to(code_base);
    }

    void load(const std::vector<u32>& code) {
        for (std::size_t i = 0; i < code.size(); ++i) {
            bus.write<u32>(code_base + static_cast<u32>(i * 4), code[i]);
        }
    }

    // Runs in slices of the given sizes, as the scheduler hands out time.
    u64 run(const std::vector<u64>& slices) {
        u64 total = 0;
        for (const u64 slice : slices) {
            total += engine->run(state, slice);
        }
        return total;
    }

    Memory ram{4 * 1024 * 1024};
    Bus bus;
    EeState state;
    std::unique_ptr<EeEngine> engine;
};

void check_same(Rig& interpreted, Rig& compiled) {
    const EeState& a = interpreted.state;
    const EeState& b = compiled.state;

    CHECK(a.pc == b.pc);
    CHECK(a.next_pc == b.next_pc);
    CHECK(a.in_delay_slot == b.in_delay_slot);
    for (u32 reg = 0; reg < 32; ++reg) {
        INFO("register " << reg);
        CHECK(a.gpr[reg].dwords[0] == b.gpr[reg].dwords[0]);
        CHECK(a.gpr[reg].dwords[1] == b.gpr[reg].dwords[1]);
    }
    CHECK(a.fpr == b.fpr);
    CHECK(a.hi.dwords[0] == b.hi.dwords[0]);
    CHECK(a.lo.dwords[0] == b.lo.dwords[0]);
    CHECK(a.hi.dwords[1] == b.hi.dwords[1]);
    CHECK(a.lo.dwords[1] == b.lo.dwords[1]);
    CHECK(a.sa == b.sa);
    for (u32 reg = 0; reg < 32; ++reg) {
        INFO("COP0 register " << reg);
        CHECK(a.cop0[reg] == b.cop0[reg]);
    }

    const auto memory_a = interpreted.ram.bytes();
    const auto memory_b = compiled.ram.bytes();
    CHECK(std::memcmp(memory_a.data() + data_base, memory_b.data() + data_base, data_size) == 0);
    CHECK(std::memcmp(memory_a.data() + code_base, memory_b.data() + code_base, 0x1000) == 0);
}

// Starts the program in kseg0, where kernel mode needs no TLB, with the timer interrupt enabled
// and Count reaching Compare at `compare`. The handler, in RAM at the interrupt vector, counts in
// R7 and spins, with EXL keeping further interrupts out.
void start_with_timer(Rig& rig, u32 compare) {
    constexpr u32 kseg0 = 0x80000000;
    constexpr u32 vector = 0x200;                               // The R5900's interrupt vector
    rig.bus.write<u32>(vector, i_type(0x09, 7, 7, 1));          // addiu r7, r7, 1
    rig.bus.write<u32>(vector + 4, jump(0x02, kseg0 + vector)); // j vector
    rig.bus.write<u32>(vector + 8, 0);
    EeState& state = rig.state;
    state.cop0[cop0::status] = cop0::status_ie | cop0::status_eie | cop0::status_im7;
    state.cop0[cop0::count] = 0;
    state.cop0[cop0::compare] = compare;
    state.jump_to(kseg0 + code_base);
}

// Random code from the instructions the JIT compiles itself, with loads and stores, multiplies
// and the rest for the interpreter mixed in, and branches that stay inside the program.
std::vector<u32> random_program(std::mt19937& random, u32 length) {
    const auto pick = [&](u32 count) { return static_cast<u32>(random() % count); };
    const auto destination = [&] { return 1 + pick(27); }; // Never R28, R30 or R31
    const auto source = [&] { return pick(32); };
    const auto offset_to = [&](u32 from) {
        const u32 to = pick(length);
        return static_cast<u32>(static_cast<s32>(to) - static_cast<s32>(from) - 1);
    };

    constexpr std::array r_functs{0x00u, 0x02u, 0x03u, 0x04u, 0x06u, 0x07u, 0x0Au, 0x0Bu, 0x10u,
                                  0x11u, 0x12u, 0x13u, 0x14u, 0x16u, 0x17u, 0x18u, 0x19u, 0x1Au,
                                  0x1Bu, 0x20u, 0x21u, 0x22u, 0x23u, 0x24u, 0x25u, 0x26u, 0x27u,
                                  0x28u, 0x29u, 0x2Au, 0x2Bu, 0x2Cu, 0x2Du, 0x2Eu, 0x2Fu, 0x38u,
                                  0x3Au, 0x3Bu, 0x3Cu, 0x3Eu, 0x3Fu};
    constexpr std::array i_opcodes{0x09u, 0x0Au, 0x0Bu, 0x0Cu, 0x0Du, 0x0Eu, 0x0Fu, 0x19u};
    constexpr std::array branch_opcodes{0x04u, 0x05u, 0x06u, 0x07u, 0x14u, 0x15u, 0x16u, 0x17u};
    constexpr std::array regimm_kinds{0x00u, 0x01u, 0x02u, 0x03u, 0x10u, 0x11u, 0x12u, 0x13u};
    constexpr std::array loads{0x20u, 0x21u, 0x23u, 0x24u, 0x25u, 0x27u, 0x37u};
    constexpr std::array stores{0x28u, 0x29u, 0x2Bu, 0x3Fu};

    std::vector<u32> code;
    for (u32 at = 0; at < length; ++at) {
        const u32 kind = pick(126);
        if (kind < 40) {
            const u32 funct = r_functs[pick(r_functs.size())];
            const bool shifts_by_sa = funct <= 0x03 || funct >= 0x38;
            code.push_back(
                r_type(funct, source(), source(), destination(), shifts_by_sa ? pick(32) : 0));
        } else if (kind < 60) {
            code.push_back(
                i_type(i_opcodes[pick(i_opcodes.size())], source(), destination(), pick(0x10000)));
        } else if (kind < 70) {
            code.push_back(i_type(branch_opcodes[pick(branch_opcodes.size())], source(), source(),
                                  offset_to(at)));
        } else if (kind < 74) {
            code.push_back(
                regimm(regimm_kinds[pick(regimm_kinds.size())], source(), offset_to(at)));
        } else if (kind < 77) {
            code.push_back(jump(pick(2) == 0 ? 0x02 : 0x03, code_base + pick(length) * 4));
        } else if (kind < 79) {
            code.push_back(r_type(0x08, 31, 0, 0)); // jr ra, which a jal set
        } else if (kind < 88) {
            code.push_back(i_type(loads[pick(loads.size())], base_reg, destination(),
                                  pick(data_size / 8) * 8));
        } else if (kind < 93) {
            code.push_back(
                i_type(stores[pick(stores.size())], base_reg, source(), pick(data_size / 8) * 8));
        } else if (kind < 94) {
            code.push_back(i_type(0x08, source(), destination(), pick(0x10000))); // addi
        } else if (kind < 96) {
            // mtc1 or mfc1, which need COP1 usable.
            const u32 move = pick(2) == 0 ? 4 : 0;
            code.push_back((0x11u << 26) | (move << 21) | (destination() << 16) | (pick(32) << 11));
        } else if (kind < 98) {
            // lwc1 or swc1
            code.push_back(
                i_type(pick(2) == 0 ? 0x31 : 0x39, base_reg, pick(32), pick(data_size / 4) * 4));
        } else if (kind < 100) {
            code.push_back(0); // nop
        } else if (kind < 105) {
            // A multimedia instruction, of any kind that decodes.
            for (;;) {
                const u32 raw = (0x1Cu << 26) | (source() << 21) | (source() << 16) |
                                (destination() << 11) | (pick(32) << 6) | pick(64);
                const EeOp op = decode_ee(EeInstruction{raw});
                if (op != EeOp::Reserved && op != EeOp::Unimplemented) {
                    code.push_back(raw);
                    break;
                }
            }
        } else if (kind < 107) {
            // VMOVE, VMR32 or VNOP, with any DEST, of any VU0 registers, VF0 included.
            constexpr std::array moves{0x33Cu, 0x33Du, 0x2FFu};
            code.push_back((0x12u << 26) | (1u << 25) | (pick(16) << 21) | (pick(32) << 16) |
                           (pick(32) << 11) | moves[pick(moves.size())]);
        } else if (kind < 109) {
            // VU0's arithmetic as macro instructions: by function, with FD, or by the whole low
            // eleven bits, for those to ACC, ITOF, FTOI and CLIP.
            constexpr std::array functs{0x00u, 0x01u, 0x02u, 0x03u, 0x08u, 0x0Bu, 0x18u,
                                        0x1Au, 0x1Cu, 0x1Eu, 0x20u, 0x22u, 0x28u, 0x29u,
                                        0x2Au, 0x2Bu, 0x2Cu, 0x2Du, 0x2Fu};
            constexpr std::array codes{0x2BCu, 0x2BDu, 0x2BEu, 0x23Eu, 0x13Cu,
                                       0x13Du, 0x17Cu, 0x17Fu, 0x1FFu, 0x0BCu};
            const u32 fields =
                (0x12u << 26) | (1u << 25) | (pick(16) << 21) | (pick(32) << 16) | (pick(32) << 11);
            code.push_back(pick(3) != 0 ? fields | (pick(32) << 6) | functs[pick(functs.size())]
                                        : fields | codes[pick(codes.size())]);
        } else if (kind >= 120) {
            // LWL, LWR, SWL, SWR, LDL, LDR, SDL or SDR, at any byte.
            constexpr std::array parts{0x22u, 0x26u, 0x2Au, 0x2Eu, 0x1Au, 0x1Bu, 0x2Cu, 0x2Du};
            const u32 opcode = parts[pick(parts.size())];
            const bool is_store = opcode == 0x2A || opcode == 0x2E || opcode >= 0x2C;
            code.push_back(
                i_type(opcode, base_reg, is_store ? source() : destination(), pick(data_size - 8)));
        } else if (kind >= 117) {
            // BC1F, BC1T, BC1FL or BC1TL, which need COP1 usable.
            code.push_back((0x11u << 26) | (8u << 21) | (pick(4) << 16) | (offset_to(at) & 0xFFFF));
        } else if (kind >= 114) {
            // C.EQ, C.LT or C.LE, which set what those branch on.
            constexpr std::array compares{0x32u, 0x34u, 0x36u};
            code.push_back((0x11u << 26) | (0x10u << 21) | (pick(32) << 16) | (pick(32) << 11) |
                           compares[pick(compares.size())]);
        } else if (kind >= 112) {
            // MFC0 of any register, or MTC0 of EPC or ErrorEPC, which are only held: the
            // programs run in the kernel's mode, where the kernel's handlers make most.
            const bool write = pick(2) == 0;
            code.push_back((0x10u << 26) | ((write ? 4u : 0u) << 21) |
                           ((write ? source() : destination()) << 16) |
                           ((write ? (pick(2) == 0 ? 14u : 30u) : pick(32)) << 11));
        } else {
            // QMFC2, CFC2, QMTC2 or CTC2, which need COP2 usable, of any VU0 register, with or
            // without the I bit.
            constexpr std::array formats{1u, 2u, 5u, 6u};
            const u32 format = formats[pick(formats.size())];
            const u32 gpr = format <= 2 ? destination() : source();
            code.push_back((0x12u << 26) | (format << 21) | (gpr << 16) | (pick(32) << 11) |
                           pick(2));
        }
    }

    // Anything that runs off the end starts again.
    code.push_back(jump(0x02, code_base));
    code.push_back(0);
    return code;
}

void seed_registers(std::mt19937& random, EeState& state) {
    for (u32 reg = 1; reg < 32; ++reg) {
        state.gpr[reg].dwords[0] = (u64{random()} << 32) | random();
        // Small values make branches on comparisons go both ways.
        if (random() % 2 == 0) {
            state.gpr[reg].dwords[0] = static_cast<u64>(static_cast<s64>(random() % 16) - 8);
        }
    }
    state.gpr[base_reg].dwords[0] = data_base;
    state.gpr[code_reg].dwords[0] = code_base;
    state.gpr[31].dwords[0] = code_base;
    if (random() % 2 == 0) {
        state.cop0[cop0::status] |= cop0::status_cu1;
    }
    if (random() % 4 != 0) {
        state.cop0[cop0::status] |= cop0::status_cu2;
    }
    for (u32& reg : state.fpr) {
        reg = static_cast<u32>(random());
    }
}

} // namespace

TEST_CASE("the JIT matches the interpreter on random programs") {
    compile_path = GENERATE(Path::compiled, Path::evaluated);
    INFO((compile_path == Path::compiled ? "compiled" : "IR evaluated"));
    // With exact floats, VU0's macro arithmetic calls what the interpreter calls; with fast ones,
    // the JIT compiles its own, which must give the same bits, in the host mode the EE sets.
    const bool exact = GENERATE(true, false);
    use_exact_vu_floats(exact);
    INFO((exact ? "exact" : "fast") << " floats");
    for (u32 seed = 1; seed <= 200; ++seed) {
        INFO("seed " << seed);
        std::mt19937 random{seed};
        const std::vector<u32> program = random_program(random, 64 + seed % 192);

        VectorUnits interpreted_units;
        VectorUnits compiled_units;
        Rig interpreted{false, &interpreted_units};
        Rig compiled{true, &compiled_units};
        interpreted.load(program);
        compiled.load(program);
        seed_registers(random, interpreted.state);
        compiled.state = interpreted.state;
        // VU0's registers differ lane from lane, so that a move that takes the wrong lanes shows.
        for (u32 reg = 1; reg < 32; ++reg) {
            VuVector value{};
            for (u32& lane : value) {
                lane = static_cast<u32>(random());
            }
            interpreted_units.vu0().write_float(reg, value);
            compiled_units.vu0().write_float(reg, value);
        }

        // Slices of every size, so that budgets end inside blocks.
        std::vector<u64> slices;
        for (int i = 0; i < 100; ++i) {
            slices.push_back(1 + random() % (i % 3 == 0 ? 7 : 300));
        }

        std::optional<host_float::Ps2Rounding> rounding;
        if (!exact) {
            rounding.emplace();
        }
        const u64 interpreted_cycles = interpreted.run(slices);
        const u64 compiled_cycles = compiled.run(slices);
        rounding.reset();
        CHECK(interpreted_cycles == compiled_cycles);
        check_same(interpreted, compiled);
        const VuRegisters& a = interpreted_units.vu0().registers();
        const VuRegisters& b = compiled_units.vu0().registers();
        CHECK(a.vf == b.vf);
        CHECK(a.vi == b.vi);
        CHECK((a.status == b.status && a.clipping == b.clipping && a.r == b.r && a.i == b.i &&
               a.q == b.q));
        CHECK(a.mac == b.mac);
        CHECK(a.acc == b.acc);
    }
    use_exact_vu_floats(true);
}

TEST_CASE("the JIT notices code changing under it") {
    compile_path = GENERATE(Path::compiled, Path::evaluated);
    INFO((compile_path == Path::compiled ? "compiled" : "IR evaluated"));
    constexpr u32 add_five = i_type(0x09, 3, 3, 5); // addiu r3, r3, 5

    const std::vector<u32> program = {
        i_type(0x0F, 0, 1, add_five >> 16),    // lui r1, upper
        i_type(0x0D, 1, 1, add_five & 0xFFFF), // ori r1, r1, lower
        i_type(0x2B, code_reg, 1, 16),         // sw r1, 16(r30): replaces the addiu below
        i_type(0x09, 4, 4, 1),                 // addiu r4, r4, 1
        i_type(0x09, 3, 3, 1),                 // addiu r3, r3, 1
        jump(0x02, code_base),
        0,
    };

    Rig interpreted{false};
    Rig compiled{true};
    for (Rig* rig : {&interpreted, &compiled}) {
        rig->load(program);
        rig->state.gpr[code_reg].dwords[0] = code_base;
    }

    SECTION("from a store inside the block") {
        interpreted.run({500});
        compiled.run({500});
        check_same(interpreted, compiled);
        CHECK(compiled.state.gpr[3].dwords[0] > 100);
    }

    SECTION("from a write that isn't the EE's, such as DMA") {
        const std::vector<u32> plain = {i_type(0x09, 3, 3, 1), jump(0x02, code_base), 0};
        interpreted.load(plain);
        compiled.load(plain);
        interpreted.run({300});
        compiled.run({300});

        interpreted.bus.write<u32>(code_base, add_five);
        compiled.bus.write<u32>(code_base, add_five);
        interpreted.run({300});
        compiled.run({300});
        check_same(interpreted, compiled);
    }
}

TEST_CASE("the JIT keeps the timer interrupt on the same instruction") {
    compile_path = GENERATE(Path::compiled, Path::evaluated);
    INFO((compile_path == Path::compiled ? "compiled" : "IR evaluated"));
    // Count reaches Compare partway through a long block, with interrupts enabled.
    std::vector<u32> program;
    for (u32 i = 0; i < 40; ++i) {
        program.push_back(i_type(0x09, 3, 3, 1)); // addiu r3, r3, 1
    }
    program.push_back(jump(0x02, code_base));
    program.push_back(0);

    Rig interpreted{false};
    Rig compiled{true};
    for (Rig* rig : {&interpreted, &compiled}) {
        rig->load(program);
        start_with_timer(*rig, 117);
    }

    interpreted.run({50, 50, 50});
    compiled.run({50, 50, 50});
    check_same(interpreted, compiled);
    CHECK(compiled.state.gpr[7].dwords[0] > 0); // The interrupt was taken
}

TEST_CASE("a compiled macro instruction waits for VU0's microprogram, as the interpreter does") {
    compile_path = GENERATE(Path::compiled, Path::evaluated);
    INFO((compile_path == Path::compiled ? "compiled" : "IR evaluated"));
    // VADD.xyzw vf3, vf1, vf2, while a microprogram started earlier is still to write vf1: the
    // instruction must wait for it to end and add what it wrote. Gran Turismo 4's road went
    // missing when the JIT added the old value instead.
    constexpr u32 vadd =
        (0x12u << 26) | (1u << 25) | (0xFu << 21) | (2u << 16) | (1u << 11) | (3u << 6) | 0x28;
    constexpr u32 one = 0x3F800000;
    constexpr u32 two = 0x40000000;
    constexpr u32 three = 0x40400000;
    const std::vector<u32> program = {vadd, jump(0x02, code_base + 4), 0};

    for (const bool jit : {false, true}) {
        INFO((jit ? "compiled" : "interpreted"));
        VectorUnits units;
        bool running = true;
        units.busy = [&](u32 unit) { return unit == 0 && running; };
        units.finish_vu0 = [&] {
            units.vu0().write_float(1,
                                    VuVector{two, two, two, two}); // What the microprogram writes
            running = false;
        };
        units.vu0().write_float(1, VuVector{one, one, one, one});
        units.vu0().write_float(2, VuVector{one, one, one, one});

        Rig rig{jit, &units};
        rig.load(program);
        rig.state.cop0[cop0::status] |= cop0::status_cu2;
        rig.run({200});

        CHECK_FALSE(running);
        CHECK(units.vu0().registers().vf[3] == VuVector{three, three, three, three});
    }
}

TEST_CASE("blocks linked straight on keep the timer interrupt on the same instruction") {
    // The JIT made below counts what its links run, to show they did.
    setenv("PS2EMU_JIT_COUNTS", "1", 1);
    compile_path = GENERATE(Path::compiled, Path::evaluated);
    INFO((compile_path == Path::compiled ? "compiled" : "IR evaluated"));
    // Short blocks that jump to each other, so exits go straight on, with Count reaching
    // Compare at every point along them, in a block and between two, after a few passes have
    // linked them.
    const std::vector<u32> program = {
        i_type(0x09, 3, 3, 1),      // addiu r3, r3, 1
        jump(0x02, code_base + 12), // j second
        i_type(0x09, 6, 6, 1),      // addiu r6, r6, 1
        i_type(0x09, 4, 4, 1),      // second: addiu r4, r4, 1
        i_type(0x09, 4, 4, 1),      // addiu r4, r4, 1
        jump(0x02, code_base + 28), // j third
        0,                          // nop
        i_type(0x09, 5, 5, 1),      // third: addiu r5, r5, 1
        jump(0x02, code_base),      // j start
        0,                          // nop
    };

    for (u32 compare = 1; compare <= 180; ++compare) {
        INFO("Compare " << compare);
        Rig interpreted{false};
        Rig compiled{true};
        for (Rig* rig : {&interpreted, &compiled}) {
            rig->load(program);
            start_with_timer(*rig, compare);
        }
        CHECK(interpreted.run({200, 37, 500}) == compiled.run({200, 37, 500}));
        check_same(interpreted, compiled);
        CHECK(compiled.state.gpr[7].dwords[0] > 0); // The interrupt was taken

        if (compare < 100 || compile_path == Path::evaluated) {
            continue; // Too soon for links to have formed, or evaluated IR, which never links
        }
        u64 linked = 0;
        for (const auto& [name, count] : compiled.engine->counts()) {
            if (name == "of them linked straight on") {
                linked = count;
            }
        }
        CHECK(linked > 0);
    }
}

TEST_CASE("a compiled block is charged its costs, with independent instructions paired") {
    compile_path = GENERATE(Path::compiled, Path::evaluated);
    INFO((compile_path == Path::compiled ? "compiled" : "IR evaluated"));
    // Eight additions to eight registers, which pair, or to one, which can't; then a jump back.
    const auto program = [](bool independent) {
        std::vector<u32> code;
        for (u32 i = 0; i < 8; ++i) {
            const u32 reg = independent ? 3 + i : 3;
            code.push_back(i_type(0x09, reg, reg, 1)); // addiu reg, reg, 1
        }
        code.push_back(jump(0x02, code_base));
        code.push_back(0);
        return code;
    };
    const auto passes = [&](bool independent, bool unit_costs) {
        Rig rig{true, nullptr, unit_costs};
        rig.load(program(independent));
        rig.run({1000, 1000, 1000});
        return rig.state.gpr[3].dwords[0] / (independent ? 1 : 8);
    };

    // One cycle an instruction: ten a pass.
    CHECK(passes(true, true) == 300);
    CHECK(passes(false, true) == 300);
    // By the costs: the independent additions issue two a cycle, and the jump with its slot, in
    // five cycles a pass; the dependent ones one a cycle, in nine.
    CHECK(passes(true, false) == 600);
    CHECK(passes(false, false) == 3000 / 9);
}

TEST_CASE("a compiled branch pairs with its delay slot, wherever it falls") {
    compile_path = GENERATE(Path::compiled, Path::evaluated);
    INFO((compile_path == Path::compiled ? "compiled" : "IR evaluated"));
    // Eight branches never taken, to the word after their slots, then a jump back; with a NOP
    // first, every branch is at an odd word and its slot in the next doubleword.
    for (const bool odd : {false, true}) {
        INFO((odd ? "odd" : "even"));
        std::vector<u32> code;
        if (odd) {
            code.push_back(0);
        }
        for (u32 i = 0; i < 8; ++i) {
            code.push_back(i_type(0x05, 0, 0, 1)); // bne r0, r0, +1
            code.push_back(i_type(0x09, 3, 3, 1)); // addiu r3, r3, 1
        }
        code.push_back(jump(0x02, code_base));
        code.push_back(0);
        Rig rig{true, nullptr, false};
        rig.load(code);
        rig.run({3600});
        // A cycle for each branch with its slot, and for the
        // jump with its slot. With the NOP, the first branch pairs with it instead, and its slot
        // takes a cycle of its own; and the jump, now at an odd word too, loses a fetch cycle.
        const u64 passes = rig.state.gpr[3].dwords[0] / 8;
        const u64 expected = 3600 / (odd ? 11 : 9);
        CHECK(passes + 1 >= expected); // The last pass may be partway
        CHECK(passes <= expected);
    }
}

TEST_CASE("compiled blocks run the same however a run's target cuts them, given room to pass it") {
    compile_path = GENERATE(Path::compiled, Path::evaluated);
    INFO((compile_path == Path::compiled ? "compiled" : "IR evaluated"));
    // With threads, where a run's target falls depends on the host. Blocks cost what their
    // instructions do together, so one cut short would cost differently; given room to pass the
    // target, the JIT finishes the block instead, and stops where one long run would.
    for (u32 seed = 1; seed <= 100; ++seed) {
        INFO("seed " << seed);
        std::mt19937 random{seed};
        const std::vector<u32> program = random_program(random, 64 + seed % 192);

        VectorUnits whole_units;
        VectorUnits cut_units;
        Rig whole{true, &whole_units, false};
        Rig cut{true, &cut_units, false};
        whole.load(program);
        cut.load(program);
        seed_registers(random, whole.state);
        cut.state = whole.state;

        // Runs to `target` as the scheduler does, from wherever the last run ended.
        constexpr u64 room = 256;
        const auto run_to = [](Rig& rig, u64 target) {
            while (rig.state.cycles < target) {
                rig.engine->set_may_pass(room);
                rig.engine->run(rig.state, target - rig.state.cycles);
            }
        };
        constexpr u64 end = 20'000;
        run_to(whole, end);
        for (u64 target = 0; target < end;) {
            target = std::min(end, target + 1 + random() % 400);
            run_to(cut, target);
        }
        CHECK(whole.state.cycles == cut.state.cycles);
        check_same(whole, cut);
    }
}

TEST_CASE("compiled COP0 moves go to the interpreter where COP0 isn't usable") {
    compile_path = GENERATE(Path::compiled, Path::evaluated);
    // The kernel's mode; user mode with CU0; user mode without, where MFC0 raises Coprocessor
    // Unusable and the handler, at the general vector, spins.
    const int mode = GENERATE(0, 1, 2);
    INFO("mode " << mode);
    constexpr auto mfc0 = [](u32 rt, u32 rd) { return (0x10u << 26) | (rt << 16) | (rd << 11); };
    constexpr auto mtc0 = [](u32 rt, u32 rd) {
        return (0x10u << 26) | (4u << 21) | (rt << 16) | (rd << 11);
    };
    const std::vector<u32> program{
        mfc0(1, cop0::status), mfc0(2, cop0::cause),     mtc0(4, cop0::epc),
        mfc0(3, cop0::epc),    mtc0(5, cop0::error_epc), mfc0(6, cop0::error_epc),
        i_type(0x09, 7, 7, 1), jump(0x02, code_base),    0};
    Rig interpreted{false};
    Rig compiled{true};
    for (Rig* rig : {&interpreted, &compiled}) {
        rig->load(program);
        rig->bus.write<u32>(0x180, jump(0x02, 0x80000180)); // The general vector: spins
        rig->bus.write<u32>(0x184, 0);
        EeState& state = rig->state;
        state.gpr[4].dwords[0] = 0x00123450;
        state.gpr[5].dwords[0] = 0x80001230;
        if (mode != 0) {
            constexpr u32 global_valid_dirty = 7;
            state.cop0[cop0::entry_hi] = code_base;
            state.cop0[cop0::entry_lo0] = ((code_base >> 12) << 6) | global_valid_dirty;
            state.cop0[cop0::entry_lo1] = global_valid_dirty;
            write_ee_tlb(state, 0);
            state.cop0[cop0::status] = 0x10 | (mode == 1 ? cop0::status_cu0 : 0); // KSU user
        }
    }
    const u64 interpreted_cycles = interpreted.run({5, 40, 3, 100});
    const u64 compiled_cycles = compiled.run({5, 40, 3, 100});
    CHECK(interpreted_cycles == compiled_cycles);
    check_same(interpreted, compiled);
    if (mode == 2) {
        CHECK(((compiled.state.cop0[cop0::cause] >> 2) & 31) == 11); // Coprocessor Unusable
    } else {
        CHECK(compiled.state.gpr[3].dwords[0] == 0x00123450);
        CHECK(compiled.state.gpr[6].dwords[0] == 0xFFFFFFFF80001230);
    }
}
