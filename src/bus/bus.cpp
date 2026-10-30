#include "bus/bus.h"

#include "common/log.h"

#include <cassert>

namespace {

constexpr std::size_t page_count = std::size_t{1} << 20;

} // namespace

Bus::Bus() : pages_(page_count) {}

void Bus::map_memory(u32 base, Memory& memory, Access access) {
    assert(base % page_size == 0 && memory.size() % page_size == 0);

    u8* host = memory.bytes().data();
    for (std::size_t offset = 0; offset < memory.size(); offset += page_size) {
        Page& entry = pages_[(base + offset) / page_size];
        entry = {.read = host + offset,
                 .write = access == Access::ReadWrite ? host + offset : nullptr,
                 .device = nullptr};
    }
}

void Bus::map_device(u32 base, u32 size, IoDevice& device) {
    assert(base % page_size == 0 && size % page_size == 0);

    for (std::size_t offset = 0; offset < size; offset += page_size) {
        pages_[(base + offset) / page_size] = {.device = &device};
    }
}

u128 Bus::read_slow(u32 address, unsigned bytes) {
    if (IoDevice* device = page(address).device) {
        return device->read(address, bytes);
    }

    logging::warn("bus", "unmapped {}-byte read at {:#010x}", bytes, address);
    return u128{};
}

void Bus::write_slow(u32 address, unsigned bytes, u128 value) {
    if (IoDevice* device = page(address).device) {
        device->write(address, bytes, value);
        return;
    }

    logging::warn("bus", "dropped {}-byte write to {:#010x}", bytes, address);
}
