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

    std::ranges::copy(bios, rom.bytes().begin());

    bus.map_memory(0, ram, Bus::Access::ReadWrite);
    bus.map_memory(ps2_rom_base, rom, Bus::Access::ReadOnly);

    return Ps2{.machine = m.build(), .bus = bus, .ram = ram, .ee = ee};
}
