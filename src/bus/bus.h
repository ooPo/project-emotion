#pragma once

#include "common/log.h"
#include "common/state_archive.h"
#include "common/types.h"

#include <cassert>
#include <cstddef>
#include <cstring>
#include <functional>
#include <span>
#include <vector>

// Host storage for a block of guest memory.
class Memory {
public:
    void serialize(StateArchive& archive) { archive(bytes_); }

    explicit Memory(std::size_t size) : bytes_(size) {}

    std::span<u8> bytes() { return bytes_; }
    std::size_t size() const { return bytes_.size(); }

private:
    std::vector<u8> bytes_;
};

// A device with registers on the bus. `address` is physical, and `bytes` is the access width.
class IoDevice {
public:
    virtual ~IoDevice() = default;

    virtual u128 read(u32 address, unsigned bytes) = 0;
    virtual void write(u32 address, unsigned bytes, u128 value) = 0;

    // When a read of `address` would next answer differently with only time passing, in ticks,
    // as a timer's count does; `never` if only an event or a write changes it. A loop polling
    // it can be skipped up to then (EePollSkip).
    static constexpr u64 never = ~u64{0};
    virtual u64 next_change(u32 /*address*/) const { return never; }
};

// Memory reached as a device, for a bus that can't share it directly, such as one in another
// domain.
class MemoryPort : public IoDevice {
public:
    MemoryPort(Memory& memory, u32 base) : memory_{memory}, base_{base} {}

    u128 read(u32 address, unsigned bytes) override {
        u128 value{};
        std::memcpy(&value, memory_.bytes().data() + offset(address), bytes);
        return value;
    }
    void write(u32 address, unsigned bytes, u128 value) override {
        std::memcpy(memory_.bytes().data() + offset(address), &value, bytes);
    }

private:
    std::size_t offset(u32 address) const { return (address - base_) % memory_.size(); }

    Memory& memory_;
    u32 base_;
};

// The physical address space. Each page leads to host memory, a device or nothing, so an access
// to memory costs one table lookup. Unmapped reads return zero, and unmapped or read-only writes
// are dropped, with one warning for each address.
class Bus {
public:
    enum class Access { ReadOnly, ReadWrite };

    static constexpr u32 page_size = 4096;

    Bus();

    // Bases and sizes must be page-aligned, and memory must outlive the bus.
    void map_memory(u32 base, Memory& memory, Access access);
    void map_device(u32 base, u32 size, IoDevice& device);

    bool writable(u32 address) const {
        return page(address).write != nullptr || page(address).watched != nullptr;
    }

    // Whether anything is at `address`: memory or a device.
    bool mapped(u32 address) const {
        return page(address).read != nullptr || page(address).device != nullptr;
    }

    // IoDevice::next_change() for the device at `address`, or never for memory or nothing.
    u64 next_change(u32 address) const {
        const IoDevice* device = page(address).device;
        return device != nullptr ? device->next_change(address) : IoDevice::never;
    }

    // Host memory behind an address, for reading, or nullptr for a device or nothing.
    const u8* host(u32 address) const {
        const Page& entry = page(address);
        return entry.read != nullptr ? entry.read + offset_in_page(address) : nullptr;
    }
    // The same for a JIT, which reads through a pointer it also keeps for writing.
    u8* host_for_read(u32 address) const { return const_cast<u8*>(host(address)); }
    // Host memory that a write can go straight to: not a device, read-only or watched.
    u8* host_for_write(u32 address) const {
        const Page& entry = page(address);
        return entry.write != nullptr ? entry.write + offset_in_page(address) : nullptr;
    }

    // Sends writes to the memory page holding `address` through `on_watched_write` first, until
    // unwatched. A JIT uses this to notice code it compiled being overwritten.
    void watch(u32 address);
    void unwatch(u32 address);
    std::function<void(u32 address, unsigned bytes)> on_watched_write;

    // These surround every device access, which is the one place a CPU must catch up to guest
    // time, and where it learns of any event the device scheduled.
    std::function<void()> before_device_access;
    std::function<void()> after_device_access;

    // Accesses must be aligned to their own size, which the CPU checks before reaching the bus.
    template <class T> T read(u32 address) {
        assert(address % sizeof(T) == 0);

        T value;
        if (const u8* host = page(address).read) {
            std::memcpy(&value, host + offset_in_page(address), sizeof(T));
        } else {
            const u128 wide = read_slow(address, sizeof(T));
            std::memcpy(&value, &wide, sizeof(T));
        }
        return value;
    }

    template <class T> void write(u32 address, T value) {
        assert(address % sizeof(T) == 0);

        if (u8* host = page(address).write) {
            std::memcpy(host + offset_in_page(address), &value, sizeof(T));
        } else {
            u128 wide{};
            std::memcpy(&wide, &value, sizeof(T));
            write_slow(address, sizeof(T), wide);
        }
    }

private:
    struct Page {
        const u8* read = nullptr;
        u8* write = nullptr;
        IoDevice* device = nullptr;
        u8* watched = nullptr; // Where writes go while the page is watched
    };

    const Page& page(u32 address) const { return pages_[address / page_size]; }
    Page& page(u32 address) { return pages_[address / page_size]; }
    static u32 offset_in_page(u32 address) { return address % page_size; }

    void notify(const std::function<void()>& hook) {
        if (hook) {
            hook();
        }
    }

    u128 read_slow(u32 address, unsigned bytes);
    void write_slow(u32 address, unsigned bytes, u128 value);

    std::vector<Page> pages_;
    logging::FirstSeen warned_reads_;
    logging::FirstSeen warned_writes_;
};
