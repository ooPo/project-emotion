#include "machine/ps2.h"

#include "ee/ee_interpreter.h"

#include <algorithm>
#include <cassert>
#include <memory>

Ps2 make_ps2(std::span<const u8> bios) {
    assert(bios.size() <= ps2_rom_size);

    MachineBuilder m;
    auto& bus = m.add<Bus>();
    auto& ram = m.add<Memory>(ps2_ram_size);
    auto& rom = m.add<Memory>(ps2_rom_size);
    auto& vector_units = m.add<VectorUnits>();
    auto& ee = m.add<Ee>(std::make_unique<EeInterpreter>(bus, &vector_units));
    auto& intc = m.add<EeIntc>();
    auto& timers = m.add<EeTimers>();
    auto& sif = m.add<Sif>();
    auto& system_registers = m.add<EeSystemRegisters>(intc, sif);
    auto& iop_bus = m.add<Bus>();
    auto& iop_ram = m.add<Memory>(ps2_iop_ram_size);
    auto& iop = m.add<Iop>(iop_bus);
    auto& sif_port = m.add<SifIopPort>(sif);
    auto& boot_status = m.add<EeBootStatusRegisters>();
    auto& dmac = m.add<EeDmac>(bus, std::span<u8>{ee.state().scratchpad});
    auto& gif = m.add<Gif>();
    auto& gs = m.add<Gs>();

    m.connect(dmac.gif_output, gif.paths[Gif::path3], "gif.path3", Gif::fifo_capacity);
    m.share_input(gif.fifo_output, gif.paths[Gif::path3]);
    gif.attach();

    std::ranges::copy(bios, rom.bytes().begin());

    bus.map_memory(0, ram, Bus::Access::ReadWrite);
    bus.map_memory(ps2_rom_base, rom, Bus::Access::ReadOnly);
    vector_units.map(bus);
    bus.map_memory(ps2_iop_ram_on_ee, iop_ram, Bus::Access::ReadWrite);

    iop_bus.map_memory(0, iop_ram, Bus::Access::ReadWrite);
    iop_bus.map_memory(ps2_rom_base, rom, Bus::Access::ReadOnly);
    iop_bus.map_device(Sif::iop_base, Bus::page_size, sif_port);
    iop_bus.before_device_access = [&iop] { iop.catch_up(); };
    iop_bus.after_device_access = [&iop] { iop.update_budget(); };
    bus.map_device(EeTimers::base_address, EeTimers::mapped_size, timers);
    bus.map_device(EeBootStatusRegisters::base_address, EeBootStatusRegisters::mapped_size,
                   boot_status);
    bus.map_device(Gif::register_address, Bus::page_size, gif);
    bus.map_device(Gif::fifo_address, Bus::page_size, gif);
    bus.map_device(EeDmac::base_address, EeDmac::mapped_size, dmac);
    bus.map_device(Gs::base_address, Gs::mapped_size, gs);
    bus.map_device(EeSystemRegisters::base_address, EeSystemRegisters::mapped_size,
                   system_registers);

    bus.before_device_access = [&ee] { ee.catch_up(); };
    bus.after_device_access = [&ee] { ee.update_budget(); };
    timers.on_interrupt = [&intc](u32 timer) { intc.raise(EeIntc::timer0 + timer); };
    intc.on_int0 = [&ee](bool asserted) { ee.set_interrupt_line(cop0::cause_ip2, asserted); };
    dmac.on_int1 = [&ee](bool asserted) { ee.set_interrupt_line(cop0::cause_ip3, asserted); };
    dmac.on_condition = [&ee](bool condition) { ee.set_cp0_condition(condition); };
    gif.on_gs_write = [&gs](u8 address, u64 value) { gs.write_register(address, value); };
    gif.on_gs_read = [&gs] { return gs.read_hwreg(); };
    gs.on_interrupt = [&intc] { intc.raise(EeIntc::gs); };
    gs.on_hblank = [&timers](bool high) { timers.set_gate(EeTimers::Gate::HBlank, high); };
    gs.on_vblank = [&intc, &timers](bool high) {
        intc.raise(high ? EeIntc::vblank_start : EeIntc::vblank_end);
        timers.set_gate(EeTimers::Gate::VBlank, high);
    };
    dmac.publish_signals();

    return Ps2{
        .machine = m.build(),
        .bus = bus,
        .ram = ram,
        .ee = ee,
        .intc = intc,
        .timers = timers,
        .dmac = dmac,
        .gif = gif,
        .gs = gs,
        .vector_units = vector_units,
        .iop_bus = iop_bus,
        .iop = iop,
    };
}
