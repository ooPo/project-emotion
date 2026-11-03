#include "bus/bus.h"

#include "common/log.h"

#include <cassert>
#include <cstring>
#include <utility>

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
        notify(before_device_access);
        const u128 value = device->read(address, bytes);
        notify(after_device_access);
        logging::trace("bus", "read{} {:#010x} = {:#x}", bytes * 8, address, value.dwords[0]);
        return value;
    }

    logging::trace("bus", "read{} {:#010x} unmapped", bytes * 8, address);
    if (warned_reads_(address)) {
        logging::warn("bus", "unmapped {}-byte read at {:#010x}", bytes, address);
    }
    return u128{};
}

void Bus::watch(u32 address) {
    Page& entry = page(address);
    if (entry.write != nullptr) {
        entry.watched = std::exchange(entry.write, nullptr);
    }
}

void Bus::unwatch(u32 address) {
    Page& entry = page(address);
    if (entry.watched != nullptr) {
        entry.write = std::exchange(entry.watched, nullptr);
    }
}

void Bus::write_slow(u32 address, unsigned bytes, u128 value) {
    logging::trace("bus", "write{} {:#010x} = {:#x}", bytes * 8, address, value.dwords[0]);

    if (u8* host = page(address).watched) {
        if (on_watched_write) {
            on_watched_write(address, bytes);
        }
        std::memcpy(host + offset_in_page(address), &value, bytes);
        return;
    }

    if (IoDevice* device = page(address).device) {
        notify(before_device_access);
        device->write(address, bytes, value);
        notify(after_device_access);
        return;
    }

    if (warned_writes_(address)) {
        logging::warn("bus", "dropped {}-byte write to {:#010x}", bytes, address);
    }
}
