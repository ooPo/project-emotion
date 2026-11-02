#include "ipu/ipu.h"

#include "ipu/ipu_bitstream.h"
#include "machine/ps2.h"

#include <catch2/catch_test_macros.hpp>
#include <cstring>
#include <span>
#include <vector>

namespace {

constexpr u32 reg_command = Ipu::register_address;
constexpr u32 reg_control = Ipu::register_address + 0x10;
constexpr u32 reg_top = Ipu::register_address + 0x30;
constexpr u32 reg_input_fifo = Ipu::fifo_address + 0x10;

constexpr u32 d_ctrl = 0x1000E000;
constexpr u32 channel_from = 0x1000B000;
constexpr u32 channel_to = 0x1000B400;
constexpr u32 chcr_from_memory = 0x101;
constexpr u32 chcr_to_memory = 0x100;

constexpr u32 op_bclr = 0u << 28;
constexpr u32 op_fdec = 4u << 28;
constexpr u32 op_setiq = 5u << 28;
constexpr u32 op_csc = 7u << 28;
constexpr u32 op_setth = 9u << 28;

u128 quadword_of(std::span<const u8> bytes) {
    u128 value{};
    std::memcpy(&value, bytes.data(), sizeof(value));
    return value;
}

struct Rig {
    Ps2 ps2 = make_ps2();

    void command(u32 value) { ps2.bus.write<u32>(reg_command, value); }
    u64 result() { return ps2.bus.read<u64>(reg_command); }

    void feed(std::span<const u8> bytes) {
        for (std::size_t i = 0; i < bytes.size(); i += 16) {
            ps2.bus.write<u128>(reg_input_fifo, quadword_of(bytes.subspan(i, 16)));
        }
    }

    void run(u64 cycles) {
        ps2.machine.run_until(ps2.machine.scheduler().now() + cycles * ticks_per_ee_cycle);
    }
};

} // namespace

TEST_CASE("the bitstream reads most significant bits first, in byte order") {
    IpuBitstream stream;
    std::array<u8, 16> bytes{0xAB, 0xCD, 0xEF, 0x01};

    stream.feed(quadword_of(bytes));

    CHECK(stream.available() == 128);
    CHECK(stream.peek(4) == 0xA);
    stream.skip(4);
    CHECK(stream.peek(16) == 0xBCDE);
    CHECK(stream.quadword_position() == 4);
}

TEST_CASE("a skip past the data applies to what arrives next") {
    IpuBitstream stream;
    std::array<u8, 16> bytes{0x12, 0x34};

    stream.skip(4);
    CHECK(stream.available() == 0);

    stream.feed(quadword_of(bytes));
    CHECK(stream.peek(8) == 0x23);
}

TEST_CASE("FDEC skips bits, then shows the next 32 without consuming them") {
    Rig m;
    std::array<u8, 16> bytes{0xF1, 0x23, 0x45, 0x67, 0x89};

    m.feed(bytes);
    m.command(op_fdec | 4);
    m.run(100);

    CHECK((m.result() >> 63) == 0);
    CHECK(static_cast<u32>(m.result()) == 0x12345678);
    CHECK(m.ps2.bus.read<u32>(reg_top) == 0x12345678);
}

TEST_CASE("a command stays busy until its data arrives, and then interrupts") {
    Rig m;
    m.ps2.bus.write<u32>(0x1000F010, 1u << 8); // Unmask the IPU.

    m.command(op_setiq);
    m.run(100);

    CHECK((m.ps2.bus.read<u64>(reg_command) >> 63) == 1);
    CHECK((m.ps2.bus.read<u32>(reg_control) >> 31) == 1);

    std::array<u8, 64> matrix{};
    m.feed(matrix);
    m.run(100);

    CHECK((m.result() >> 63) == 0);
    CHECK((m.ps2.bus.read<u32>(0x1000F000) & (1u << 8)) != 0);
}

TEST_CASE("BCLR throws away what was waiting") {
    Rig m;
    std::array<u8, 16> old{0xFF, 0xFF, 0xFF, 0xFF};
    std::array<u8, 16> fresh{0x12, 0x34, 0x56, 0x78};

    m.feed(old);
    m.command(op_fdec);
    m.run(100);
    m.command(op_bclr);
    m.feed(fresh);
    m.command(op_fdec);
    m.run(100);

    CHECK(static_cast<u32>(m.result()) == 0x12345678);
}

TEST_CASE("CSC turns a macroblock into pixels, and DMA carries both ways") {
    Rig m;
    constexpr u32 source = 0x100000;
    constexpr u32 destination = 0x200000;
    constexpr u32 pixel_quadwords = 64;
    constexpr u32 source_quadwords = 24;

    // Gray at the top left, with neutral colour. Pure white everywhere else.
    for (u32 i = 0; i < 256; ++i) {
        m.ps2.bus.write<u8>(source + i, i == 0 ? 126 : 235);
    }
    for (u32 i = 256; i < 384; ++i) {
        m.ps2.bus.write<u8>(source + i, 128);
    }

    m.ps2.bus.write<u32>(d_ctrl, 1);
    m.command(op_setth | 0x10 | (0x50 << 16));
    m.ps2.bus.write<u32>(channel_from + 0x10, destination);
    m.ps2.bus.write<u32>(channel_from + 0x20, pixel_quadwords);
    m.ps2.bus.write<u32>(channel_from, chcr_to_memory);
    m.ps2.bus.write<u32>(channel_to + 0x10, source);
    m.ps2.bus.write<u32>(channel_to + 0x20, source_quadwords);
    m.ps2.bus.write<u32>(channel_to, chcr_from_memory);

    m.command(op_csc | 1);
    m.run(20000);

    CHECK((m.result() >> 63) == 0);
    CHECK((m.ps2.bus.read<u32>(channel_from) & 0x100) == 0);

    const u32 first = m.ps2.bus.read<u32>(destination);
    const u32 last = m.ps2.bus.read<u32>(destination + 255 * 4);

    CHECK((first & 0xFF) == 128);
    CHECK((first & 0xFFFFFF) == 0x808080);
    CHECK((first >> 24) == 0x80);
    CHECK((last & 0xFFFFFF) == 0xFFFFFF);
}
