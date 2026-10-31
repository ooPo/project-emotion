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
    auto& ee = m.add<Ee>(std::make_unique<EeInterpreter>(bus));
    auto& intc = m.add<EeIntc>();
    auto& timers = m.add<EeTimers>();
    auto& system_registers = m.add<EeSystemRegisters>(intc);

    std::ranges::copy(bios, rom.bytes().begin());

    bus.map_memory(0, ram, Bus::Access::ReadWrite);
    bus.map_memory(ps2_rom_base, rom, Bus::Access::ReadOnly);
    bus.map_device(EeTimers::base_address, EeTimers::mapped_size, timers);
    bus.map_device(EeSystemRegisters::base_address, EeSystemRegisters::mapped_size,
                   system_registers);

    bus.before_device_access = [&ee] { ee.catch_up(); };
    bus.after_device_access = [&ee] { ee.update_budget(); };
    timers.on_interrupt = [&intc](u32 timer) { intc.raise(EeIntc::timer0 + timer); };
    intc.on_int0 = [&ee](bool asserted) { ee.set_interrupt_line(cop0::cause_ip2, asserted); };

    return Ps2{
        .machine = m.build(), .bus = bus, .ram = ram, .ee = ee, .intc = intc, .timers = timers};
}
