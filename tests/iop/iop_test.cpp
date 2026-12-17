#include "iop/disc_image.h"
#include "iop/host_files.h"
#include "iop/iop.h"
#include "iop/iop_dmac.h"
#include "iop/iop_intc.h"
#include "iop/iop_timers.h"
#include "iop/pad.h"
#include "iop/sif.h"
#include "machine/ps2.h"

#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <string>
#include <string_view>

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
        interpreter.use_timing(false); // A cycle an instruction; IopTiming has tests of its own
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

TEST_CASE("IOP: a load in flight lands before an interrupt is taken") {
    Cpu cpu;
    cpu.bus.write<u32>(data_base, 7);
    cpu.state.cop0[iop_cop0::status] = iop_cop0::status_bev | 1 | (1u << 10);

    cpu.run({lw(3, 2, 0)});
    cpu.state.cop0[iop_cop0::cause] = iop_cop0::cause_hardware_interrupt;
    cpu.interpreter.run(cpu.state, 1);

    CHECK(cpu.state.gpr[3] == 7);
    CHECK(cpu.state.pc == 0xBFC00180);
}

TEST_CASE("IOP: requests reach the CPU through the mask and I_CTRL") {
    IopIntc intc;
    bool line = false;
    intc.on_interrupt = [&](bool asserted) { line = asserted; };

    intc.raise(IopIntc::dma);
    CHECK_FALSE(line);

    intc.write(IopIntc::mask_address, 1u << IopIntc::dma);
    CHECK_FALSE(line);

    intc.write(IopIntc::ctrl_address, 1);
    CHECK(line);
}

TEST_CASE("IOP: reading I_CTRL turns interrupts off") {
    IopIntc intc;
    intc.write(IopIntc::ctrl_address, 1);

    CHECK(intc.read(IopIntc::ctrl_address) == 1);
    CHECK(intc.read(IopIntc::ctrl_address) == 0);
}

TEST_CASE("IOP: I_STAT clears the bits written as zero") {
    IopIntc intc;
    intc.raise(0);
    intc.raise(3);

    intc.write(IopIntc::stat_address, ~1u);

    CHECK(intc.read(IopIntc::stat_address) == 0b1000);
}

namespace {

constexpr u32 timer5_count = 0x1F8014A0;
constexpr u32 timer5_mode = 0x1F8014A4;
constexpr u32 timer5_target = 0x1F8014A8;
constexpr u32 timer0_count = 0x1F801100;
constexpr u32 timer0_mode = 0x1F801104;
constexpr u32 timer0_target = 0x1F801108;
constexpr u32 timer1_count = 0x1F801110;
constexpr u32 timer1_mode = 0x1F801114;

// Advances guest time with events alone, so no CPU is needed.
void advance(Scheduler& scheduler, u64 iop_cycles) {
    const Tick target = iop_cycles * ticks_per_iop_cycle;
    scheduler.schedule(target, [] {});
    scheduler.run_until(target + 1);
}

} // namespace

TEST_CASE("IOP: a timer counts IOP cycles") {
    Scheduler scheduler;
    IopTimers timers{scheduler};

    timers.write(timer5_mode, 0);
    advance(scheduler, 100);

    CHECK(timers.read(timer5_count) == 100);
}

TEST_CASE("IOP: the new timers have prescalers") {
    Scheduler scheduler;
    IopTimers timers{scheduler};

    timers.write(timer5_mode, 1u << 13);
    advance(scheduler, 80);

    CHECK(timers.read(timer5_count) == 10);
}

TEST_CASE("IOP: a compare interrupts once without repeat") {
    Scheduler scheduler;
    IopTimers timers{scheduler};
    int interrupts = 0;
    timers.on_interrupt = [&](u32 timer) {
        CHECK(timer == 0);
        ++interrupts;
    };

    timers.write(timer0_mode, 1u << 4);
    timers.write(timer0_target, 10);
    advance(scheduler, 0x30000);

    CHECK(interrupts == 1);
}

TEST_CASE("IOP: a repeating timer with zero return keeps interrupting") {
    Scheduler scheduler;
    IopTimers timers{scheduler};
    int interrupts = 0;
    timers.on_interrupt = [&](u32) { ++interrupts; };

    timers.write(timer0_mode, (1u << 3) | (1u << 4) | (1u << 6));
    timers.write(timer0_target, 10);
    advance(scheduler, 35);

    CHECK(interrupts == 3);
    CHECK(timers.read(timer0_count) == 5);
}

TEST_CASE("IOP: 32-bit timers count past 16 bits") {
    Scheduler scheduler;
    IopTimers timers{scheduler};

    timers.write(timer5_mode, 0);
    timers.write(timer5_target, 0xFFFFFFFF);
    advance(scheduler, 0x12345);

    CHECK(timers.read(timer5_count) == 0x12345);
}

TEST_CASE("IOP: reading a timer's mode clears its flags") {
    Scheduler scheduler;
    IopTimers timers{scheduler};

    timers.write(timer0_mode, 1u << 4);
    timers.write(timer0_target, 1);
    advance(scheduler, 2);

    CHECK((timers.read(timer0_mode) & (1u << 11)) != 0);
    CHECK((timers.read(timer0_mode) & (1u << 11)) == 0);
}

TEST_CASE("IOP: timer 1 can count lines") {
    Scheduler scheduler;
    IopTimers timers{scheduler};

    timers.write(timer1_mode, 1u << 8);
    advance(scheduler, 1000);
    timers.hblank();
    timers.hblank();

    CHECK(timers.read(timer1_count) == 2);
}

namespace {

constexpr u32 d9_madr = 0x1F801520;
constexpr u32 d9_chcr = 0x1F801528;
constexpr u32 d9_tadr = 0x1F80152C;
constexpr u32 d10_chcr = 0x1F801538;
constexpr u32 dpcr2 = 0x1F801570;
constexpr u32 dicr = 0x1F8010F4;
constexpr u32 dicr2 = 0x1F801574;
constexpr u32 dmacen = 0x1F801578;

constexpr u32 enable_sif = (1u << 11) | (1u << 15);
constexpr u32 sif0_start = 0x01000701;
constexpr u32 sif1_start = 0x41000300;

constexpr u32 ee_sif0_chcr = 0x1000C000;
constexpr u32 ee_sif1_chcr = 0x1000C400;
constexpr u32 ee_sif1_madr = 0x1000C410;
constexpr u32 ee_sif1_qwc = 0x1000C420;
constexpr u32 ee_dctrl = 0x1000E000;
constexpr u32 ee_dstat = 0x1000E010;

constexpr u32 ee_normal_start = 0x100;
constexpr u32 ee_chain_start = 0x184;

struct SifRig {
    SifRig() {
        ps2.iop_dmac.write(dmacen, 1);
        ps2.iop_dmac.write(dpcr2, enable_sif);
        ps2.bus.write<u32>(ee_dctrl, 1);
    }

    void run() {
        now += 10'000 * ticks_per_ee_cycle;
        ps2.machine.run_until(now);
    }

    Ps2 ps2 = make_ps2();
    Tick now = 0;
};

} // namespace

TEST_CASE("IOP: SIF1 carries EE memory into IOP memory") {
    SifRig rig;

    // The stream starts with the IOP's tag, which ends the transfer and says where data goes.
    rig.ps2.bus.write<u32>(0x1000, 0x80002000);
    rig.ps2.bus.write<u32>(0x1004, 4);
    rig.ps2.bus.write<u32>(0x1010, 0x11223344);
    rig.ps2.bus.write<u32>(0x101C, 0x55667788);

    rig.ps2.bus.write<u32>(ee_sif1_madr, 0x1000);
    rig.ps2.bus.write<u32>(ee_sif1_qwc, 2);
    rig.ps2.bus.write<u32>(ee_sif1_chcr, ee_normal_start);
    rig.ps2.iop_dmac.write(d10_chcr, sif1_start);
    rig.run();

    CHECK(rig.ps2.iop_bus.read<u32>(0x2000) == 0x11223344);
    CHECK(rig.ps2.iop_bus.read<u32>(0x200C) == 0x55667788);
    CHECK((rig.ps2.iop_dmac.read(d10_chcr) & (1u << 24)) == 0);
    CHECK((rig.ps2.bus.read<u32>(ee_dstat) & (1u << EeDmac::channel_sif1)) != 0);
}

TEST_CASE("IOP: SIF0 carries IOP memory to where the EE's tag says") {
    SifRig rig;

    // The IOP's tag, then the EE's tag, then the data.
    rig.ps2.iop_bus.write<u32>(0x1000, 0x80002000);
    rig.ps2.iop_bus.write<u32>(0x1004, 4);
    rig.ps2.iop_bus.write<u32>(0x1008, 0x70000001);
    rig.ps2.iop_bus.write<u32>(0x100C, 0x00300000);
    rig.ps2.iop_bus.write<u32>(0x2000, 0xCAFEF00D);

    rig.ps2.bus.write<u32>(ee_sif0_chcr, ee_chain_start);
    rig.ps2.iop_dmac.write(d9_tadr, 0x1000);
    rig.ps2.iop_dmac.write(d9_chcr, sif0_start);
    rig.run();

    CHECK(rig.ps2.bus.read<u32>(0x00300000) == 0xCAFEF00D);
    CHECK((rig.ps2.iop_dmac.read(d9_chcr) & (1u << 24)) == 0);
    CHECK((rig.ps2.bus.read<u32>(ee_dstat) & (1u << EeDmac::channel_sif0)) != 0);
    CHECK(rig.ps2.iop_dmac.read(d9_madr) == 0x2010);
}

TEST_CASE("IOP: a word count rounds up to whole quadwords") {
    SifRig rig;

    rig.ps2.bus.write<u32>(0x1000, 0x80002000);
    rig.ps2.bus.write<u32>(0x1004, 1);
    rig.ps2.bus.write<u32>(0x101C, 0x55667788);

    rig.ps2.bus.write<u32>(ee_sif1_madr, 0x1000);
    rig.ps2.bus.write<u32>(ee_sif1_qwc, 2);
    rig.ps2.bus.write<u32>(ee_sif1_chcr, ee_normal_start);
    rig.ps2.iop_dmac.write(d10_chcr, sif1_start);
    rig.run();

    CHECK(rig.ps2.iop_bus.read<u32>(0x200C) == 0x55667788);
}

TEST_CASE("IOP: a finished channel raises an unmasked interrupt once") {
    SifRig rig;
    int interrupts = 0;
    rig.ps2.iop_dmac.on_interrupt = [&] { ++interrupts; };

    rig.ps2.iop_dmac.write(dicr, 1u << 23);
    rig.ps2.iop_dmac.write(dicr2, 1u << 19);

    rig.ps2.bus.write<u32>(0x1000, 0x80002000);
    rig.ps2.bus.write<u32>(0x1004, 0);
    rig.ps2.bus.write<u32>(ee_sif1_madr, 0x1000);
    rig.ps2.bus.write<u32>(ee_sif1_qwc, 1);
    rig.ps2.bus.write<u32>(ee_sif1_chcr, ee_normal_start);
    rig.ps2.iop_dmac.write(d10_chcr, sif1_start);
    rig.run();

    CHECK(interrupts == 1);
    CHECK((rig.ps2.iop_dmac.read(dicr) & (1u << 31)) != 0);

    rig.ps2.iop_dmac.write(dicr2, 1u << (24 + 3));
    CHECK((rig.ps2.iop_dmac.read(dicr) & (1u << 31)) == 0);
}

TEST_CASE("IOP: a flag doesn't rise while its interrupt is masked") {
    SifRig rig;

    rig.ps2.bus.write<u32>(0x1000, 0x80002000);
    rig.ps2.bus.write<u32>(ee_sif1_madr, 0x1000);
    rig.ps2.bus.write<u32>(ee_sif1_qwc, 1);
    rig.ps2.bus.write<u32>(ee_sif1_chcr, ee_normal_start);
    rig.ps2.iop_dmac.write(d10_chcr, sif1_start);
    rig.run();

    CHECK(rig.ps2.iop_dmac.read(dicr2) == 0);
}

TEST_CASE("IOP: a disabled channel waits for its enable") {
    SifRig rig;
    rig.ps2.iop_dmac.write(dpcr2, 0);

    rig.ps2.bus.write<u32>(0x1000, 0x80002000);
    rig.ps2.bus.write<u32>(0x1004, 4);
    rig.ps2.bus.write<u32>(0x1010, 0x77);
    rig.ps2.bus.write<u32>(ee_sif1_madr, 0x1000);
    rig.ps2.bus.write<u32>(ee_sif1_qwc, 2);
    rig.ps2.bus.write<u32>(ee_sif1_chcr, ee_normal_start);
    rig.ps2.iop_dmac.write(d10_chcr, sif1_start);
    rig.run();
    CHECK(rig.ps2.iop_bus.read<u32>(0x2000) == 0);

    rig.ps2.iop_dmac.write(dpcr2, enable_sif);
    rig.run();
    CHECK(rig.ps2.iop_bus.read<u32>(0x2000) == 0x77);
}

TEST_CASE("IOP: the registers route by address on the bus") {
    Ps2 ps2 = make_ps2();

    ps2.iop_bus.write<u32>(IopIntc::mask_address, 0x55);
    ps2.iop_bus.write<u32>(timer5_target, 0x1234);
    ps2.iop_bus.write<u32>(dpcr2, 0x8800);

    CHECK(ps2.iop_bus.read<u32>(IopIntc::mask_address) == 0x55);
    CHECK(ps2.iop_bus.read<u32>(timer5_target) == 0x1234);
    CHECK(ps2.iop_bus.read<u32>(dpcr2) == 0x8800);
}

TEST_CASE("IOP: vblank reaches the IOP's interrupt controller") {
    Ps2 ps2 = make_ps2();

    ps2.machine.run_until(ticks_per_ee_cycle * 8'000'000);

    CHECK((ps2.iop_intc.read(IopIntc::stat_address) & (1u << IopIntc::vblank_start)) != 0);
}

namespace {

constexpr u32 sio2_send3 = 0x1F808200;
constexpr u32 sio2_fifo_out = 0x1F808264;
constexpr u32 sio2_ctrl = 0x1F808268;
constexpr u32 sio2_recv1 = 0x1F80826C;

// A real length of 3 bytes, on port 0.
constexpr u32 sio2_command = (3u << 18) | (3u << 8);

} // namespace

struct Sio2Rig {
    Ps2 ps2 = make_ps2();

    void write_block(std::initializer_list<u8> bytes) {
        for (const u8 byte : bytes) {
            ps2.sio2.write_data(byte);
        }
    }
};

TEST_CASE("IOP: an SIO2 command with nothing connected finishes and interrupts") {
    Ps2 ps2 = make_ps2();

    ps2.iop_bus.write<u32>(sio2_send3, sio2_command);
    ps2.iop_bus.write<u32>(sio2_ctrl, 1);

    // SIO2MAN reads the status straight after the start bit, before any interrupt.
    CHECK(ps2.sio2.read(sio2_recv1, 4).words[0] == 0x1D100);

    ps2.machine.run_until(10'000 * ticks_per_ee_cycle);

    CHECK((ps2.iop_intc.read(IopIntc::stat_address) & (1u << IopIntc::sio2)) != 0);
}

TEST_CASE("IOP: SIO2 replies with one byte for each byte of a command") {
    Ps2 ps2 = make_ps2();

    ps2.iop_bus.write<u32>(sio2_send3, sio2_command);
    ps2.iop_bus.write<u32>(sio2_ctrl, 1);
    ps2.machine.run_until(10'000 * ticks_per_ee_cycle);

    for (int i = 0; i < 3; ++i) {
        CHECK(ps2.sio2.read(sio2_fifo_out, 1).words[0] == 0xFF);
    }
    CHECK(ps2.sio2.read(sio2_fifo_out, 1).words[0] == 0);
}

TEST_CASE("IOP: an SIO2 queue ends at its first empty slot") {
    Ps2 ps2 = make_ps2();

    ps2.iop_bus.write<u32>(sio2_send3 + 8, sio2_command);
    ps2.iop_bus.write<u32>(sio2_ctrl, 1);

    CHECK(ps2.sio2.read(sio2_recv1, 4).words[0] == 0x1100);
}

TEST_CASE("IOP: a memory card in slot 2 answers on SIO2's port 3 and nowhere else") {
    // Is a card there: four bytes to the card's peripheral, on the port named in the low bits.
    constexpr u32 ask_length = 4;
    constexpr u32 ask_command = (ask_length << 18) | (ask_length << 8);
    constexpr u32 answered = 0x1100;
    constexpr u32 nobody = 0x1D100;
    const auto ask = [](Sio2Rig& rig, u32 port) {
        rig.write_block({0x81, 0x11, 0, 0});
        rig.ps2.iop_bus.write<u32>(sio2_send3, ask_command | port);
        rig.ps2.iop_bus.write<u32>(sio2_ctrl, 1);
        return rig.ps2.sio2.read(sio2_recv1, 4).words[0];
    };

    Sio2Rig none;
    CHECK(ask(none, 3) == nobody);

    Sio2Rig second;
    second.ps2.sio2.second_memory_card().insert_blank();
    CHECK(ask(second, 3) == answered);

    Sio2Rig first_only;
    first_only.ps2.sio2.second_memory_card().insert_blank();
    CHECK(ask(first_only, 2) == nobody);
}

TEST_CASE("IOP: a second controller answers on SIO2's port 1 once it's plugged in") {
    // What's pressed: five bytes to a controller, on the port named in the low bits.
    constexpr u32 ask_length = 5;
    constexpr u32 ask_command = (ask_length << 18) | (ask_length << 8);
    constexpr u32 answered = 0x1100;
    constexpr u32 nobody = 0x1D100;
    const auto ask = [](Sio2Rig& rig, u32 port) {
        rig.write_block({0x01, 0x42, 0, 0, 0});
        rig.ps2.iop_bus.write<u32>(sio2_send3, ask_command | port);
        rig.ps2.iop_bus.write<u32>(sio2_ctrl, 1);
        return rig.ps2.sio2.read(sio2_recv1, 4).words[0];
    };

    Sio2Rig none;
    CHECK(ask(none, 1) == nobody);

    Sio2Rig both;
    both.ps2.sio2.plug_second_pad();
    both.ps2.sio2.second_pad().set_button(Pad::Button::Cross, true);
    CHECK(ask(both, 1) == answered);
    // The second's press isn't the first's
    CHECK(ask(both, 0) == answered);
}

TEST_CASE("IOP: DMA gives each SIO2 command a whole block") {
    Sio2Rig rig;

    rig.write_block({0x01, 0x42, 0xAA, 0xAA});
    rig.write_block({0x01, 0x42, 0xAA, 0xAA});
    rig.ps2.sio2.set_input_block(4);
    rig.ps2.iop_bus.write<u32>(sio2_send3, (2u << 18) | (2u << 8));
    rig.ps2.iop_bus.write<u32>(sio2_send3 + 4, (2u << 18) | (2u << 8) | 1);
    rig.ps2.iop_bus.write<u32>(sio2_ctrl, 1);

    rig.ps2.sio2.pad_next_reply(4);
    rig.ps2.sio2.read_data();
    rig.ps2.sio2.read_data();

    CHECK(rig.ps2.sio2.read_data() == 0);
    CHECK(rig.ps2.sio2.read_data() == 0);
    CHECK(rig.ps2.sio2.read_data() == 0xFF);
}

TEST_CASE("IOP: resetting SIO2 drops old replies") {
    Ps2 ps2 = make_ps2();

    ps2.iop_bus.write<u32>(sio2_send3, sio2_command);
    ps2.iop_bus.write<u32>(sio2_ctrl, 1);
    ps2.machine.run_until(10'000 * ticks_per_ee_cycle);
    ps2.iop_bus.write<u32>(sio2_ctrl, 0xC);

    CHECK(ps2.sio2.read(sio2_fifo_out, 1).words[0] == 0);
}

TEST_CASE("IOP: resetting SIO2 keeps the last status") {
    Ps2 ps2 = make_ps2();

    ps2.iop_bus.write<u32>(sio2_send3, sio2_command);
    ps2.iop_bus.write<u32>(sio2_ctrl, 1);
    ps2.machine.run_until(10'000 * ticks_per_ee_cycle);
    ps2.iop_bus.write<u32>(sio2_ctrl, 0xC);

    CHECK(ps2.sio2.read(sio2_recv1, 4).words[0] == 0x1D100);
}

TEST_CASE("IOP: a channel with no peer finishes without moving data") {
    SifRig rig;
    constexpr u32 d4_bcr = 0x1F8010C4;
    constexpr u32 d4_chcr = 0x1F8010C8;
    constexpr u32 dpcr = 0x1F8010F0;

    rig.ps2.iop_dmac.write(dpcr, 1u << 19);
    rig.ps2.iop_dmac.write(d4_bcr, 0x00010010);
    rig.ps2.iop_dmac.write(d4_chcr, 1u << 24);
    rig.run();

    CHECK((rig.ps2.iop_dmac.read(d4_chcr) & (1u << 24)) == 0);
}

namespace {

constexpr u32 cdvd_n_command = 0x1F402004;
constexpr u32 cdvd_n_status = 0x1F402005;
constexpr u32 cdvd_interrupt_status = 0x1F402008;
constexpr u32 cdvd_s_command = 0x1F402016;
constexpr u32 cdvd_s_status = 0x1F402017;
constexpr u32 cdvd_s_result = 0x1F402018;

} // namespace

TEST_CASE("IOP: the CDVD reports ready and that it has no S results") {
    Ps2 ps2 = make_ps2();

    CHECK(ps2.iop_bus.read<u8>(cdvd_n_status) == 0x40);
    CHECK(ps2.iop_bus.read<u8>(cdvd_s_status) == 0x40);
}

TEST_CASE("IOP: an N command is busy, then interrupts") {
    Ps2 ps2 = make_ps2();

    ps2.iop_bus.write<u8>(cdvd_n_command, 0);
    CHECK(ps2.iop_bus.read<u8>(cdvd_n_status) == 0x80);

    ps2.machine.run_until(20'000 * ticks_per_ee_cycle);

    CHECK(ps2.iop_bus.read<u8>(cdvd_n_status) == 0x40);
    CHECK(ps2.iop_bus.read<u8>(cdvd_interrupt_status) == 2);
    CHECK((ps2.iop_intc.read(IopIntc::stat_address) & (1u << IopIntc::cdvd)) != 0);

    ps2.iop_bus.write<u8>(cdvd_interrupt_status, 2);
    CHECK(ps2.iop_bus.read<u8>(cdvd_interrupt_status) == 0);
}

TEST_CASE("IOP: S command results are read one byte at a time") {
    Ps2 ps2 = make_ps2();

    ps2.iop_bus.write<u8>(cdvd_s_status, 0x00);
    ps2.iop_bus.write<u8>(cdvd_s_command, 0x03);

    for (const int expected : {0x03, 0x06, 0x02, 0x00}) {
        CHECK(ps2.iop_bus.read<u8>(cdvd_s_status) == 0);
        CHECK(ps2.iop_bus.read<u8>(cdvd_s_result) == expected);
    }
    CHECK(ps2.iop_bus.read<u8>(cdvd_s_status) == 0x40);
}

TEST_CASE("IOP: the RTC starts at a fixed time so boots repeat") {
    Ps2 ps2 = make_ps2();

    ps2.iop_bus.write<u8>(cdvd_s_command, 0x08);

    for (int i = 0; i < 7; ++i) {
        ps2.iop_bus.read<u8>(cdvd_s_result);
    }
    CHECK(ps2.iop_bus.read<u8>(cdvd_s_result) == 0x02);
}

TEST_CASE("IOP: SPU2 registers read back") {
    Ps2 ps2 = make_ps2();

    ps2.iop_bus.write<u16>(0x1F90019A, 0x1234);
    ps2.iop_bus.write<u32>(0x1F900190, 0xAABBCCDD);

    CHECK(ps2.iop_bus.read<u16>(0x1F90019A) == 0x1234);
    CHECK(ps2.iop_bus.read<u32>(0x1F900190) == 0xAABBCCDD);
    CHECK(ps2.iop_bus.read<u16>(0x1F900192) == 0xAABB);
}

TEST_CASE("IOP: a pad is digital at first, and reports held buttons as zero bits") {
    Pad pad;
    pad.set_button(Pad::Button::Cross, true);

    const std::array<u8, 5> command{0x01, 0x42, 0, 0, 0};
    std::array<u8, 5> reply{};
    pad.exchange(command, reply);

    CHECK(reply[0] == 0xFF);
    CHECK(reply[1] == 0x41);
    CHECK(reply[2] == 0x5A);
    CHECK(reply[3] == 0xFF);
    CHECK(reply[4] == 0xBF);
}

TEST_CASE("IOP: a pad only answers config commands in config mode") {
    Pad pad;
    std::array<u8, 9> reply{};

    // Outside config mode, it answers with its mode and nothing more, as a PS2's does.
    CHECK(pad.exchange(std::array<u8, 9>{0x01, 0x45, 0, 0x5A}, reply) == 2);
    CHECK(reply[1] == 0x41);
    CHECK(reply[2] == 0xFF);
    CHECK(reply[3] == 0xFF);

    pad.exchange(std::array<u8, 9>{0x01, 0x43, 0, 1}, reply);
    pad.exchange(std::array<u8, 9>{0x01, 0x45, 0, 0x5A}, reply);
    CHECK(reply[1] == 0xF3);
    CHECK(reply[3] == 3);
}

TEST_CASE("IOP: config mode can turn on analog and pressures") {
    Pad pad;
    std::array<u8, 21> reply{};

    pad.exchange(std::array<u8, 5>{0x01, 0x43, 0, 1}, std::span{reply}.first(5));
    pad.exchange(std::array<u8, 9>{0x01, 0x44, 0, 1}, std::span{reply}.first(9));
    pad.exchange(std::array<u8, 9>{0x01, 0x4F, 0, 0xFF}, std::span{reply}.first(9));
    pad.exchange(std::array<u8, 9>{0x01, 0x43, 0, 0}, std::span{reply}.first(9));

    pad.set_button(Pad::Button::Cross, true);
    pad.exchange(std::array<u8, 21>{0x01, 0x42}, reply);

    CHECK(reply[1] == 0x79);
    CHECK(reply[5] == 0x80);
    CHECK(reply[9 + 6] == 0xFF);
    CHECK(reply[9 + 7] == 0);
}

TEST_CASE("IOP: in config mode a pad answers PADMAN's 0x40 and 0x4D, which GT4 needs") {
    Pad pad;
    std::array<u8, 9> reply{};
    pad.exchange(std::array<u8, 9>{0x01, 0x43, 0, 1}, reply);

    pad.exchange(std::array<u8, 9>{0x01, 0x40, 0, 0x02}, reply);
    CHECK(reply[1] == 0xF3);
    CHECK(reply[2] == 0x5A);
    CHECK(reply[5] == 0x02);
    CHECK(reply[8] == 0x5A);

    pad.exchange(std::array<u8, 9>{0x01, 0x4D, 0, 0x00, 0x01, 0xFF, 0xFF, 0xFF, 0xFF}, reply);
    CHECK(reply[3] == 0xFF);
    CHECK(reply[8] == 0xFF);
}

TEST_CASE("IOP: SIO2 carries a poll to the pad and back through its FIFOs") {
    Ps2 ps2 = make_ps2();
    ps2.sio2.pad().set_button(Pad::Button::Start, true);

    ps2.iop_bus.write<u32>(sio2_send3, (5u << 18) | (5u << 8));
    for (const int byte : {0x01, 0x42, 0x00, 0x00, 0x00}) {
        ps2.iop_bus.write<u8>(0x1F808260, static_cast<u8>(byte));
    }
    ps2.iop_bus.write<u32>(sio2_ctrl, 1);
    ps2.machine.run_until(10'000 * ticks_per_ee_cycle);

    CHECK(ps2.iop_bus.read<u32>(sio2_recv1) == 0x1100);

    std::array<u32, 5> reply{};
    for (u32& byte : reply) {
        byte = ps2.sio2.read(sio2_fifo_out, 1).words[0];
    }
    CHECK(reply[0] == 0xFF);
    CHECK(reply[1] == 0x41);
    CHECK(reply[3] == 0xF7);
}

TEST_CASE("IOP: DMA moves SIO2 commands and replies") {
    SifRig rig;
    constexpr u32 d11_madr = 0x1F801540;
    constexpr u32 d11_bcr = 0x1F801544;
    constexpr u32 d11_chcr = 0x1F801548;
    constexpr u32 d12_madr = 0x1F801550;
    constexpr u32 d12_bcr = 0x1F801554;
    constexpr u32 d12_chcr = 0x1F801558;

    rig.ps2.iop_dmac.write(dpcr2, (1u << 19) | (1u << 23));
    rig.ps2.iop_bus.write<u32>(0x1000, 0x00004201);
    rig.ps2.iop_bus.write<u32>(sio2_send3, (4u << 18) | (4u << 8));

    rig.ps2.iop_dmac.write(d11_madr, 0x1000);
    rig.ps2.iop_dmac.write(d11_bcr, 0x00010001);
    rig.ps2.iop_dmac.write(d11_chcr, 1u << 24);
    rig.ps2.iop_dmac.write(d12_madr, 0x2000);
    rig.ps2.iop_dmac.write(d12_bcr, 0x00010001);
    rig.ps2.iop_dmac.write(d12_chcr, 1u << 24);
    rig.run();

    rig.ps2.iop_bus.write<u32>(sio2_ctrl, 1);
    rig.run();

    CHECK(rig.ps2.iop_bus.read<u8>(0x2000) == 0xFF);
    CHECK(rig.ps2.iop_bus.read<u8>(0x2001) == 0x41);
    CHECK((rig.ps2.iop_dmac.read(d12_chcr) & (1u << 24)) == 0);
}

TEST_CASE("IOP: an SIO2 start keeps its queued bytes despite the reset bits") {
    Ps2 ps2 = make_ps2();

    ps2.iop_bus.write<u32>(sio2_send3, (5u << 18) | (5u << 8));
    for (const int byte : {0x01, 0x42, 0x00, 0x00, 0x00}) {
        ps2.iop_bus.write<u8>(0x1F808260, static_cast<u8>(byte));
    }
    ps2.iop_bus.write<u32>(sio2_ctrl, 0x3BD);
    ps2.machine.run_until(10'000 * ticks_per_ee_cycle);

    CHECK(ps2.iop_bus.read<u32>(sio2_recv1) == 0x1100);
}

TEST_CASE("IOP: a jump to itself spends the slice at once") {
    Cpu cpu;

    cpu.bus.write<u32>(code_base, (0x02u << 26) | (code_base >> 2));
    cpu.bus.write<u32>(code_base + 4, nop);

    CHECK(cpu.interpreter.run(cpu.state, 1'000'000) == 1'000'000);
    CHECK(cpu.state.pc == code_base + 4);
}

TEST_CASE("IOP: a jump to itself over real work isn't skipped") {
    Cpu cpu;

    cpu.bus.write<u32>(code_base, (0x02u << 26) | (code_base >> 2));
    cpu.bus.write<u32>(code_base + 4, addiu(3, 3, 1));

    cpu.interpreter.run(cpu.state, 100);

    CHECK(cpu.state.gpr[3] == 50);
}

TEST_CASE("IOP: the CDVD certifies the boot") {
    Ps2 ps2 = make_ps2();

    ps2.iop_bus.write<u8>(cdvd_s_command, 0x1A);

    CHECK(ps2.iop_bus.read<u8>(cdvd_s_result) == 1);
}

TEST_CASE("IOP: the CDVD answers a later drive's commands as a SCPH-70011's did") {
    Ps2 ps2 = make_ps2();
    const auto answer = [&](u8 command) {
        ps2.iop_bus.write<u8>(cdvd_s_command, command);
        std::vector<u8> bytes;
        while ((ps2.iop_bus.read<u8>(cdvd_s_status) & 0x40) == 0 && bytes.size() < 32) {
            bytes.push_back(ps2.iop_bus.read<u8>(cdvd_s_result));
        }
        return bytes;
    };

    CHECK(answer(0x1E) == std::vector<u8>(5, 0));
    CHECK(answer(0x22) == std::vector<u8>{0, 0, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF});
    // The region's read is this length on the console, with its own text in it: zeros until the
    // drive is given its console's.
    CHECK(answer(0x36) == std::vector<u8>(15, 0));
    const std::array<u8, 15> region = {0,   2,   0, 'A', 'A', 'e',  'n', 'g',
                                       'A', 'U', 0, 0,   0,   0xFF, 0};
    ps2.cdvd.set_region(region);
    CHECK(answer(0x36) == std::vector<u8>(region.begin(), region.end()));
}

TEST_CASE("IOP: the CDVD gives the console's model name in two halves, as a SCPH-30001's did") {
    Ps2 ps2 = make_ps2();
    const auto half = [&](std::optional<u8> offset) {
        if (offset) {
            ps2.iop_bus.write<u8>(cdvd_s_status, *offset);
        }
        ps2.iop_bus.write<u8>(cdvd_s_command, 0x17);
        std::vector<u8> bytes;
        while ((ps2.iop_bus.read<u8>(cdvd_s_status) & 0x40) == 0 && bytes.size() < 32) {
            bytes.push_back(ps2.iop_bus.read<u8>(cdvd_s_result));
        }
        return bytes;
    };

    CHECK(half(0) == std::vector<u8>(9, 0));
    ps2.cdvd.set_model("SCPH-30001");
    CHECK(half(0) == std::vector<u8>{0, 'S', 'C', 'P', 'H', '-', '3', '0', '0'});
    CHECK(half(8) == std::vector<u8>{0, '0', '1', 0, 0, 0, 0, 0, 0});
    CHECK(half({}) == std::vector<u8>{0, 'S', 'C', 'P', 'H', '-', '3', '0', '0'});
}

TEST_CASE("IOP: the RTC follows guest time") {
    Ps2 ps2 = make_ps2();
    ps2.machine.run_until((294'912'000 * 2 + 1'000'000) * ticks_per_ee_cycle);

    ps2.iop_bus.write<u8>(cdvd_s_command, 0x08);

    CHECK(ps2.iop_bus.read<u8>(cdvd_s_result) == 0);
    CHECK(ps2.iop_bus.read<u8>(cdvd_s_result) == 2);
}

TEST_CASE("IOP: the RTC takes a set, goes on counting from it, and keeps a real calendar") {
    Ps2 ps2 = make_ps2();
    const auto clock = [&ps2] {
        ps2.iop_bus.write<u8>(cdvd_s_command, 0x08);
        std::vector<u8> bytes;
        for (int i = 0; i < 8; ++i) {
            bytes.push_back(ps2.iop_bus.read<u8>(cdvd_s_result));
        }
        return bytes;
    };
    const auto set = [&ps2](std::initializer_list<int> bytes) {
        for (const int byte : bytes) {
            ps2.iop_bus.write<u8>(cdvd_s_status, static_cast<u8>(byte)); // Its parameters go here
        }
        ps2.iop_bus.write<u8>(cdvd_s_command, 0x09);
        return ps2.iop_bus.read<u8>(cdvd_s_result);
    };

    CHECK(clock() == std::vector<u8>{0, 0, 0, 0, 0, 0x01, 0x01, 0x02});

    // 23:59:58 on the last day of a February in a leap year
    CHECK(set({0x58, 0x59, 0x23, 0, 0x29, 0x02, 0x24}) == 0);
    CHECK(clock() == std::vector<u8>{0, 0x58, 0x59, 0x23, 0, 0x29, 0x02, 0x24});
    ps2.machine.run_until(294'912'000ull * 3 * ticks_per_ee_cycle);
    CHECK(clock() == std::vector<u8>{0, 0x01, 0x00, 0x00, 0, 0x01, 0x03, 0x24});

    // A date there isn't leaves it
    CHECK(set({0, 0, 0, 0, 0x30, 0x02, 0x25}) == 0);
    CHECK(clock() == std::vector<u8>{0, 0x01, 0x00, 0x00, 0, 0x01, 0x03, 0x24});
}

TEST_CASE("IOP: RECV1 flags each command whose peripheral didn't answer") {
    Ps2 ps2 = make_ps2();

    ps2.iop_bus.write<u32>(sio2_send3, (2u << 18) | (2u << 8));
    ps2.iop_bus.write<u32>(sio2_send3 + 4, (2u << 18) | (2u << 8) | 1);
    for (const int byte : {0x01, 0x42, 0x01, 0x42}) {
        ps2.iop_bus.write<u8>(0x1F808260, static_cast<u8>(byte));
    }
    ps2.iop_bus.write<u32>(sio2_ctrl, 1);
    ps2.machine.run_until(10'000 * ticks_per_ee_cycle);

    CHECK(ps2.iop_bus.read<u32>(sio2_recv1) == 0x2D100);
}

TEST_CASE("IOP: a pad that stops answering before the transfer ends is flagged in RECV1") {
    Ps2 ps2 = make_ps2();

    // A digital pad answers a read with 5 bytes; a transfer of 9 runs past them, as a PS2 shows
    // (scripts/iop-probe), and the rest read 0xFF.
    ps2.iop_bus.write<u32>(sio2_send3, (9u << 18) | (9u << 8));
    for (const int byte : {0x01, 0x42, 0, 0, 0, 0, 0, 0, 0}) {
        ps2.iop_bus.write<u8>(0x1F808260, static_cast<u8>(byte));
    }
    ps2.iop_bus.write<u32>(sio2_ctrl, 1);
    ps2.machine.run_until(10'000 * ticks_per_ee_cycle);

    CHECK(ps2.iop_bus.read<u32>(sio2_recv1) == 0x1D100);
    std::vector<u8> reply;
    for (int i = 0; i < 9; ++i) {
        reply.push_back(static_cast<u8>(ps2.iop_bus.read<u32>(0x1F808264)));
    }
    CHECK(reply[1] == 0x41);
    CHECK(reply[2] == 0x5A);
    CHECK(reply[5] == 0xFF);
    CHECK(reply[8] == 0xFF);
}

TEST_CASE("IOP: CDVD config blocks read back in order") {
    Ps2 ps2 = make_ps2();
    const auto send_params = [&](std::initializer_list<int> bytes) {
        for (const int byte : bytes) {
            ps2.iop_bus.write<u8>(cdvd_s_status, static_cast<u8>(byte));
        }
    };

    send_params({1, 2, 2});
    ps2.iop_bus.write<u8>(cdvd_s_command, 0x40);
    send_params({0xAA, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15});
    ps2.iop_bus.write<u8>(cdvd_s_command, 0x42);
    send_params({0xBB, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15});
    ps2.iop_bus.write<u8>(cdvd_s_command, 0x42);

    send_params({0, 2, 2});
    ps2.iop_bus.write<u8>(cdvd_s_command, 0x40);
    ps2.iop_bus.write<u8>(cdvd_s_command, 0x41);
    CHECK(ps2.iop_bus.read<u8>(cdvd_s_result) == 0xAA);
    ps2.iop_bus.write<u8>(cdvd_s_command, 0x41);
    CHECK(ps2.iop_bus.read<u8>(cdvd_s_result) == 0xBB);
}

namespace {

constexpr u32 stub_table = 0x2000;
constexpr u32 stub_code = stub_table + 20;

// An import table for "ioman", with one linked stub that jumps to `target`.
void write_import_stub(Cpu& cpu, u32 index, u32 target) {
    cpu.bus.write<u32>(stub_table, 0x41E00000);
    cpu.bus.write<u8>(stub_table + 12, 'i');
    cpu.bus.write<u8>(stub_table + 13, 'o');
    cpu.bus.write<u8>(stub_table + 14, 'm');
    cpu.bus.write<u8>(stub_table + 15, 'a');
    cpu.bus.write<u8>(stub_table + 16, 'n');
    cpu.bus.write<u32>(stub_code, (0x02u << 26) | (target >> 2));
    cpu.bus.write<u32>(stub_code + 4, addiu(0, 0, index));
}

constexpr u32 jal(u32 target) {
    return (0x03u << 26) | (target >> 2);
}

} // namespace

TEST_CASE("IOP: an import hook can answer a call for the real function") {
    Cpu cpu;
    write_import_stub(cpu, 4, 0x3000);
    cpu.bus.write<u32>(0x3000, addiu(9, 0, 1)); // The real function
    std::string seen;
    u32 seen_index = 0;
    cpu.interpreter.set_import_hook([&](IopState& state, std::string_view module, u32 index) {
        seen = module;
        seen_index = index;
        state.gpr[2] = 42;
        return true;
    });

    cpu.run({jal(stub_code), nop, addiu(3, 2, 1), nop, nop, nop});

    CHECK(seen == "ioman");
    CHECK(seen_index == 4);
    CHECK(cpu.state.gpr[3] == 43);
    CHECK(cpu.state.gpr[9] == 0);
}

TEST_CASE("IOP: an import hook can pass a call through") {
    Cpu cpu;
    write_import_stub(cpu, 4, 0x3000);
    cpu.bus.write<u32>(0x3000, addiu(9, 0, 1));
    cpu.interpreter.set_import_hook([](IopState&, std::string_view, u32) { return false; });

    cpu.run({jal(stub_code), nop, nop, nop, nop, nop});

    CHECK(cpu.state.gpr[9] == 1);
}

TEST_CASE("IOP: host files serve reads and writes from a folder, and stay inside it") {
    const auto folder = std::filesystem::temp_directory_path() / "ps2emu_host_test";
    std::filesystem::create_directories(folder);
    std::ofstream{folder / "hello.txt"} << "abcdef";

    Cpu cpu;
    HostFiles host{cpu.bus, folder};
    const auto call = [&](u32 index, u32 a0, u32 a1 = 0, u32 a2 = 0) {
        cpu.state.gpr[4] = a0;
        cpu.state.gpr[5] = a1;
        cpu.state.gpr[6] = a2;
        CHECK(host.handle(cpu.state, "ioman", index));
        return static_cast<s32>(cpu.state.gpr[2]);
    };
    const auto put_name = [&](std::string_view name) {
        for (u32 i = 0; i <= name.size(); ++i) {
            cpu.bus.write<u8>(data_base + i, i < name.size() ? static_cast<u8>(name[i]) : u8{0});
        }
    };

    put_name("host:../hello.txt");
    CHECK(call(4, data_base) < 0);

    put_name("host:/../hello.txt");
    CHECK(call(4, data_base) < 0);

    put_name("host:/hello.txt");
    const s32 with_slash = call(4, data_base);
    REQUIRE(with_slash >= 0);
    CHECK(call(5, static_cast<u32>(with_slash)) == 0);

    put_name("host:hello.txt");
    const s32 file = call(4, data_base, 1); // O_RDONLY
    REQUIRE(file >= 0);

    CHECK(call(8, static_cast<u32>(file), 0, 2) == 6);
    CHECK(call(8, static_cast<u32>(file), 2, 0) == 2);
    CHECK(call(6, static_cast<u32>(file), data_base + 0x100, 100) == 4);
    CHECK(cpu.bus.read<u8>(data_base + 0x100) == 'c');
    CHECK(call(5, static_cast<u32>(file)) == 0);

    // The same memory by its kernel-segment addresses, as code running there passes them.
    const s32 by_kseg0 = call(4, 0x80000000 | data_base, 1);
    REQUIRE(by_kseg0 >= 0);
    CHECK(call(6, static_cast<u32>(by_kseg0), 0xA0000000 | (data_base + 0x180), 2) == 2);
    CHECK(cpu.bus.read<u8>(data_base + 0x180) == 'a');
    CHECK(call(5, static_cast<u32>(by_kseg0)) == 0);

    // Writing makes the file, or empties one that's there.
    put_name("host:answer.bin");
    const s32 answer = call(4, data_base, 0x602); // O_WRONLY | O_CREAT | O_TRUNC
    REQUIRE(answer >= 0);
    cpu.bus.write<u8>(data_base + 0x200, 'x');
    cpu.bus.write<u8>(data_base + 0x201, 'y');
    CHECK(call(7, static_cast<u32>(answer), data_base + 0x200, 2) == 2);
    CHECK(call(5, static_cast<u32>(answer)) == 0);
    std::ifstream written{folder / "answer.bin"};
    CHECK(std::string{std::istreambuf_iterator<char>{written}, {}} == "xy");

    put_name("rom0:OSDSYS");
    cpu.state.gpr[4] = data_base;
    CHECK_FALSE(host.handle(cpu.state, "ioman", 4));

    std::filesystem::remove_all(folder);
}

namespace {

constexpr u32 cdvd_n_params = 0x1F402005;
constexpr u32 cdvd_drive_status = 0x1F40200A;
constexpr u32 cdvd_disc_type = 0x1F40200F;

void fill_sector_with_number(u32 sector, std::span<u8> out) {
    std::ranges::fill(out, static_cast<u8>(sector));
}

// Long enough for a DVD read across the whole disc: a seek takes up to about 200 ms.
constexpr Tick dvd_read_wait = 300 * 294'912 * ticks_per_ee_cycle;

void send_read(Ps2& ps2, u8 command, u32 sector, u32 count) {
    for (u32 i = 0; i < 4; ++i) {
        ps2.iop_bus.write<u8>(cdvd_n_params, static_cast<u8>(sector >> (i * 8)));
    }
    for (u32 i = 0; i < 4; ++i) {
        ps2.iop_bus.write<u8>(cdvd_n_params, static_cast<u8>(count >> (i * 8)));
    }
    ps2.iop_bus.write<u8>(cdvd_n_command, command);
}

} // namespace

TEST_CASE("IOP: the drive reports the disc in it") {
    Ps2 ps2 = make_ps2();

    CHECK(ps2.iop_bus.read<u8>(cdvd_disc_type) == 0);

    ps2.cdvd.insert_disc(Cdvd::DiscType::Ps2Dvd, fill_sector_with_number);

    CHECK(ps2.iop_bus.read<u8>(cdvd_disc_type) == 0x14);
    CHECK(ps2.iop_bus.read<u8>(cdvd_drive_status) != 0);
}

TEST_CASE("IOP: no disc means no key") {
    constexpr u32 cdvd_key_flag = 0x1F402038;

    Ps2 ps2 = make_ps2();
    ps2.iop_bus.write<u8>(0x1F402004, 0x0C);

    CHECK(ps2.iop_bus.read<u8>(cdvd_key_flag) == 0);
}

TEST_CASE("IOP: a table of contents arrives over DMA, then interrupts") {
    Ps2 ps2 = make_ps2();
    ps2.cdvd.insert_disc(Cdvd::DiscType::Ps2Dvd, fill_sector_with_number);

    ps2.iop_bus.write<u8>(0x1F402004, 0x09);
    ps2.machine.run_until(1'000'000 * ticks_per_ee_cycle);

    u32 bytes = 0;
    while (ps2.cdvd.data_ready()) {
        ps2.cdvd.read_data();
        ++bytes;
    }

    CHECK(bytes == 2064);
    CHECK((ps2.iop_intc.read(IopIntc::stat_address) & (1u << IopIntc::cdvd)) != 0);
}

TEST_CASE("the EE can read the disc type too") {
    Ps2 ps2 = make_ps2();
    ps2.cdvd.insert_disc(Cdvd::DiscType::Ps2Cd, fill_sector_with_number);

    CHECK(ps2.bus.read<u8>(cdvd_disc_type) == 0x12);
}

TEST_CASE("IOP: a CD read gives the sectors asked for, then interrupts") {
    Ps2 ps2 = make_ps2();
    ps2.cdvd.insert_disc(Cdvd::DiscType::Ps2Cd, fill_sector_with_number);

    send_read(ps2, 0x06, 7, 2);
    ps2.machine.run_until(1'000'000 * ticks_per_ee_cycle);

    REQUIRE(ps2.cdvd.data_ready());
    CHECK(ps2.cdvd.read_data() == 7);
    for (u32 i = 1; i < 2048; ++i) {
        ps2.cdvd.read_data();
    }
    CHECK(ps2.cdvd.read_data() == 8);
    for (u32 i = 1; i < 2048; ++i) {
        ps2.cdvd.read_data();
    }

    CHECK_FALSE(ps2.cdvd.data_ready());
    CHECK((ps2.iop_intc.read(IopIntc::stat_address) & (1u << IopIntc::cdvd)) != 0);
}

TEST_CASE("IOP: a DVD read puts each sector between its header and trailer") {
    Ps2 ps2 = make_ps2();
    ps2.cdvd.insert_disc(Cdvd::DiscType::Ps2Dvd, fill_sector_with_number);

    send_read(ps2, 0x08, 5, 1);
    ps2.machine.run_until(dvd_read_wait);

    REQUIRE(ps2.cdvd.data_ready());
    std::vector<u8> bytes;
    while (ps2.cdvd.data_ready()) {
        bytes.push_back(ps2.cdvd.read_data());
    }

    REQUIRE(bytes.size() == 2064);
    CHECK(bytes[1] == 0x03);
    CHECK(bytes[3] == 5);
    CHECK(bytes[12] == 5);
    CHECK(bytes[2059] == 5);
}

namespace {

// Everything a command leaves for the DMA channel.
std::vector<u8> drain(Ps2& ps2) {
    ps2.machine.run_until(ps2.machine.latest_time() + dvd_read_wait);
    std::vector<u8> bytes;
    while (ps2.cdvd.data_ready()) {
        bytes.push_back(ps2.cdvd.read_data());
    }
    return bytes;
}

} // namespace

TEST_CASE("IOP: a CD's table of contents lists its tracks, as PCSX2 lays it out") {
    Ps2 ps2 = make_ps2();
    // A mode 2 data track, then an audio track starting at sector 1000.
    DiscLayout layout;
    layout.sectors = 4500;
    layout.tracks = {{.number = 1, .audio = false, .mode = 2, .start = 0},
                     {.number = 2, .audio = true, .mode = 1, .start = 1000}};
    ps2.cdvd.insert_disc(Cdvd::DiscType::Ps2Cd, fill_sector_with_number, layout);

    ps2.iop_bus.write<u8>(0x1F402004, 0x09);
    const std::vector<u8> toc = drain(ps2);

    REQUIRE(toc.size() == 1024);
    CHECK(toc[2] == 0xA0);
    CHECK(toc[7] == 0x01); // The first track
    CHECK(toc[12] == 0xA1);
    CHECK(toc[17] == 0x02); // The last
    CHECK(toc[22] == 0xA2);
    // The lead-out at sector 4500, 4650 frames in: 01:02:00.
    CHECK(toc[27] == 0x01);
    CHECK(toc[28] == 0x02);
    CHECK(toc[29] == 0x00);
    CHECK(toc[40] == 0x61); // Track 1, mode 2 data, at 00:02:00
    CHECK(toc[42] == 0x01);
    CHECK(toc[48] == 0x02);
    CHECK(toc[50] == 0x01); // Track 2, audio, at sector 1000: 1150 frames, 00:15:25
    CHECK(toc[52] == 0x02);
    CHECK(toc[58] == 0x15);
    CHECK(toc[59] == 0x25);
}

TEST_CASE("IOP: a DVD's table of contents gives the end of its first layer") {
    for (const bool dual : {false, true}) {
        Ps2 ps2 = make_ps2();
        DiscLayout layout;
        layout.sectors = 2'000'000;
        if (dual) {
            layout.layer1_start = 1'200'000;
        }
        ps2.cdvd.insert_disc(Cdvd::DiscType::Ps2Dvd, fill_sector_with_number, layout);

        ps2.iop_bus.write<u8>(0x1F402004, 0x09);
        const std::vector<u8> toc = drain(ps2);

        REQUIRE(toc.size() == 2064);
        CHECK(toc[0] == (dual ? 0x24 : 0x04));
        CHECK(toc[14] == (dual ? 0x21 : 0x01));
        const u32 last =
            (u32{toc[20]} << 24) | (u32{toc[21]} << 16) | (u32{toc[22]} << 8) | toc[23];
        CHECK(last == (dual ? 1'200'000u : 2'000'000u) + 0x30000 - 1);
    }
}

TEST_CASE("IOP: a dual-layer DVD numbers its second layer's sectors again") {
    Ps2 ps2 = make_ps2();
    DiscLayout layout;
    layout.sectors = 2'000'000;
    layout.layer1_start = 1'200'000;
    ps2.cdvd.insert_disc(Cdvd::DiscType::Ps2Dvd, fill_sector_with_number, layout);

    send_read(ps2, 0x08, 1'200'005, 1);
    const std::vector<u8> bytes = drain(ps2);

    REQUIRE(bytes.size() == 2064);
    CHECK(bytes[0] == 0x21);
    CHECK(bytes[1] == 0x03);
    CHECK(bytes[2] == 0x00);
    CHECK(bytes[3] == 0x05);
}

TEST_CASE("IOP: a CD read can ask for more of each sector than its data") {
    for (const u8 mode : {u8{1}, u8{2}}) {
        Ps2 ps2 = make_ps2();
        ps2.cdvd.insert_disc(Cdvd::DiscType::Ps2Cd, fill_sector_with_number);

        // Retries, spindle and then the sector size, after the sector and count.
        for (u32 i = 0; i < 4; ++i) {
            ps2.iop_bus.write<u8>(cdvd_n_params, static_cast<u8>(16 >> (i * 8)));
        }
        for (u32 i = 0; i < 4; ++i) {
            ps2.iop_bus.write<u8>(cdvd_n_params, static_cast<u8>(1 >> (i * 8)));
        }
        ps2.iop_bus.write<u8>(cdvd_n_params, 0);
        ps2.iop_bus.write<u8>(cdvd_n_params, 0);
        ps2.iop_bus.write<u8>(cdvd_n_params, mode);
        ps2.iop_bus.write<u8>(cdvd_n_command, 0x06);
        const std::vector<u8> bytes = drain(ps2);

        if (mode == 1) {
            // Past the subheader: the data, then the error codes.
            REQUIRE(bytes.size() == 2328);
            CHECK(bytes[0] == 16);
            CHECK(bytes[2047] == 16);
        } else {
            // From the header: 00:02:16, mode 2, then the subheader and data.
            REQUIRE(bytes.size() == 2340);
            CHECK(bytes[0] == 0x00);
            CHECK(bytes[1] == 0x02);
            CHECK(bytes[2] == 0x16);
            CHECK(bytes[3] == 2);
            CHECK(bytes[12] == 16);
        }
    }
}

TEST_CASE("a DMA channel's registers can be written a halfword at a time") {
    Scheduler scheduler;
    Bus bus;
    IopDmac dmac{scheduler, bus};
    constexpr u32 bcr = 0x1F8010C4;

    dmac.write(bcr, 16, 0x0000FFFF);
    dmac.write(bcr, 48u << 16, 0xFFFF0000);

    CHECK(dmac.read(bcr) == ((48u << 16) | 16));
}

TEST_CASE("the sound channels move data to their core, and finish") {
    Scheduler scheduler;
    Memory ram{0x1000};
    Bus bus;
    bus.map_memory(0, ram, Bus::Access::ReadWrite);
    IopDmac dmac{scheduler, bus};
    std::vector<u16> received;
    int finished = 0;

    dmac.spu2_auto_dma = [](u32) { return false; };
    dmac.spu2_ready = [](u32) { return true; };
    dmac.spu2_write = [&](u32 core, u16 value) {
        CHECK(core == 0);
        received.push_back(value);
    };
    dmac.spu2_read = [](u32) -> u16 { return 0; };
    dmac.spu2_finished = [&](u32) { ++finished; };

    bus.write<u16>(0x100, 0x1234);
    bus.write<u16>(0x102, 0x5678);

    dmac.write(0x1F801578, 1);
    dmac.write(0x1F8010F0, 0x08 << 16);
    dmac.write(0x1F8010C0, 0x100);
    dmac.write(0x1F8010C4, (1u << 16) | 1);
    dmac.write(0x1F8010C8, 0x01000201);

    scheduler.run_until(1000 * ticks_per_iop_cycle);

    CHECK(received == std::vector<u16>{0x1234, 0x5678});
    CHECK(finished == 1);
}

TEST_CASE("the block after the last DMA channel reads as zero, and ignores writes") {
    Scheduler scheduler;
    Bus bus;
    IopDmac dmac{scheduler, bus};
    constexpr u32 past_last_channel = 0x1F801560;
    constexpr u32 dpcr2 = 0x1F801570;

    const u32 priorities = dmac.read(dpcr2);

    // A newer sifman won't start SIF0 unless this reads as zero.
    CHECK(dmac.read(past_last_channel) == 0);

    dmac.write(past_last_channel, 0xFFFFFFFF);
    dmac.write(past_last_channel + 8, 0xFFFFFFFF);

    CHECK(dmac.read(past_last_channel) == 0);
    CHECK(dmac.read(dpcr2) == priorities);
}

TEST_CASE("IOP: an analog pad reports its sticks, right then left") {
    Pad pad;
    pad.set_stick(Pad::Stick::Right, 1, 2);
    pad.set_stick(Pad::Stick::Left, 3, 4);

    // Lock analog mode through config mode, as a game does.
    const auto exchange = [&pad](std::vector<u8> command) {
        std::vector<u8> reply(command.size());
        pad.exchange(command, reply);
        return reply;
    };
    exchange({0x01, 0x43, 0, 1, 0});
    exchange({0x01, 0x44, 0, 1, 3, 0, 0, 0, 0});
    exchange({0x01, 0x43, 0, 0, 0});

    const auto reply = exchange({0x01, 0x42, 0, 0, 0, 0, 0, 0, 0});

    CHECK(reply[1] == 0x73);
    CHECK(reply[5] == 1);
    CHECK(reply[6] == 2);
    CHECK(reply[7] == 3);
    CHECK(reply[8] == 4);
}
