#include "bus/bus.h"
#include "common/log.h"

#include <catch2/catch_test_macros.hpp>
#include <vector>

namespace {

// Silences the expected warnings from bad accesses.
struct QuietLog {
    QuietLog() { logging::set_level(logging::Level::Off); }
    ~QuietLog() { logging::set_level(logging::Level::Info); }
};

class FakeDevice : public IoDevice {
public:
    struct Access {
        u32 address;
        unsigned bytes;
        u64 value;

        bool operator==(const Access&) const = default;
    };

    u128 read(u32, unsigned) override {
        u128 value{};
        value.dwords = {0x1122334455667788, 0x99AABBCCDDEEFF00};
        return value;
    }

    void write(u32 address, unsigned bytes, u128 value) override {
        writes.push_back({address, bytes, value.dwords[0]});
    }

    std::vector<Access> writes;
};

} // namespace

TEST_CASE("memory is little-endian at every width") {
    Bus bus;
    Memory ram{Bus::page_size};
    bus.map_memory(0, ram, Bus::Access::ReadWrite);

    bus.write<u32>(0, 0x11223344);

    CHECK(bus.read<u8>(0) == 0x44);
    CHECK(bus.read<u16>(2) == 0x1122);
    CHECK(bus.read<u32>(0) == 0x11223344);
}

TEST_CASE("memory holds quadwords") {
    Bus bus;
    Memory ram{Bus::page_size};
    bus.map_memory(0, ram, Bus::Access::ReadWrite);

    u128 value{};
    value.dwords = {1, 2};
    bus.write<u128>(16, value);

    CHECK(bus.read<u128>(16).dwords[1] == 2);
    CHECK(bus.read<u64>(24) == 2);
}

TEST_CASE("memory spans pages at its mapped base") {
    Bus bus;
    Memory ram{3 * Bus::page_size};
    bus.map_memory(0x10000000, ram, Bus::Access::ReadWrite);

    bus.write<u32>(0x10002FFC, 0xABCD1234);

    CHECK(ram.bytes()[2 * Bus::page_size + 0xFFC] == 0x34);
    CHECK(bus.read<u32>(0x10002FFC) == 0xABCD1234);
}

TEST_CASE("read-only memory ignores writes") {
    QuietLog quiet;
    Bus bus;
    Memory rom{Bus::page_size};
    rom.bytes()[0] = 0x5A;
    bus.map_memory(0x1FC00000, rom, Bus::Access::ReadOnly);

    CHECK_FALSE(bus.writable(0x1FC00000));

    bus.write<u8>(0x1FC00000, 0xFF);

    CHECK(bus.read<u8>(0x1FC00000) == 0x5A);
}

TEST_CASE("unmapped addresses read as zero and ignore writes") {
    QuietLog quiet;
    Bus bus;

    CHECK_FALSE(bus.writable(0x04000000));
    CHECK(bus.read<u32>(0x04000000) == 0);
    bus.write<u32>(0x04000000, 1);
    CHECK(bus.read<u32>(0x04000000) == 0);
}

TEST_CASE("devices receive physical addresses and widths") {
    Bus bus;
    FakeDevice device;
    bus.map_device(0x10000000, Bus::page_size, device);

    bus.write<u32>(0x10000010, 7);

    CHECK(device.writes == std::vector<FakeDevice::Access>{{0x10000010, 4, 7}});
    CHECK(bus.read<u16>(0x10000020) == 0x7788);
    CHECK(bus.read<u128>(0x10000030).dwords[1] == 0x99AABBCCDDEEFF00);
}
