#include "iop/iop.h"
#include "iop/sif.h"
#include "machine/ps2.h"

#include <catch2/catch_test_macros.hpp>
#include <initializer_list>

namespace {

constexpr u32 code_base = 0x00001000;
constexpr u32 data_base = 0x00010000;

constexpr u32 i_type(u32 opcode, u32 rs, u32 rt, u32 immediate) {
    return (opcode << 26) | (rs << 21) | (rt << 16) | (immediate & 0xFFFF);
}

constexpr u32 r_type(u32 funct, u32 rs, u32 rt, u32 rd, u32 sa = 0) {
    return (rs << 21) | (rt << 16) | (rd << 11) | (sa << 6) | funct;
}

constexpr u32 addiu(u32 rt, u32 rs, u32 value) {
    return i_type(0x09, rs, rt, value);
}

constexpr u32 lw(u32 rt, u32 base, u32 offset) {
    return i_type(0x23, base, rt, offset);
}

constexpr u32 sw(u32 rt, u32 base, u32 offset) {
    return i_type(0x2B, base, rt, offset);
}

constexpr u32 addu(u32 rd, u32 rs, u32 rt) {
    return r_type(0x21, rs, rt, rd);
}

constexpr u32 mtc0(u32 rt, u32 rd) {
    return (0x10u << 26) | (4u << 21) | (rt << 16) | (rd << 11);
}

constexpr u32 mfc0(u32 rt, u32 rd) {
    return (0x10u << 26) | (rt << 16) | (rd << 11);
}

constexpr u32 rfe = 0x42000010;
constexpr u32 syscall_op = 0x0000000C;
constexpr u32 nop = 0;

class Cpu {
public:
    Cpu() {
        bus.map_memory(0, ram, Bus::Access::ReadWrite);
        state.jump_to(code_base);
        state.gpr[2] = data_base;
    }

    void run(std::initializer_list<u32> code) {
        u32 address = code_base;
        for (const u32 word : code) {
            bus.write<u32>(address, word);
            address += 4;
        }
        interpreter.run(state, code.size());
    }

    Memory ram{2 * 1024 * 1024};
    Bus bus;
    IopState state;
    IopInterpreter interpreter{bus};
};

} // namespace

TEST_CASE("the IOP resets into the BIOS, identifying itself") {
    const IopState state;

    CHECK(state.pc == 0xBFC00000);
    CHECK((state.cop0[iop_cop0::status] & iop_cop0::status_bev) != 0);
    CHECK(state.cop0[iop_cop0::prid] < 0x59);
}

TEST_CASE("the IOP's registers are 32 bits") {
    Cpu cpu;
    cpu.state.gpr[3] = 0x7FFFFFFF;

    cpu.run({addiu(4, 3, 1)});

    CHECK(cpu.state.gpr[4] == 0x80000000);
}

TEST_CASE("IOP: r0 stays zero on the IOP") {
    Cpu cpu;

    cpu.run({addiu(0, 0, 5), lw(0, 2, 0), nop});

    CHECK(cpu.state.gpr[0] == 0);
}

TEST_CASE("IOP: a load's value arrives one instruction late") {
    Cpu cpu;
    cpu.bus.write<u32>(data_base, 7);
    cpu.state.gpr[3] = 100;

    cpu.run({lw(3, 2, 0), addu(4, 3, 0), addu(5, 3, 0)});

    CHECK(cpu.state.gpr[4] == 100);
    CHECK(cpu.state.gpr[5] == 7);
}

TEST_CASE("IOP: an instruction in the slot can replace a load") {
    Cpu cpu;
    cpu.bus.write<u32>(data_base, 7);

    cpu.run({lw(3, 2, 0), addiu(3, 0, 9), nop});

    CHECK(cpu.state.gpr[3] == 9);
}

TEST_CASE("IOP: a second load in the slot cancels the first") {
    Cpu cpu;
    cpu.bus.write<u32>(data_base, 7);
    cpu.bus.write<u32>(data_base + 4, 8);

    cpu.run({lw(3, 2, 0), lw(3, 2, 4), nop});

    CHECK(cpu.state.gpr[3] == 8);
}

TEST_CASE("IOP: lwl and lwr chain through the delay slot") {
    Cpu cpu;
    cpu.bus.write<u32>(data_base, 0x44332211);
    cpu.bus.write<u32>(data_base + 4, 0x88776655);

    cpu.run({i_type(0x22, 2, 3, 4), i_type(0x26, 2, 3, 1), nop});

    CHECK(cpu.state.gpr[3] == 0x55443322);
}

TEST_CASE("IOP: swl and swr write an unaligned word") {
    Cpu cpu;
    cpu.state.gpr[3] = 0x11223344;

    cpu.run({i_type(0x2A, 2, 3, 4), i_type(0x2E, 2, 3, 1)});

    CHECK(cpu.bus.read<u32>(data_base) == 0x22334400);
    CHECK(cpu.bus.read<u32>(data_base + 4) == 0x00000011);
}

TEST_CASE("IOP: branches have delay slots") {
    Cpu cpu;

    cpu.run({i_type(0x04, 0, 0, 2), addiu(3, 0, 1), addiu(4, 0, 1), addiu(5, 0, 1)});

    CHECK(cpu.state.gpr[3] == 1);
    CHECK(cpu.state.gpr[4] == 0);
    CHECK(cpu.state.gpr[5] == 1);
}

TEST_CASE("IOP: multiply and divide use HI and LO") {
    Cpu cpu;
    cpu.state.gpr[3] = static_cast<u32>(-7);
    cpu.state.gpr[4] = 2;

    cpu.run({r_type(0x1A, 3, 4, 0), r_type(0x12, 0, 0, 5), r_type(0x10, 0, 0, 6)});

    CHECK(cpu.state.gpr[5] == static_cast<u32>(-3));
    CHECK(cpu.state.gpr[6] == static_cast<u32>(-1));
}

TEST_CASE("the IOP has no 64-bit instructions") {
    Cpu cpu;

    cpu.run({0xDC430000}); // LD

    CHECK(((cpu.state.cop0[iop_cop0::cause] >> 2) & 31) == 10);
}

TEST_CASE("IOP: a syscall stacks the mode and takes the bootstrap vector") {
    Cpu cpu;
    cpu.state.cop0[iop_cop0::status] = iop_cop0::status_bev | 0b01;

    cpu.run({syscall_op});

    CHECK(cpu.state.pc == 0xBFC00180);
    CHECK(cpu.state.cop0[iop_cop0::epc] == code_base);
    CHECK(((cpu.state.cop0[iop_cop0::cause] >> 2) & 31) == 8);
    CHECK((cpu.state.cop0[iop_cop0::status] & 0x3F) == 0b0100);
}

TEST_CASE("IOP: clearing BEV moves the vector to RAM") {
    Cpu cpu;
    cpu.state.cop0[iop_cop0::status] = 0;

    cpu.run({syscall_op});

    CHECK(cpu.state.pc == 0x80000080);
}

TEST_CASE("IOP: an exception in a delay slot restarts at the branch") {
    Cpu cpu;

    cpu.run({i_type(0x04, 0, 0, 4), syscall_op});

    CHECK(cpu.state.cop0[iop_cop0::epc] == code_base);
    CHECK((cpu.state.cop0[iop_cop0::cause] & iop_cop0::cause_bd) != 0);
}

TEST_CASE("IOP: rfe pops the mode stack") {
    Cpu cpu;
    cpu.state.cop0[iop_cop0::status] = 0b0100;

    cpu.run({rfe});

    CHECK((cpu.state.cop0[iop_cop0::status] & 0xF) == 0b0001);
}

TEST_CASE("IOP: misaligned accesses raise address errors") {
    Cpu cpu;

    cpu.run({lw(3, 2, 1)});

    CHECK(((cpu.state.cop0[iop_cop0::cause] >> 2) & 31) == 4);
    CHECK(cpu.state.cop0[iop_cop0::bad_vaddr] == data_base + 1);
}

TEST_CASE("IOP: an isolated cache swallows stores") {
    Cpu cpu;
    cpu.state.gpr[3] = iop_cop0::status_isolate_cache;
    cpu.state.gpr[4] = 0x55;

    cpu.run({mtc0(3, iop_cop0::status), sw(4, 2, 0)});

    CHECK(cpu.bus.read<u32>(data_base) == 0);
}

TEST_CASE("IOP: mfc0 has a load delay") {
    Cpu cpu;

    cpu.run({mfc0(3, iop_cop0::prid), addu(4, 3, 0), addu(5, 3, 0)});

    CHECK(cpu.state.gpr[4] == 0);
    CHECK(cpu.state.gpr[5] == iop_cop0::prid_value);
}

TEST_CASE("IOP: a pending, enabled interrupt is taken") {
    Cpu cpu;
    cpu.state.cop0[iop_cop0::status] = iop_cop0::status_bev | 1 | (1u << 10);
    cpu.state.cop0[iop_cop0::cause] = iop_cop0::cause_hardware_interrupt;

    cpu.run({addiu(3, 0, 1)});

    CHECK(cpu.state.gpr[3] == 0);
    CHECK(cpu.state.pc == 0xBFC00180);
    CHECK(((cpu.state.cop0[iop_cop0::cause] >> 2) & 31) == 0);
}

TEST_CASE("IOP: kseg addresses reach the same memory") {
    Cpu cpu;
    cpu.bus.write<u32>(data_base, 0xAB);
    cpu.state.gpr[3] = 0x80000000 | data_base;
    cpu.state.gpr[4] = 0xA0000000 | data_base;

    cpu.run({lw(5, 3, 0), lw(6, 4, 0), nop});

    CHECK(cpu.state.gpr[5] == 0xAB);
    CHECK(cpu.state.gpr[6] == 0xAB);
}

TEST_CASE("IOP: the cache control register doesn't fault") {
    Cpu cpu;
    cpu.state.gpr[3] = 0xFFFE0130;

    cpu.run({sw(0, 3, 0)});

    CHECK(cpu.state.pc == code_base + 4);
}

TEST_CASE("IOP: MSFLAG is set by the EE and cleared by the IOP") {
    Sif sif;

    sif.write_from_ee(0x20, 0x30000);
    CHECK(sif.read(0x20) == 0x30000);

    sif.write_from_iop(0x20, 0x10000);
    CHECK(sif.read(0x20) == 0x20000);
}

TEST_CASE("IOP: SMFLAG is set by the IOP and cleared by the EE") {
    Sif sif;

    sif.write_from_iop(0x30, 0x10000);
    sif.write_from_iop(0x30, 0x20000);
    CHECK(sif.read(0x30) == 0x30000);

    sif.write_from_ee(0x30, 0x10000);
    CHECK(sif.read(0x30) == 0x20000);
}

TEST_CASE("IOP: each COM register is written from one side") {
    Sif sif;

    sif.write_from_ee(0x00, 1);
    sif.write_from_iop(0x00, 2);
    CHECK(sif.read(0x00) == 1);

    sif.write_from_iop(0x10, 3);
    sif.write_from_ee(0x10, 4);
    CHECK(sif.read(0x10) == 3);
}

TEST_CASE("IOP: the EE sees IOP RAM") {
    Ps2 ps2 = make_ps2();

    ps2.bus.write<u32>(0x1C000100, 0x1234);

    CHECK(ps2.iop_bus.read<u32>(0x100) == 0x1234);
}

TEST_CASE("IOP: both CPUs share the BIOS") {
    const std::array<u8, 4> bios{0x11, 0x22, 0x33, 0x44};
    Ps2 ps2 = make_ps2(bios);

    CHECK(ps2.bus.read<u32>(ps2_rom_base) == ps2.iop_bus.read<u32>(ps2_rom_base));
}

TEST_CASE("the IOP runs at an eighth of the EE's speed") {
    Ps2 ps2 = make_ps2();

    ps2.machine.run_until(800 * ticks_per_ee_cycle);

    CHECK(ps2.iop.now() >= 800 * ticks_per_ee_cycle);
    CHECK(ps2.iop.state().pc != 0);
}
