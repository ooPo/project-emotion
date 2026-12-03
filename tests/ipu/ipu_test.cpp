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

TEST_CASE("an emptied stream leaves a word two 64s on showing, as a PS2's does") {
    // experiments/2026-12-02/ipu-chain/stale.c: word i of the data is i + 0xA0 in its top byte.
    const auto shown = [](u32 quadwords, u32 words_read, bool reset) {
        Rig m;
        std::array<u8, 64> bytes{};
        for (u32 word = 0; word < quadwords * 4; ++word) {
            bytes[word * 4] = static_cast<u8>(0xA0 + word);
        }
        m.feed(std::span{bytes}.first(quadwords * 16));
        for (u32 word = 0; word < words_read; ++word) {
            m.command(op_fdec | (word != 0 ? 32 : 0));
            m.run(100);
        }
        if (reset) {
            m.ps2.bus.write<u32>(reg_control, 1u << 30);
        } else {
            m.command(op_bclr);
            m.run(100);
        }
        CHECK(m.result() == m.ps2.bus.read<u32>(reg_top));
        CHECK((m.ps2.bus.read<u64>(reg_top) >> 63) == 1);
        return static_cast<u32>(m.result()) >> 24;
    };

    CHECK(shown(2, 1, false) == 0xA4);
    CHECK(shown(2, 2, true) == 0xA4);
    CHECK(shown(2, 3, false) == 0xA6);
    CHECK(shown(2, 8, true) == 0xA6); // The data's last 64, where it ends sooner
    CHECK(shown(4, 5, false) == 0xA8);
    CHECK(shown(4, 16, false) == 0xAE);
}

TEST_CASE("with nothing in the stream FDEC waits before it skips, as a PS2's does") {
    Rig m;
    m.command(op_fdec | 32);
    m.run(100);
    CHECK((m.result() >> 63) == 1);
    CHECK((m.ps2.bus.read<u32>(Ipu::register_address + 0x20) & 0x7F) == 0);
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

TEST_CASE("an escape with a level of 0 is an error that stops before the escape, as on a PS2") {
    BlockRig rig;
    rig.settings.intra = true;
    rig.settings.quantiser_code = 1;

    // The DC's three bits, then an escape with run 0 and the forbidden level.
    const auto stream = stream_of("100 000001 000000 000000000000 10 " + std::string{flat_rest});
    const auto decoded = ipu_decode_macroblock(stream, rig.settings, dc_reset);

    REQUIRE(decoded);
    CHECK(decoded->error);
    CHECK(decoded->error_block == 0);
    CHECK(decoded->bits == 3);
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

TEST_CASE("coefficients 128 past a block's start go into the block after, as on a PS2") {
    // experiments/2026-12-02/ipu-past/past.py. An escape with a run of 63 is 64 places on.
    BlockRig rig;
    rig.settings.quantiser_code = 1;
    const std::string on_64 = "000001 111111 000000001011 ";  // Level 11: 23 over 8, so 3
    const std::string own = "000001 000000 000000101000 10 "; // Level 40 at its first place: 10

    // Only block 0 coded: at 0, at 64, which is dropped, and at 128, block 1's first place.
    const auto once =
        ipu_decode_macroblock(stream_of("1010 10 " + on_64 + on_64 + "10"), rig.settings, {});
    REQUIRE(once);
    CHECK(once->samples[0] == 0); // A level of 1 at the first place is 3 over 8
    CHECK(once->samples[8] == 3);
    CHECK(once->samples[8 * 16] == 0);
    CHECK(once->blocks_run_into == 1);

    // Blocks 0 and 1 coded: block 1's own coefficients are moved on to block 2.
    const auto moved = ipu_decode_macroblock(stream_of("1001 0 10 " + on_64 + on_64 + "10 " + own),
                                             rig.settings, {});
    REQUIRE(moved);
    CHECK(moved->samples[8] == 3);
    CHECK(moved->samples[8 * 16] == 10);
    CHECK(moved->samples[8 * 16 + 8] == 0);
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

namespace {

constexpr u32 op_idec = 1u << 28;
constexpr u32 op_vdec = 3u << 28;
constexpr u32 op_pack = 8u << 28;
constexpr u32 reg_bit_pointer = Ipu::register_address + 0x20;
constexpr u32 control_i_picture = 1u << 24;
constexpr u32 control_b_picture = 3u << 24;
constexpr u32 control_error = 1u << 14;
constexpr u32 control_start_code = 1u << 15;

std::vector<u8> bytes_of(std::string_view text) {
    const std::string bits = without_spaces(text);
    std::vector<u8> bytes((bits.size() + 7) / 8 + 64);

    for (std::size_t i = 0; i < bits.size(); ++i) {
        if (bits[i] == '1') {
            bytes[i / 8] |= static_cast<u8>(0x80 >> (i % 8));
        }
    }
    bytes.resize((bytes.size() + 15) / 16 * 16);
    return bytes;
}

void receive(Rig& m, u32 destination, u32 quadwords) {
    m.ps2.bus.write<u32>(d_ctrl, 1);
    m.ps2.bus.write<u32>(channel_from + 0x10, destination);
    m.ps2.bus.write<u32>(channel_from + 0x20, quadwords);
    m.ps2.bus.write<u32>(channel_from, chcr_to_memory);
}

} // namespace

TEST_CASE("every VDEC result gives its code's length") {
    constexpr std::array tables{IpuVdecTable::AddressIncrement, IpuVdecTable::MotionCode,
                                IpuVdecTable::DmVector};

    for (const IpuVdecTable table : tables) {
        check_prefix_free(ipu_vdec_codes(table, 0));
        for (const IpuVdecCode& code : ipu_vdec_codes(table, 0)) {
            CHECK((code.result >> 16) == code.bits.size());
        }
    }
    for (u32 type = 1; type <= 4; ++type) {
        const auto codes = ipu_vdec_codes(IpuVdecTable::MacroblockType, type);

        check_prefix_free(codes);
        for (const IpuVdecCode& code : codes) {
            CHECK((code.result >> 16) == code.bits.size());
        }
    }

    CHECK(ipu_vdec_codes(IpuVdecTable::AddressIncrement, 0).size() == 35);
    CHECK(ipu_vdec_codes(IpuVdecTable::MotionCode, 0).size() == 33);
    CHECK(ipu_vdec_codes(IpuVdecTable::DmVector, 0).size() == 3);
}

TEST_CASE("VDEC decodes a symbol and moves past it") {
    Rig m;

    m.ps2.bus.write<u32>(reg_control, control_b_picture);
    m.feed(bytes_of("011 0010 11"));

    m.command(op_vdec | (0u << 26)); // Address increment: 3.
    m.run(100);
    CHECK(static_cast<u32>(m.result()) == 0x00030002);

    m.command(op_vdec | (1u << 26)); // A B picture's type: MC not coded (f).
    m.run(100);
    CHECK(static_cast<u32>(m.result()) == 0x00040008);

    m.command(op_vdec | (3u << 26)); // DMVector: -1.
    m.run(100);
    CHECK(static_cast<u32>(m.result()) == 0x0002FFFF);
    CHECK(m.ps2.bus.read<u32>(reg_bit_pointer) % 128 == 9);
}

TEST_CASE("a VDEC motion code keeps its sign in the result") {
    Rig m;

    m.feed(bytes_of("00000011001"));
    m.command(op_vdec | (2u << 26));
    m.run(100);

    CHECK(static_cast<u32>(m.result()) == 0x000BFFF0);
}

TEST_CASE("an invalid VDEC code returns zero and flags an error") {
    Rig m;

    m.feed(bytes_of("00000000 1"));
    m.command(op_vdec);
    m.run(100);

    CHECK(static_cast<u32>(m.result()) == 0);
    CHECK((m.ps2.bus.read<u32>(reg_control) & control_error) != 0);
}

TEST_CASE("IDEC decodes a slice to pixels, up to a start code") {
    Rig m;
    constexpr u32 destination = 0x200000;
    std::array<u8, 64> matrix{};

    matrix.fill(16);
    m.ps2.bus.write<u32>(reg_control, control_i_picture);
    m.feed(matrix);
    m.command(op_setiq);
    m.run(100);

    receive(m, destination, 128);

    // Two macroblocks at mid gray: a type bit, then six empty blocks. The second has its address
    // increment first, and a new quantiser. Zeros then announce a start code.
    const std::string blocks = "100 10 100 10 100 10 100 10 00 10 00 10";
    m.feed(bytes_of("1 " + blocks + " 1 01 00001 " + blocks + " 00000000"));
    m.command(op_idec);
    m.run(50000);

    CHECK((m.result() >> 63) == 0);
    CHECK((m.ps2.bus.read<u32>(reg_control) & control_start_code) != 0);
    CHECK((m.ps2.bus.read<u32>(channel_from) & 0x100) == 0);

    constexpr u32 gray = 0x80828282;
    CHECK(m.ps2.bus.read<u32>(destination) == gray);
    CHECK(m.ps2.bus.read<u32>(destination + 64 * 16) == gray);
}

TEST_CASE("IDEC stops with an error if a macroblock doesn't follow on") {
    Rig m;
    std::array<u8, 64> matrix{};

    m.ps2.bus.write<u32>(reg_control, control_i_picture);
    m.feed(matrix);
    m.command(op_setiq);
    m.run(100);

    receive(m, 0x200000, 64);

    const std::string blocks = "100 10 100 10 100 10 100 10 00 10 00 10";
    m.feed(bytes_of("1 " + blocks + " 0 1 1 1 1 1 1 1 1"));
    m.command(op_idec);
    m.run(50000);

    CHECK((m.ps2.bus.read<u32>(reg_control) & control_error) != 0);
}

TEST_CASE("RGB16 marks translucent pixels, not opaque ones") {
    Rig m;
    constexpr u32 destination = 0x200000;
    std::vector<u8> block(1024, 0);

    block[3] = 0x40; // Translucent.
    block[7] = 0x80; // Opaque.
    block[8] = 0xF8; // Red, on its own.
    block[9] = 0x08; // Green rounds down to one step.

    receive(m, destination, 32);
    m.command(op_pack | (1u << 27) | 1);
    m.feed(block);
    m.run(50000);

    CHECK(m.ps2.bus.read<u16>(destination) == 0x8000);
    CHECK(m.ps2.bus.read<u16>(destination + 2) == 0);
    CHECK(m.ps2.bus.read<u16>(destination + 4) == (0x1F | 1 << 5));
}

TEST_CASE("dithering nudges pixels by their position in the matrix") {
    Rig m;
    constexpr u32 destination = 0x200000;
    std::vector<u8> block(1024, 0);

    // 0x08 falls below a 5-bit step at -4, but stays at 0.
    for (u32 i = 0; i < 16; ++i) {
        block[i * 4] = 0x08;
    }

    receive(m, destination, 32);
    m.command(op_pack | (1u << 27) | (1u << 26) | 1);
    m.feed(block);
    m.run(50000);

    CHECK(m.ps2.bus.read<u16>(destination) == 0);
    CHECK(m.ps2.bus.read<u16>(destination + 2) == 1);
}

TEST_CASE("PACK to INDX4 picks the nearest colour, low nibble first") {
    Rig m;
    constexpr u32 destination = 0x200000;
    std::array<u8, 32> table{};
    std::vector<u8> block(1024, 0);

    table[2] = 0x1F; // Entry 1: red.
    table[4] = 0xE0; // Entry 2: green.
    table[5] = 0x03;
    m.feed(table);
    m.command(6u << 28);
    m.run(100);

    block[4] = 0xFF; // The second pixel is red.
    block[9] = 0xFF; // The third is green.

    receive(m, destination, 8);
    m.command(op_pack | 1);
    m.feed(block);
    m.run(50000);

    CHECK(m.ps2.bus.read<u8>(destination) == 0x10);
    CHECK(m.ps2.bus.read<u8>(destination + 1) == 0x02);
}

// What a PS2 does, from scripts/ipu-probe: tests/hardware/results/ipu-*.
namespace {

constexpr u32 op_bdec_intra = (2u << 28) | (1u << 27) | (1u << 26);
constexpr u32 ctrl_error = 1u << 14;
constexpr u32 ctrl_start_code = 1u << 15;

// Bits as text, packed most significant first, then zeros to a whole number of quadwords.
std::vector<u8> packed_bits(std::string_view text) {
    std::vector<u8> bytes;
    u32 at = 0;
    for (const char c : text) {
        if (c != '0' && c != '1') {
            continue;
        }
        if (at % 8 == 0) {
            bytes.push_back(0);
        }
        if (c == '1') {
            bytes.back() |= static_cast<u8>(0x80 >> (at % 8));
        }
        ++at;
    }
    bytes.resize((bytes.size() + 15) / 16 * 16 + 32);
    return bytes;
}

// Four flat luma blocks and two flat chroma blocks: a DC size of 0 and the end of each block.
constexpr std::string_view flat_macroblock = "100 10 100 10 100 10 100 10 00 10 00 10";

struct BdecRig : Rig {
    static constexpr u32 destination = 0x200000;

    BdecRig() {
        ps2.bus.write<u32>(d_ctrl, 1);
        std::array<u8, 64> matrix{};
        matrix.fill(16);
        command(op_setiq);
        feed(matrix);
        run(100);
        ps2.bus.write<u32>(channel_from + 0x10, destination);
        ps2.bus.write<u32>(channel_from + 0x20, 48);
        ps2.bus.write<u32>(channel_from, chcr_to_memory);
    }

    u32 control() { return ps2.bus.read<u32>(reg_control); }
    u32 quadwords_left() { return ps2.bus.read<u32>(channel_from + 0x20); }
};

} // namespace

TEST_CASE("CSC lets luma below 16 darken, cutting each product toward zero") {
    Rig m;
    constexpr u32 destination = 0x200000;
    std::array<u8, 384> block{};
    std::fill(block.begin(), block.begin() + 256, u8{0});
    std::fill(block.begin() + 256, block.begin() + 320, u8{116}); // Cb
    std::fill(block.begin() + 320, block.end(), u8{218});         // Cr

    m.ps2.bus.write<u32>(d_ctrl, 1);
    m.ps2.bus.write<u32>(channel_from + 0x10, destination);
    m.ps2.bus.write<u32>(channel_from + 0x20, 64);
    m.ps2.bus.write<u32>(channel_from, chcr_to_memory);
    m.command(op_csc | 1);
    m.feed(block);
    m.run(20000);

    // A PS2 gives red 125: clamping luma at 16 would give 143.
    CHECK((m.ps2.bus.read<u32>(destination) & 0xFFFFFF) == 125);
}

TEST_CASE("a skip past the 64 bits from the stream's 32-bit word takes 32 bits fewer") {
    Rig m;
    std::array<u8, 64> bytes{};
    for (u32 i = 0; i < bytes.size(); ++i) {
        bytes[i] = static_cast<u8>(i * 37 + 11);
    }
    m.feed(bytes);

    m.command(op_fdec | 31);
    m.run(100);
    m.command(op_fdec | 33); // 31 bits into its word, so only 1 more
    m.run(100);

    const u32 at_32 = static_cast<u32>(bytes[4]) << 24 | static_cast<u32>(bytes[5]) << 16 |
                      static_cast<u32>(bytes[6]) << 8 | bytes[7];
    CHECK(static_cast<u32>(m.result()) == at_32);
}

TEST_CASE("after a macroblock, a start code is flagged only where one is, past zero bytes") {
    BdecRig m;
    // The macroblock ends at bit 28, then zeros to the byte, a zero byte and a start code.
    m.feed(packed_bits(std::string{flat_macroblock} +
                       "0000 00000000 00000000 00000000 00000001 10110111"));
    m.command(op_bdec_intra);
    m.run(20000);

    CHECK((m.control() & ctrl_start_code) != 0);
    CHECK((m.control() & ctrl_error) == 0);
    CHECK(static_cast<u32>(m.result()) == 0x000001B7);
    CHECK(m.quadwords_left() == 0);
}

TEST_CASE("after a macroblock, zeros that don't lead to a start code are an error") {
    BdecRig m;
    // Eight zeros after the macroblock make BDEC look for a start code, which isn't there.
    m.feed(packed_bits(std::string{flat_macroblock} + "00000000" + std::string(64, '1')));
    m.command(op_bdec_intra);
    m.run(20000);

    CHECK((m.control() & ctrl_error) != 0);
    CHECK((m.control() & ctrl_start_code) == 0);
    CHECK(static_cast<u32>(m.result()) == 0x0FFFFFFF); // It stops at the byte after
    CHECK(m.quadwords_left() == 0);                    // Having sent the macroblock
}

TEST_CASE("an error in a chroma block still sends the luma, and one in luma sends nothing") {
    SECTION("chroma") {
        BdecRig m;
        m.feed(packed_bits("100 10 100 10 100 10 100 10 00 0000000000000001"));
        m.command(op_bdec_intra);
        m.run(20000);

        CHECK((m.control() & ctrl_error) != 0);
        CHECK(m.quadwords_left() == 16); // 256 halfwords of luma went
        CHECK(m.ps2.bus.read<u16>(BdecRig::destination) == 128);
    }
    SECTION("luma") {
        BdecRig m;
        m.feed(packed_bits("100 10 100 0000000000000001"));
        m.command(op_bdec_intra);
        m.run(20000);

        CHECK((m.control() & ctrl_error) != 0);
        CHECK(m.quadwords_left() == 48);
    }
}

TEST_CASE("MPEG-1 has no DC sizes past 8, and stops at the code") {
    BdecRig m;
    constexpr u32 ctrl_mpeg1 = 1u << 23;
    m.ps2.bus.write<u32>(reg_control, ctrl_mpeg1);
    m.feed(packed_bits("1111 1110 0 101010101" + std::string(64, '1'))); // Size 9
    m.command(op_bdec_intra);
    m.run(20000);

    CHECK((m.control() & ctrl_error) != 0);
    CHECK(m.quadwords_left() == 48);
    CHECK(m.ps2.bus.read<u32>(reg_bit_pointer) % 128 == 0);
}

TEST_CASE("with the alternate scan, a coefficient's weight is its place's in the zigzag order") {
    // After DC, run 0 level 1 is the alternate scan's second coefficient, one step down: third in
    // the zigzag order the matrix is loaded in. So the matrix's third entry weighs it, not its
    // second, as a PS2 does (scripts/ipu-probe).
    const auto decode = [](u8 second, u8 third) {
        BlockRig rig;
        rig.settings.intra = true;
        rig.settings.alternate_scan = true;
        rig.settings.quantiser_code = 8;
        rig.intra[1] = second;
        rig.intra[2] = third;
        const auto stream = stream_of("100 110 10 " + std::string{flat_rest});
        const auto decoded = ipu_decode_macroblock(stream, rig.settings, dc_reset);
        REQUIRE(decoded);
        return decoded->samples[0] - 128;
    };

    CHECK(decode(16, 16) == decode(64, 16));
    CHECK(decode(16, 64) > decode(16, 16));
    CHECK(decode(16, 16) > 0);
}

TEST_CASE("an error in the third luma block leaves the IPU busy until it's reset, as a PS2") {
    constexpr u32 ctrl_busy = 1u << 31;
    constexpr u32 ctrl_reset = 1u << 30;
    constexpr u32 ctrl_coded = 0x3Fu << 8;
    constexpr u32 op_vdec = 3u << 28;

    SECTION("the third block") {
        BdecRig m;
        m.feed(packed_bits("100 10 100 10 100 0000000000000001"));
        m.command(op_bdec_intra);
        m.run(20000);
        CHECK((m.control() & (ctrl_busy | ctrl_error)) == (ctrl_busy | ctrl_error));
        CHECK((m.control() & ctrl_coded) == ctrl_coded);

        // A BCLR changes nothing, and another command only takes the coded blocks away.
        m.command(op_bclr);
        m.run(20000);
        CHECK((m.control() & (ctrl_busy | ctrl_error | ctrl_coded)) ==
              (ctrl_busy | ctrl_error | ctrl_coded));
        m.command(op_vdec);
        m.run(20000);
        CHECK((m.control() & (ctrl_busy | ctrl_error | ctrl_coded)) == (ctrl_busy | ctrl_error));

        m.ps2.bus.write<u32>(reg_control, ctrl_reset);
        CHECK((m.control() & ctrl_busy) == 0);
        m.command(op_bclr);
        m.run(100);
        CHECK((m.control() & ctrl_busy) == 0);
    }
    SECTION("the second block, after a coded first, doesn't") {
        BdecRig m;
        m.feed(packed_bits("100 10 100 0000000000000001"));
        m.command(op_bdec_intra);
        m.run(20000);
        CHECK((m.control() & (ctrl_busy | ctrl_error)) == ctrl_error);
    }
}

TEST_CASE("channel 4 sends the IPU 8 quadwords at a time, once its input is empty, as a PS2") {
    Rig m;
    constexpr u32 source = 0x100000;
    m.ps2.bus.write<u32>(d_ctrl, 1);
    for (u32 i = 0; i < 24 * 4; ++i) {
        m.ps2.bus.write<u32>(source + i * 4, i);
    }
    m.ps2.bus.write<u32>(channel_to + 0x10, source);
    m.ps2.bus.write<u32>(channel_to + 0x20, 24);
    m.ps2.bus.write<u32>(channel_to, chcr_from_memory);
    m.run(1000);
    CHECK(m.ps2.bus.read<u32>(channel_to + 0x20) == 16);

    // 27 words in, the last of the 8 is still in the input. A word more leaves 32 bits of the
    // seventh, and the IPU takes the eighth, which brings the next 8.
    m.command(op_fdec);
    m.run(1000);
    for (int word = 1; word < 27; ++word) {
        m.command(op_fdec | 32);
        m.run(1000);
    }
    CHECK(m.ps2.bus.read<u32>(channel_to + 0x20) == 16);
    m.command(op_fdec | 32);
    m.run(1000);
    CHECK(m.ps2.bus.read<u32>(channel_to + 0x20) == 8);
}
