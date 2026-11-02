#include "ipu/ipu.h"

#include "ipu/ipu_bitstream.h"
#include "ipu/ipu_macroblock.h"
#include "ipu/ipu_tables.h"
#include "machine/ps2.h"

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <cstring>
#include <span>
#include <string>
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

namespace {

std::string without_spaces(std::string_view text) {
    std::string out;
    std::ranges::copy_if(text, std::back_inserter(out), [](char c) { return c != ' '; });
    return out;
}

template <class Codes> void check_prefix_free(const Codes& codes) {
    std::vector<std::string> all;
    for (const auto& code : codes) {
        all.push_back(without_spaces(code.bits));
    }
    std::ranges::sort(all);
    for (std::size_t i = 1; i < all.size(); ++i) {
        CHECK_FALSE(all[i].starts_with(all[i - 1]));
    }
}

// How much of the space of bit strings the codes cover. A coefficient's two signs share its code.
template <class Codes> double coverage(const Codes& codes) {
    double total = 0;
    for (const auto& code : codes) {
        total += std::ldexp(1.0, -static_cast<int>(without_spaces(code.bits).size()));
    }
    return total;
}

IpuBitstream stream_of(std::string text) {
    IpuBitstream stream;
    std::array<u8, 16> bytes{};
    text = without_spaces(text);
    text.append(128 * 4 - text.size() % 128, '0');
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '1') {
            bytes[i / 8 % 16] |= static_cast<u8>(0x80 >> (i % 8));
        }
        if (i % 128 == 127) {
            stream.feed(quadword_of(bytes));
            bytes = {};
        }
    }
    return stream;
}

struct BlockRig {
    std::array<u8, 64> intra{};
    std::array<u8, 64> non_intra{};
    IpuBlockSettings settings{.intra_matrix = intra, .non_intra_matrix = non_intra};

    BlockRig() {
        intra.fill(16);
        non_intra.fill(16);
    }
};

// Five luma and chroma blocks with no change in DC and nothing else, after the first luma block.
constexpr std::string_view flat_rest = "100 10 100 10 100 10 00 10 00 10";

constexpr IpuDcPredictors dc_reset{128, 128, 128};

} // namespace

TEST_CASE("the coefficient tables are prefix free, and table zero is complete") {
    for (const bool one : {false, true}) {
        const auto codes = ipu_coefficient_codes(one);

        check_prefix_free(codes);
        CHECK(codes.size() == 113);

        // Every run and level pair appears once.
        std::vector<int> pairs;
        for (const auto& code : codes) {
            pairs.push_back(code.run * 100 + code.level);
        }
        std::ranges::sort(pairs);
        CHECK(std::ranges::adjacent_find(pairs) == pairs.end());
    }

    // Only codes starting with 12 zeros are unused. Table one leaves more unused, because its
    // short codes free long ones that nothing takes.
    CHECK(coverage(ipu_coefficient_codes(false)) == 1.0 - std::ldexp(1.0, -12));
    CHECK(coverage(ipu_coefficient_codes(true)) < coverage(ipu_coefficient_codes(false)));
}

TEST_CASE("the DC size and block pattern tables are complete") {
    for (const bool chroma : {false, true}) {
        check_prefix_free(ipu_dc_size_codes(chroma));
        CHECK(coverage(ipu_dc_size_codes(chroma)) == 1.0);
    }

    const auto patterns = ipu_coded_block_pattern_codes();

    check_prefix_free(patterns);
    CHECK(patterns.size() == 64);
    CHECK(coverage(patterns) == 1.0 - std::ldexp(1.0, -9));
}

TEST_CASE("an intra macroblock with no detail is flat, and its DC carries between blocks") {
    BlockRig rig;
    rig.settings.intra = true;

    // Luma's first block has a DC difference of +1, which the next three blocks inherit.
    const auto stream = stream_of("00 1 10 " + std::string{flat_rest});
    const auto decoded = ipu_decode_macroblock(stream, rig.settings, dc_reset);

    REQUIRE(decoded);
    CHECK(decoded->samples[0] == 129);
    CHECK(decoded->samples[255] == 129);
    CHECK(decoded->samples[256] == 128);
    CHECK(decoded->samples[383] == 128);
    CHECK(decoded->predictors == IpuDcPredictors{129, 128, 128});
    CHECK(decoded->bits == 5 + 15 + 8);
}

TEST_CASE("a negative DC difference uses the small half of its size") {
    BlockRig rig;
    rig.settings.intra = true;

    // Size 2 with the bits 01 is -2.
    const auto stream = stream_of("01 01 10 " + std::string{flat_rest});
    const auto decoded = ipu_decode_macroblock(stream, rig.settings, dc_reset);

    REQUIRE(decoded);
    CHECK(decoded->samples[0] == 126);
}

TEST_CASE("an AC coefficient adds a horizontal wave") {
    BlockRig rig;
    rig.settings.intra = true;
    rig.settings.quantiser_code = 8;

    // After DC, run 0 level 1 is the first zigzag coefficient, one cycle across the block.
    const auto stream = stream_of("100 110 10 " + std::string{flat_rest});
    const auto decoded = ipu_decode_macroblock(stream, rig.settings, dc_reset);

    REQUIRE(decoded);
    CHECK(decoded->samples[0] > 128);
    CHECK(decoded->samples[7] < 128);
    CHECK(decoded->samples[0] + decoded->samples[7] == 256);
    CHECK(decoded->samples[0] == decoded->samples[7 * 16]); // Nothing changes going down.
}

TEST_CASE("an escape gives its run and level directly") {
    BlockRig rig;
    rig.settings.intra = true;
    rig.settings.quantiser_code = 1;

    // Escape, run 1, level 64, placed in the second zigzag position, which is one step down.
    const auto stream = stream_of("100 000001 000001 000001000000 10 " + std::string{flat_rest});
    const auto decoded = ipu_decode_macroblock(stream, rig.settings, dc_reset);

    REQUIRE(decoded);
    CHECK(decoded->samples[0] > 128);
    CHECK(decoded->samples[0] == decoded->samples[7]);
    CHECK(decoded->samples[7 * 16] < 128);
}

TEST_CASE("a non-intra macroblock only has its coded blocks") {
    BlockRig rig;
    rig.settings.quantiser_code = 8;

    // Pattern 2 is only Cb. Its first coefficient has its own short code, then the block ends.
    const auto stream = stream_of("01001 10 10");
    const auto decoded = ipu_decode_macroblock(stream, rig.settings, {});

    REQUIRE(decoded);
    CHECK(decoded->bits == 9);
    CHECK(decoded->coded_blocks == 2);
    CHECK(decoded->samples[0] == 0);
    CHECK(decoded->samples[256] != 0);
    CHECK(decoded->samples[320] == 0);
}

TEST_CASE("field DCT puts luma blocks on alternate rows") {
    BlockRig rig;
    rig.settings.intra = true;
    rig.settings.field_dct = true;

    // Block 0 is 129 and block 2 is back at 128, so rows alternate on the left side.
    const auto stream = stream_of("00 1 10 100 10 00 0 10 100 10 00 10 00 10");
    const auto decoded = ipu_decode_macroblock(stream, rig.settings, dc_reset);

    REQUIRE(decoded);
    CHECK(decoded->samples[0] == 129);
    CHECK(decoded->samples[16] == 128);
    CHECK(decoded->samples[32] == 129);
}

TEST_CASE("a code that doesn't exist is an error, which stops at that code") {
    BlockRig rig;
    rig.settings.intra = true;

    const auto stream = stream_of("100 000000000000 1");
    const auto decoded = ipu_decode_macroblock(stream, rig.settings, dc_reset);

    REQUIRE(decoded);
    CHECK(decoded->error);
    CHECK(decoded->bits == 3);
}

TEST_CASE("zeros after a macroblock announce a start code") {
    BlockRig rig;
    rig.settings.intra = true;

    const std::string blocks = "100 10 " + std::string{flat_rest};
    const auto followed_by_zeros = stream_of(blocks);
    const auto followed_by_data = stream_of(blocks + " 00000001");

    CHECK(ipu_decode_macroblock(followed_by_zeros, rig.settings, dc_reset)->start_code);
    CHECK_FALSE(ipu_decode_macroblock(followed_by_data, rig.settings, dc_reset)->start_code);
}

TEST_CASE("a macroblock that runs off the data asks for more") {
    BlockRig rig;
    rig.settings.intra = true;
    IpuBitstream empty;

    CHECK_FALSE(ipu_decode_macroblock(empty, rig.settings, dc_reset));
}

TEST_CASE("BDEC sends 384 halfwords to memory, and consumes only its macroblock") {
    Rig m;
    constexpr u32 op_bdec = 2u << 28;
    constexpr u32 intra = 1u << 27;
    constexpr u32 reset_dc = 1u << 26;
    constexpr u32 destination = 0x200000;

    const std::string bits = "100 10 100 10 100 10 100 10 00 10 00 10 1010 1010";
    std::array<u8, 32> bytes{};
    for (std::size_t i = 0, at = 0; i < bits.size(); ++i) {
        if (bits[i] == ' ') {
            continue;
        }
        if (bits[i] == '1') {
            bytes[at / 8] |= static_cast<u8>(0x80 >> (at % 8));
        }
        ++at;
    }

    m.ps2.bus.write<u32>(d_ctrl, 1);
    m.ps2.bus.write<u32>(channel_from + 0x10, destination);
    m.ps2.bus.write<u32>(channel_from + 0x20, 48);
    m.ps2.bus.write<u32>(channel_from, chcr_to_memory);

    std::array<u8, 64> matrix{};
    m.command(op_setiq);
    m.feed(matrix);
    m.run(100);

    m.feed(bytes);
    m.command(op_bdec | intra | reset_dc);
    m.run(20000);

    CHECK((m.result() >> 63) == 0);
    CHECK((m.ps2.bus.read<u32>(channel_from) & 0x100) == 0);
    CHECK(m.ps2.bus.read<u16>(destination) == 128);
    CHECK(m.ps2.bus.read<u16>(destination + 767 - 1) == 128);

    m.command(op_fdec);
    m.run(100);
    CHECK((static_cast<u32>(m.result()) >> 24) == 0xAA);
}

TEST_CASE("before any command, the command register shows the stream") {
    Rig m;
    std::array<u8, 16> bytes{0x12, 0x34, 0x56, 0x78};

    m.feed(bytes);

    CHECK(static_cast<u32>(m.result()) == 0x12345678);
}

TEST_CASE("every command interrupts when it ends") {
    Rig m;
    constexpr u32 ipu_interrupt = 1u << 8;
    constexpr u32 i_stat = 0x1000F000;

    m.command(op_setth);
    CHECK((m.ps2.bus.read<u32>(i_stat) & ipu_interrupt) != 0);

    m.ps2.bus.write<u32>(i_stat, ipu_interrupt);
    m.command(op_bclr);
    CHECK((m.ps2.bus.read<u32>(i_stat) & ipu_interrupt) != 0);
}

TEST_CASE("TOP says busy during a command") {
    Rig m;

    m.command(op_setiq);

    CHECK((m.ps2.bus.read<u64>(reg_top) >> 63) == 1);
}

TEST_CASE("CSC blanks pixels under the transparent threshold") {
    Rig m;
    constexpr u32 destination = 0x200000;
    std::array<u8, 384> block{};

    block.fill(16); // Black, with chroma overwritten below.
    std::fill(block.begin() + 256, block.end(), u8{128});

    m.ps2.bus.write<u32>(d_ctrl, 1);
    m.ps2.bus.write<u32>(channel_from + 0x10, destination);
    m.ps2.bus.write<u32>(channel_from + 0x20, 64);
    m.ps2.bus.write<u32>(channel_from, chcr_to_memory);

    m.command(op_setth | 1 | (1 << 16));
    m.feed(block);
    m.command(op_csc | 1);
    m.run(20000);

    CHECK(m.ps2.bus.read<u32>(destination) == 0);
}
