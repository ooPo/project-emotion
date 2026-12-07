#include "bus/bus.h"
#include "ee/ee_exceptions.h"
#include "ee/ee_interpreter.h"
#include "ee/ee_mmu.h"

#include <catch2/catch_test_macros.hpp>
#include <initializer_list>

namespace {

constexpr u32 code_base = 0x00100000;
constexpr u32 data_base = 0x00200000;

constexpr u32 syscall_op = 0x0000000C; // SYSCALL; the plain name is POSIX's too
constexpr u32 eret = 0x42000018;
constexpr u32 ei = 0x42000038;
constexpr u32 di = 0x42000039;
constexpr u32 nop = 0;

constexpr u32 reserved_instruction = 0xEC000000;

constexpr u32 bootstrap_common = 0xBFC00380;
constexpr u32 bootstrap_interrupt = 0xBFC00400;

constexpr u32 interrupt_enabled = cop0::status_ie | cop0::status_eie;

// Without ERL, kuseg needs the TLB, so these tests run the same RAM through kseg1.
constexpr u32 unmapped_code = 0xA0000000 | code_base;

constexpr u32 i_type(u32 opcode, u32 rs, u32 rt, u32 immediate) {
    return (opcode << 26) | (rs << 21) | (rt << 16) | (immediate & 0xFFFF);
}

constexpr u32 r_type(u32 funct, u32 rs, u32 rt, u32 rd) {
    return (rs << 21) | (rt << 16) | (rd << 11) | funct;
}

constexpr u32 addiu(u32 rt, u32 rs, u32 value) {
    return i_type(0x09, rs, rt, value);
}

constexpr u32 mfc0(u32 rt, u32 rd, u32 low = 0) {
    return (0x10u << 26) | (rt << 16) | (rd << 11) | low;
}

constexpr u32 mtc0(u32 rt, u32 rd, u32 low = 0) {
    return (0x10u << 26) | (4u << 21) | (rt << 16) | (rd << 11) | low;
}

constexpr u32 exc_code(const EeState& state) {
    return (state.cop0[cop0::cause] >> 2) & 31;
}

class Cpu {
public:
    Cpu() {
        // RAM is written to and executed at the kuseg address, which ERL leaves unmapped.
        bus.map_memory(0, ram, Bus::Access::ReadWrite);
        state.jump_to(code_base);
    }

    // Maps the code page through the TLB, which user mode needs.
    void map_code() {
        constexpr u32 global_valid_dirty = 7;
        constexpr u32 cached = 3u << 3; // A field of 0 is kept as uncached, as a console keeps it
        cop(cop0::entry_hi) = code_base;
        cop(cop0::entry_lo0) = ((code_base >> 12) << 6) | cached | global_valid_dirty;
        cop(cop0::entry_lo1) = cached | global_valid_dirty;
        write_ee_tlb(state, 0);
    }

    void place(u32 address, std::initializer_list<u32> code) {
        for (const u32 word : code) {
            bus.write<u32>(address, word);
            address += 4;
        }
    }

    void run(std::initializer_list<u32> code, u64 steps = 0) {
        place(code_base, code);
        interpreter.run(state, steps != 0 ? steps : code.size());
    }

    u64 reg(u32 index) const { return state.gpr[index].dwords[0]; }
    void set(u32 index, u64 value) { state.gpr[index].dwords[0] = value; }
    u32& cop(u32 index) { return state.cop0[index]; }

    Memory ram{4 * 1024 * 1024};
    Bus bus;
    EeState state;
    EeInterpreter interpreter{bus};
};

} // namespace

TEST_CASE("syscall enters the common vector") {
    Cpu cpu;

    cpu.run({syscall_op});

    CHECK(cpu.state.pc == bootstrap_common);
    CHECK(cpu.state.next_pc == bootstrap_common + 4);
    CHECK(exc_code(cpu.state) == 8);
    CHECK(cpu.cop(cop0::epc) == code_base);
    CHECK((cpu.cop(cop0::cause) & cop0::cause_bd) == 0);
    CHECK((cpu.cop(cop0::status) & cop0::status_exl) != 0);
}

TEST_CASE("BEV selects the vector base") {
    Cpu cpu;
    cpu.cop(cop0::status) &= ~cop0::status_bev;

    cpu.run({syscall_op});

    CHECK(cpu.state.pc == 0x80000180);
}

TEST_CASE("an exception in a taken branch's delay slot restarts at the branch") {
    Cpu cpu;

    cpu.run({i_type(0x04, 0, 0, 4), syscall_op});

    CHECK(cpu.cop(cop0::epc) == code_base);
    CHECK((cpu.cop(cop0::cause) & cop0::cause_bd) != 0);
}

TEST_CASE("Cause keeps its top bits from reset through an exception") {
    Cpu cpu;

    cpu.run({syscall_op});

    // A PS2's Cause reads 0x7000xxxx at any exception until a coprocessor is unusable.
    CHECK((cpu.cop(cop0::cause) & 0xF0000000u) == 0x70000000u);
}

TEST_CASE("an untaken branch still has a delay slot") {
    Cpu cpu;

    cpu.run({i_type(0x05, 0, 0, 4), syscall_op});

    CHECK(cpu.cop(cop0::epc) == code_base);
    CHECK((cpu.cop(cop0::cause) & cop0::cause_bd) != 0);
}

TEST_CASE("a branch to the next instruction still has a delay slot") {
    Cpu cpu;

    cpu.run({i_type(0x04, 0, 0, 0), syscall_op});

    CHECK(cpu.cop(cop0::epc) == code_base);
    CHECK((cpu.cop(cop0::cause) & cop0::cause_bd) != 0);
}

TEST_CASE("a jump's delay slot is detected too") {
    Cpu cpu;
    cpu.set(3, code_base + 0x100);

    cpu.run({r_type(0x08, 3, 0, 0), syscall_op});

    CHECK(cpu.cop(cop0::epc) == code_base);
    CHECK((cpu.cop(cop0::cause) & cop0::cause_bd) != 0);
}

TEST_CASE("the instruction after a delay slot isn't in one") {
    Cpu cpu;

    cpu.run({i_type(0x05, 0, 0, 4), nop, syscall_op});

    CHECK(cpu.cop(cop0::epc) == code_base + 8);
    CHECK((cpu.cop(cop0::cause) & cop0::cause_bd) == 0);
}

TEST_CASE("BD clears on a later exception") {
    Cpu cpu;
    cpu.cop(cop0::cause) = cop0::cause_bd;

    cpu.run({syscall_op});

    CHECK((cpu.cop(cop0::cause) & cop0::cause_bd) == 0);
}

TEST_CASE("an exception inside a handler keeps EPC and BD") {
    Cpu cpu;
    cpu.cop(cop0::status) |= cop0::status_exl;
    cpu.cop(cop0::epc) = 0x1234;

    cpu.run({syscall_op});

    CHECK(cpu.cop(cop0::epc) == 0x1234);
    CHECK(cpu.state.pc == bootstrap_common);
    CHECK(exc_code(cpu.state) == 8);
}

TEST_CASE("eret returns through EPC and clears EXL") {
    Cpu cpu;
    cpu.cop(cop0::status) = cop0::status_exl;
    cpu.cop(cop0::epc) = unmapped_code + 0x40;
    cpu.state.jump_to(unmapped_code);

    cpu.run({eret, addiu(3, 0, 1)}, 1);

    CHECK(cpu.state.pc == unmapped_code + 0x40);
    CHECK((cpu.cop(cop0::status) & cop0::status_exl) == 0);

    cpu.interpreter.run(cpu.state, 1);
    CHECK(cpu.reg(3) == 0); // ERET has no delay slot
}

TEST_CASE("eret prefers ErrorEPC while ERL is set") {
    Cpu cpu;
    cpu.cop(cop0::status) = cop0::status_erl | cop0::status_exl;
    cpu.cop(cop0::epc) = 0x1000;
    cpu.cop(cop0::error_epc) = code_base + 0x80;

    cpu.run({eret});

    CHECK(cpu.state.pc == code_base + 0x80);
    CHECK((cpu.cop(cop0::status) & cop0::status_erl) == 0);
    CHECK((cpu.cop(cop0::status) & cop0::status_exl) != 0);
}

TEST_CASE("misaligned accesses raise address errors") {
    Cpu cpu;
    cpu.set(2, data_base);

    SECTION("loads") {
        cpu.run({i_type(0x23, 2, 3, 1)});
        CHECK(exc_code(cpu.state) == 4);
        CHECK(cpu.cop(cop0::bad_vaddr) == data_base + 1);
        CHECK(cpu.cop(cop0::epc) == code_base);
    }
    SECTION("stores") {
        cpu.run({i_type(0x2B, 2, 3, 2)});
        CHECK(exc_code(cpu.state) == 5);
        CHECK(cpu.cop(cop0::bad_vaddr) == data_base + 2);
    }
    SECTION("fetches") {
        cpu.set(3, code_base + 2);
        cpu.run({r_type(0x08, 3, 0, 0), nop}, 3);
        CHECK(exc_code(cpu.state) == 4);
        CHECK(cpu.cop(cop0::bad_vaddr) == code_base + 2);
        CHECK(cpu.cop(cop0::epc) == code_base + 2);
    }
}

TEST_CASE("a load that faults doesn't change its destination") {
    Cpu cpu;
    cpu.set(2, data_base);
    cpu.set(3, 77);

    cpu.run({i_type(0x23, 2, 3, 1)});

    CHECK(cpu.reg(3) == 77);
}

TEST_CASE("signed overflow raises an exception and leaves rd alone") {
    Cpu cpu;
    cpu.set(3, 0x7FFFFFFF);
    cpu.set(4, 99);

    SECTION("add") {
        cpu.run({r_type(0x20, 3, 3, 4)});
        CHECK(exc_code(cpu.state) == 12);
        CHECK(cpu.reg(4) == 99);
    }
    SECTION("sub") {
        cpu.set(5, 0xFFFFFFFFFFFFFFFF);
        cpu.run({r_type(0x22, 3, 5, 4)});
        CHECK(exc_code(cpu.state) == 12);
        CHECK(cpu.reg(4) == 99);
    }
    SECTION("addi") {
        cpu.run({i_type(0x08, 3, 4, 1)});
        CHECK(exc_code(cpu.state) == 12);
        CHECK(cpu.reg(4) == 99);
    }
    SECTION("daddi") {
        cpu.set(3, 0x7FFFFFFFFFFFFFFF);
        cpu.run({i_type(0x18, 3, 4, 1)});
        CHECK(exc_code(cpu.state) == 12);
        CHECK(cpu.reg(4) == 99);
    }
}

TEST_CASE("other instruction exceptions use their own codes") {
    Cpu cpu;

    SECTION("break") {
        cpu.run({0x0000000D});
        CHECK(exc_code(cpu.state) == 9);
    }
    SECTION("reserved instructions") {
        cpu.run({reserved_instruction});
        CHECK(exc_code(cpu.state) == 10);
    }
    SECTION("traps") {
        cpu.run({r_type(0x34, 0, 0, 0)});
        CHECK(exc_code(cpu.state) == 13);
    }
}

TEST_CASE("a trap that isn't taken continues") {
    Cpu cpu;
    cpu.set(3, 1);

    cpu.run({r_type(0x34, 3, 0, 0)});

    CHECK(cpu.state.pc == code_base + 4);
}

TEST_CASE("COP0 needs kernel mode or CU0") {
    Cpu cpu;
    cpu.map_code();
    cpu.cop(cop0::status) = 2u << 3; // User mode

    SECTION("otherwise it's unusable") {
        cpu.set(3, 1);
        cpu.run({mfc0(3, cop0::status)});
        CHECK(exc_code(cpu.state) == 11);
        CHECK(((cpu.cop(cop0::cause) >> 28) & 3) == 0);
        CHECK(cpu.reg(3) == 1);
    }
    SECTION("CU0 grants it") {
        cpu.cop(cop0::status) |= 1u << 28;
        cpu.run({mfc0(3, cop0::prid)});
        CHECK(cpu.reg(3) == cpu.cop(cop0::prid));
    }
}

TEST_CASE("mtc0 respects read-only fields") {
    Cpu cpu;
    cpu.set(3, 0xFFFFFFFF);

    SECTION("Status keeps its zero bits") {
        cpu.run({mtc0(3, cop0::status)});
        CHECK(cpu.cop(cop0::status) == 0xF0C79C1F);
    }
    SECTION("Cause is read-only") {
        cpu.run({mtc0(3, cop0::cause)});
        CHECK(cpu.cop(cop0::cause) == cop0::cause_at_reset);
    }
    SECTION("PRId is read-only") {
        const u32 prid = cpu.cop(cop0::prid);
        cpu.run({mtc0(3, cop0::prid)});
        CHECK(cpu.cop(cop0::prid) == prid);
    }
    SECTION("BadVAddr is read-only") {
        cpu.run({mtc0(3, cop0::bad_vaddr)});
        CHECK(cpu.cop(cop0::bad_vaddr) == 0);
    }
}

TEST_CASE("mfc0 sign-extends") {
    Cpu cpu;
    cpu.cop(cop0::epc) = 0x80001000;

    cpu.run({mfc0(3, cop0::epc)});

    CHECK(cpu.reg(3) == 0xFFFFFFFF80001000);
}

TEST_CASE("debug and performance registers are selected by low bits") {
    Cpu cpu;
    cpu.set(3, 0x11);
    cpu.set(4, 0x22);
    cpu.set(5, 0x33);

    cpu.run({
        mtc0(3, cop0::debug, 2), // MTIAB
        mtc0(4, cop0::perf, 1),  // MTPC 0
        mtc0(5, cop0::perf, 3),  // MTPC 1
        mfc0(6, cop0::debug, 2), mfc0(7, cop0::perf, 1), mfc0(8, cop0::perf, 3),
        mfc0(9, cop0::perf, 0), // MFPS 0 is separate
    });

    CHECK(cpu.reg(6) == 0x11);
    CHECK(cpu.reg(7) == 0x22);
    CHECK(cpu.reg(8) == 0x33);
    CHECK(cpu.reg(9) == 0);
}

TEST_CASE("Count advances every cycle") {
    Cpu cpu;

    cpu.run({nop, nop, nop, mfc0(3, cop0::count)});

    CHECK(cpu.reg(3) == 4);
}

TEST_CASE("Count reaching Compare signals the timer interrupt") {
    Cpu cpu;
    cpu.cop(cop0::compare) = 3;

    cpu.run({nop, nop});
    CHECK((cpu.cop(cop0::cause) & cop0::cause_ip7) == 0);

    cpu.interpreter.run(cpu.state, 1);
    CHECK((cpu.cop(cop0::cause) & cop0::cause_ip7) != 0);
}

TEST_CASE("writing Compare acknowledges the timer") {
    Cpu cpu;
    cpu.cop(cop0::cause) = cop0::cause_ip7;

    cpu.run({mtc0(0, cop0::compare)});

    CHECK((cpu.cop(cop0::cause) & cop0::cause_ip7) == 0);
}

TEST_CASE("a pending, enabled interrupt is taken before the next instruction") {
    Cpu cpu;
    cpu.cop(cop0::status) = interrupt_enabled | cop0::status_bev | cop0::status_im7;
    cpu.cop(cop0::cause) = cop0::cause_ip7;
    cpu.state.jump_to(unmapped_code);

    cpu.run({addiu(3, 0, 1)});

    CHECK(cpu.reg(3) == 0);
    CHECK(cpu.state.pc == bootstrap_interrupt);
    CHECK(exc_code(cpu.state) == 0);
    CHECK(cpu.cop(cop0::epc) == unmapped_code);
}

TEST_CASE("each mask holds back an interrupt") {
    constexpr u32 ready = interrupt_enabled | cop0::status_im7;
    EeState state;
    state.cop0[cop0::cause] = cop0::cause_ip7;

    state.cop0[cop0::status] = ready;
    CHECK(ee_interrupt_pending(state));

    state.cop0[cop0::status] = ready & ~cop0::status_ie;
    CHECK_FALSE(ee_interrupt_pending(state));

    state.cop0[cop0::status] = ready & ~cop0::status_eie;
    CHECK_FALSE(ee_interrupt_pending(state));

    state.cop0[cop0::status] = ready & ~cop0::status_im7;
    CHECK_FALSE(ee_interrupt_pending(state));

    state.cop0[cop0::status] = ready | cop0::status_exl;
    CHECK_FALSE(ee_interrupt_pending(state));

    state.cop0[cop0::status] = ready | cop0::status_erl;
    CHECK_FALSE(ee_interrupt_pending(state));
}

TEST_CASE("an interrupt in a delay slot restarts at the branch") {
    EeState state;
    state.cop0[cop0::status] = cop0::status_bev;

    take_ee_exception(state, EeException::Interrupt, 0x1004, true);

    CHECK(state.cop0[cop0::epc] == 0x1000);
    CHECK((state.cop0[cop0::cause] & cop0::cause_bd) != 0);
    CHECK(state.pc == bootstrap_interrupt);
}

TEST_CASE("ei and di change EIE") {
    Cpu cpu;

    cpu.run({ei});
    CHECK((cpu.cop(cop0::status) & cop0::status_eie) != 0);

    cpu.state.jump_to(code_base);
    cpu.run({di});
    CHECK((cpu.cop(cop0::status) & cop0::status_eie) == 0);
}

TEST_CASE("ei and di are no-ops in user mode without EDI") {
    Cpu cpu;
    cpu.map_code();
    cpu.cop(cop0::status) = 2u << 3;

    SECTION("without EDI") {
        cpu.run({ei});
        CHECK((cpu.cop(cop0::status) & cop0::status_eie) == 0);
    }
    SECTION("with EDI") {
        cpu.cop(cop0::status) |= cop0::status_edi;
        cpu.run({ei});
        CHECK((cpu.cop(cop0::status) & cop0::status_eie) != 0);
    }
}

TEST_CASE("bc0 branches on the coprocessor condition") {
    Cpu cpu;

    SECTION("bc0f, condition clear") {
        cpu.run({(0x10u << 26) | (8u << 21) | 3, nop});
        CHECK(cpu.state.pc == code_base + 0x10);
    }
    SECTION("bc0t, condition set") {
        cpu.state.cp0_condition = true;
        cpu.run({(0x10u << 26) | (8u << 21) | (1u << 16) | 3, nop});
        CHECK(cpu.state.pc == code_base + 0x10);
    }
    SECTION("bc0tl skips its delay slot when not taken") {
        cpu.run({(0x10u << 26) | (8u << 21) | (3u << 16) | 3, addiu(3, 0, 1)}, 1);
        CHECK(cpu.state.pc == code_base + 8);
    }
}

TEST_CASE("advancing many cycles at once matches ticking each one") {
    for (u32 wired = 0; wired < 50; wired += 7) {
        for (u32 random = 0; random < 48; random += 5) {
            for (u32 ahead : {0u, 1u, 2u, 30u, 31u, 100u}) {
                for (u32 cycles : {0u, 1u, 2u, 31u, 47u, 48u, 49u, 200u}) {
                    EeState ticked;
                    ticked.cop0[cop0::wired] = wired;
                    ticked.cop0[cop0::random] = random;
                    ticked.cop0[cop0::count] = 0xFFFFFFF0;
                    ticked.cop0[cop0::compare] = 0xFFFFFFF0 + ahead;
                    EeState advanced = ticked;

                    for (u32 i = 0; i < cycles; ++i) {
                        tick_ee_cycle(ticked);
                    }
                    advance_ee_cycles(advanced, cycles);

                    INFO("wired " << wired << " random " << random << " ahead " << ahead
                                  << " cycles " << cycles);
                    CHECK(advanced.cop0[cop0::random] == ticked.cop0[cop0::random]);
                    CHECK(advanced.cop0[cop0::count] == ticked.cop0[cop0::count]);
                    CHECK(advanced.cop0[cop0::cause] == ticked.cop0[cop0::cause]);
                }
            }
        }
    }
}

// The breakpoint registers, as tests/hardware/breakpoint_probe.c found them on a PS2. These run
// in kernel mode, through kseg1, with the kernel's enable bits.
namespace {

constexpr u32 unmapped_data = 0xA0000000 | data_base;
constexpr u32 debug_vector = 0x80000100;
constexpr u32 lw(u32 rt, u32 rs, u32 offset) {
    return i_type(0x23, rs, rt, offset);
}
constexpr u32 sw(u32 rt, u32 rs, u32 offset) {
    return i_type(0x2B, rs, rt, offset);
}

void enter_kernel(Cpu& cpu) {
    cpu.cop(cop0::status) = 0;
    cpu.state.jump_to(unmapped_code);
    cpu.set(4, unmapped_data);
    cpu.bus.write<u32>(data_base, 0x11223344);
}

} // namespace

TEST_CASE("an instruction breakpoint stops the instruction before it runs") {
    Cpu cpu;
    enter_kernel(cpu);
    cpu.state.debug[cop0::bpc::control] = cop0::bpc::iae | cop0::bpc::ike;
    cpu.state.debug[cop0::bpc::iab] = unmapped_code + 4 + 2; // The low two bits don't count
    cpu.state.debug[cop0::bpc::iabm] = 0xFFFFFFFF;

    cpu.run({addiu(10, 10, 1), addiu(10, 10, 1), addiu(10, 10, 1)}, 2);

    CHECK(cpu.state.pc == debug_vector);
    CHECK(cpu.reg(10) == 1);
    CHECK(cpu.cop(cop0::error_epc) == unmapped_code + 4);
    CHECK((cpu.cop(cop0::status) & cop0::status_erl) != 0);
    CHECK((cpu.cop(cop0::status) & cop0::status_exl) == 0);
    CHECK((cpu.cop(cop0::cause) & cop0::cause_exc2_mask) == cop0::cause_exc2_debug);
    CHECK((cpu.cop(cop0::cause) & cop0::cause_bd2) == 0); // Reset's BD2 is cleared
    CHECK((cpu.state.debug[cop0::bpc::control] & 7) == cop0::bpc::iab_hit);
}

TEST_CASE("a breakpoint needs its mode's bit, and BED clear") {
    Cpu cpu;
    enter_kernel(cpu);
    cpu.state.debug[cop0::bpc::iab] = unmapped_code + 4;
    cpu.state.debug[cop0::bpc::iabm] = 0xFFFFFFFF;

    SECTION("the user mode's bit does nothing in kernel mode") {
        cpu.state.debug[cop0::bpc::control] = cop0::bpc::iae | cop0::bpc::iue;
    }
    SECTION("BED turns the exception off, and nothing is marked hit") {
        cpu.state.debug[cop0::bpc::control] = cop0::bpc::iae | cop0::bpc::ike | cop0::bpc::bed;
    }
    cpu.run({addiu(10, 10, 1), addiu(10, 10, 1), addiu(10, 10, 1)});

    CHECK(cpu.reg(10) == 3);
    CHECK((cpu.state.debug[cop0::bpc::control] & 7) == 0);
}

TEST_CASE("a breakpoint in a delay slot returns to the branch and sets BD2") {
    Cpu cpu;
    enter_kernel(cpu);
    cpu.state.debug[cop0::bpc::control] = cop0::bpc::iae | cop0::bpc::ike;
    cpu.state.debug[cop0::bpc::iab] = unmapped_code + 4;
    cpu.state.debug[cop0::bpc::iabm] = 0xFFFFFFFF;

    cpu.run({i_type(0x04, 0, 0, 4), addiu(10, 10, 1)}, 2);

    CHECK(cpu.state.pc == debug_vector);
    CHECK(cpu.reg(10) == 0);
    CHECK(cpu.cop(cop0::error_epc) == unmapped_code);
    CHECK((cpu.cop(cop0::cause) & cop0::cause_bd2) != 0);
}

TEST_CASE("a data breakpoint stops a store before it's made") {
    Cpu cpu;
    enter_kernel(cpu);
    cpu.state.debug[cop0::bpc::control] = cop0::bpc::dwe | cop0::bpc::dke;
    cpu.state.debug[cop0::bpc::dab] = unmapped_data;
    cpu.state.debug[cop0::bpc::dabm] = 0xFFFFFFFF;
    cpu.set(5, 0xCAFE0001);

    SECTION("by its address") {
        cpu.run({sw(5, 4, 0)}, 1);
        CHECK(cpu.state.pc == debug_vector);
        CHECK(cpu.cop(cop0::error_epc) == unmapped_code);
        CHECK(cpu.bus.read<u32>(data_base) == 0x11223344);
        CHECK((cpu.state.debug[cop0::bpc::control] & 7) == cop0::bpc::dwb);
    }
    SECTION("not a load, with only stores on") {
        cpu.run({lw(10, 4, 0)}, 1);
        CHECK(cpu.reg(10) == 0x11223344);
    }
    SECTION("not the next word") {
        cpu.run({sw(5, 4, 4)}, 1);
        CHECK(cpu.bus.read<u32>(data_base + 4) == 0xCAFE0001);
    }
    SECTION("by its value too, when DVE is set") {
        cpu.state.debug[cop0::bpc::control] |= cop0::bpc::dve;
        cpu.state.debug[cop0::bpc::dvb] = 0xCAFE0001;
        cpu.state.debug[cop0::bpc::dvbm] = 0xFFFFFFFF;
        cpu.run({sw(5, 4, 0)}, 1);
        CHECK(cpu.state.pc == debug_vector);
        CHECK(cpu.bus.read<u32>(data_base) == 0x11223344);
    }
    SECTION("and not another value") {
        cpu.state.debug[cop0::bpc::control] |= cop0::bpc::dve;
        cpu.state.debug[cop0::bpc::dvb] = 0xCAFE0002;
        cpu.state.debug[cop0::bpc::dvbm] = 0xFFFFFFFF;
        cpu.run({sw(5, 4, 0)}, 1);
        CHECK(cpu.bus.read<u32>(data_base) == 0xCAFE0001);
    }
}

TEST_CASE("a load's value is caught two instructions late, or none after a delay slot") {
    Cpu cpu;
    enter_kernel(cpu);
    cpu.state.debug[cop0::bpc::control] = cop0::bpc::dre | cop0::bpc::dke | cop0::bpc::dve;
    cpu.state.debug[cop0::bpc::dab] = unmapped_data;
    cpu.state.debug[cop0::bpc::dabm] = 0xFFFFFFFF;
    cpu.state.debug[cop0::bpc::dvb] = 0x11223344;
    cpu.state.debug[cop0::bpc::dvbm] = 0xFFFFFFFF;
    // An uncached load waits for the bus, so the steps are given room: past the exception the
    // vector's memory is empty, and nothing more changes.
    constexpr u64 late = 64;

    SECTION("in a straight line") {
        cpu.run({lw(10, 4, 0), addiu(11, 11, 1), addiu(11, 11, 1), addiu(11, 11, 1)}, late);
        CHECK((cpu.cop(cop0::status) & cop0::status_erl) != 0);
        CHECK(cpu.reg(10) == 0x11223344);
        CHECK(cpu.reg(11) == 2);
        CHECK(cpu.cop(cop0::error_epc) == unmapped_code + 12);
        CHECK((cpu.state.debug[cop0::bpc::control] & 7) == cop0::bpc::drb);
    }
    SECTION("in a taken branch's delay slot") {
        cpu.run({i_type(0x04, 0, 0, 2), lw(10, 4, 0), addiu(11, 11, 16), addiu(11, 11, 1)}, late);
        CHECK((cpu.cop(cop0::status) & cop0::status_erl) != 0);
        CHECK(cpu.reg(11) == 0);
        CHECK(cpu.cop(cop0::error_epc) == unmapped_code + 12);
        CHECK((cpu.cop(cop0::cause) & cop0::cause_bd2) == 0);
    }
}

namespace {

// A debugger outside, over a program in user mode whose data is in its code's page. What it's
// told is kept, and the EE is sent to empty memory in kernel mode, as a debugger must.
struct Debugged {
    static constexpr u32 data = code_base + 0x800;
    static constexpr u32 elsewhere = unmapped_code + 0x400;

    Debugged() {
        cpu.map_code();
        cpu.cop(cop0::status) = 2u << 3;
        cpu.set(4, data);
        cpu.bus.write<u32>(data, 0x11223344);
        debug.hold = [this](EeState& state, u32 hit) {
            ++holds;
            held_at = state.pc;
            held_in_delay_slot = state.in_delay_slot;
            held_by = hit;
            state.cop0[cop0::status] = 0;
            state.jump_to(elsewhere);
        };
        cpu.state.host_debug = &debug;
    }

    Cpu cpu;
    EeHostDebug debug;
    int holds = 0;
    u32 held_at = 0;
    bool held_in_delay_slot = false;
    u32 held_by = 0;
};

} // namespace

TEST_CASE("a debugger outside holds a program at its next instruction, or the one after") {
    Debugged d;
    d.debug.hold_next = true;

    SECTION("the next") {
        d.cpu.run({addiu(10, 10, 1), addiu(10, 10, 1), addiu(10, 10, 1)});
        CHECK(d.holds == 1);
        CHECK(d.held_at == code_base);
        CHECK(d.cpu.reg(10) == 0);
    }
    SECTION("after one, which is a step") {
        d.debug.pass = 1;
        d.cpu.run({addiu(10, 10, 1), addiu(10, 10, 1), addiu(10, 10, 1)});
        CHECK(d.holds == 1);
        CHECK(d.held_at == code_base + 4);
        CHECK(d.cpu.reg(10) == 1);
        CHECK(d.held_by == 0);
        CHECK(!d.debug.hold_next);
    }
    SECTION("a branch and its delay slot are passed together") {
        d.debug.pass = 1;
        d.cpu.run({i_type(0x04, 0, 0, 2), addiu(10, 10, 1), addiu(10, 10, 16), addiu(10, 10, 4)});
        CHECK(d.holds == 1);
        CHECK(d.held_at == code_base + 12);
        CHECK(!d.held_in_delay_slot);
        CHECK(d.cpu.reg(10) == 1);
    }
    SECTION("not the kernel's instructions") {
        d.cpu.cop(cop0::status) = 0;
        d.cpu.run({addiu(10, 10, 1), addiu(10, 10, 1), addiu(10, 10, 1)});
        CHECK(d.holds == 0);
        CHECK(d.cpu.reg(10) == 3);
    }
}

TEST_CASE("a debugger's watch is a data breakpoint of its own, which the guest's registers lack") {
    Debugged d;
    d.debug.watch[cop0::bpc::dab] = Debugged::data;
    d.debug.watch[cop0::bpc::dabm] = 0xFFFFFFFC;
    d.cpu.set(5, 0xCAFE0001);

    SECTION("a store is held before it's made") {
        d.debug.watch[cop0::bpc::control] = cop0::bpc::dwe | cop0::bpc::due;
        d.cpu.run({addiu(10, 10, 1), sw(5, 4, 0), addiu(10, 10, 1)});
        CHECK(d.holds == 1);
        CHECK(d.held_at == code_base + 4);
        CHECK(d.held_by == cop0::bpc::dwb);
        CHECK(d.cpu.bus.read<u32>(Debugged::data) == 0x11223344);
    }
    SECTION("a load isn't a store, and the next word isn't this one") {
        d.debug.watch[cop0::bpc::control] = cop0::bpc::dwe | cop0::bpc::due;
        d.cpu.run({lw(10, 4, 0), sw(5, 4, 4)});
        CHECK(d.holds == 0);
        CHECK(d.cpu.bus.read<u32>(Debugged::data + 4) == 0xCAFE0001);
    }
    SECTION("a load of a value is held two instructions on") {
        d.debug.watch[cop0::bpc::control] = cop0::bpc::dre | cop0::bpc::due | cop0::bpc::dve;
        d.debug.watch[cop0::bpc::dvb] = 0x11223344;
        d.debug.watch[cop0::bpc::dvbm] = 0xFFFFFFFF;
        d.cpu.run({lw(10, 4, 0), addiu(11, 11, 1), addiu(11, 11, 1), addiu(11, 11, 1)});
        CHECK(d.holds == 1);
        CHECK(d.held_at == code_base + 12);
        CHECK(d.held_by == cop0::bpc::drb);
        CHECK(d.cpu.reg(11) == 2);
    }
    SECTION("and of another value not at all") {
        d.debug.watch[cop0::bpc::control] = cop0::bpc::dre | cop0::bpc::due | cop0::bpc::dve;
        d.debug.watch[cop0::bpc::dvb] = 0x11223345;
        d.debug.watch[cop0::bpc::dvbm] = 0xFFFFFFFF;
        d.cpu.run({lw(10, 4, 0), addiu(11, 11, 1), addiu(11, 11, 1), addiu(11, 11, 1)});
        CHECK(d.holds == 0);
    }
    // The guest's own registers were never touched.
    CHECK(d.cpu.state.debug[cop0::bpc::control] == EeState{}.debug[cop0::bpc::control]);
}
