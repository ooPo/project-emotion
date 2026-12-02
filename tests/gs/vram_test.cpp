#include "gs/vram.h"

#include <array>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <memory>
#include <random>

// Expected addresses come from the tables in chapter 8 of the GS User's Manual.

namespace {

constexpr u32 block = 256;
constexpr u32 column = 64;
constexpr u32 word = 4;
constexpr u32 page = 8192;

u32 address(Psm psm, u32 x, u32 y, u32 width = 1) {
    static const Vram vram;
    return vram.byte_address(psm, 0, width, x, y);
}

} // namespace

TEST_CASE("PSMCT32 follows the manual's block table") {
    CHECK(address(Psm::Ct32, 0, 0) == 0);
    CHECK(address(Psm::Ct32, 8, 0) == 1 * block);
    CHECK(address(Psm::Ct32, 0, 8) == 2 * block);
    CHECK(address(Psm::Ct32, 16, 0) == 4 * block);
    CHECK(address(Psm::Ct32, 32, 0) == 16 * block);
    CHECK(address(Psm::Ct32, 0, 16) == 8 * block);
    CHECK(address(Psm::Ct32, 56, 24) == 31 * block);
}

TEST_CASE("PSMCT32 follows the manual's column and word tables") {
    CHECK(address(Psm::Ct32, 0, 2) == 1 * column);
    CHECK(address(Psm::Ct32, 0, 6) == 3 * column);
    CHECK(address(Psm::Ct32, 1, 0) == 1 * word);
    CHECK(address(Psm::Ct32, 2, 0) == 4 * word);
    CHECK(address(Psm::Ct32, 4, 0) == 8 * word);
    CHECK(address(Psm::Ct32, 0, 1) == 2 * word);
    CHECK(address(Psm::Ct32, 7, 1) == 15 * word);
}

TEST_CASE("PSMCT16 and PSMCT16S use their own block tables") {
    CHECK(address(Psm::Ct16, 16, 0) == 2 * block);
    CHECK(address(Psm::Ct16, 0, 8) == 1 * block);
    CHECK(address(Psm::Ct16, 32, 0) == 8 * block);
    CHECK(address(Psm::Ct16, 0, 32) == 16 * block);

    CHECK(address(Psm::Ct16s, 32, 0) == 16 * block);
    CHECK(address(Psm::Ct16s, 0, 16) == 8 * block);
    CHECK(address(Psm::Ct16s, 0, 32) == 4 * block);
}

TEST_CASE("sixteen-bit pixels share words") {
    CHECK(address(Psm::Ct16, 0, 0) == 0);
    CHECK(address(Psm::Ct16, 8, 0) == 2);
    CHECK(address(Psm::Ct16, 1, 0) == 1 * word);
    CHECK(address(Psm::Ct16, 9, 0) == 1 * word + 2);
}

TEST_CASE("Z formats swizzle their blocks") {
    CHECK(address(Psm::Z32, 0, 0) == 24 * block);
    CHECK(address(Psm::Z32, 0, 16) == 16 * block);
    CHECK(address(Psm::Z24, 0, 0) == 24 * block);
    CHECK(address(Psm::Z16, 0, 0) == 24 * block);
    CHECK(address(Psm::Z16, 32, 0) == 16 * block);
    CHECK(address(Psm::Z16s, 32, 0) == 8 * block);
    CHECK(address(Psm::Z16s, 0, 32) == 28 * block);
}

TEST_CASE("PSMT8 alternates its word table by row and column") {
    // Column 0 starts with the plain table, then the rotated one holds bits 8-15.
    CHECK(address(Psm::T8, 0, 0) == 0);
    CHECK(address(Psm::T8, 8, 0) == 2);
    CHECK(address(Psm::T8, 0, 2) == 8 * word + 1);
    CHECK(address(Psm::T8, 8, 2) == 8 * word + 3);

    // Column 1 starts with the rotated table instead.
    CHECK(address(Psm::T8, 0, 4) == 1 * column + 8 * word);
    CHECK(address(Psm::T8, 0, 6) == 1 * column + 1);

    CHECK(address(Psm::T8, 16, 0) == 1 * block);
}

TEST_CASE("PSMT4 splits bytes into nibbles") {
    Vram vram;

    CHECK(address(Psm::T4, 0, 0) == 0);
    CHECK(address(Psm::T4, 8, 0) == 1);
    CHECK(address(Psm::T4, 16, 0) == 2);
    CHECK(address(Psm::T4, 32, 0) == 2 * block);
    CHECK(address(Psm::T4, 0, 16) == 1 * block);

    vram.write_pixel(Psm::T4, 0, 1, 0, 0, 0xA);
    vram.write_pixel(Psm::T4, 0, 1, 0, 2, 0xB);

    CHECK(vram.bytes()[0] == 0x0A);
    CHECK(vram.bytes()[8 * word] == 0xB0);
}

// Measured on a console: docs/hardware/gs-hardware.md, "Z formats as textures, and formats that
// aren't".
TEST_CASE("format 0x3F writes a nibble twice to the top byte of PSMT4's word") {
    const auto vram = std::make_unique<Vram>();
    vram->write_pixel(Psm::Ct32, 0, 1, 0, 0, 0x12345678);
    vram->write_pixel(Psm::Odd3f, 0, 2, 0, 0, 0xABCDEF09);
    CHECK(vram->read_pixel(Psm::Ct32, 0, 1, 0, 0) == 0x99345678);

    // PSMT4's pixels 8, 16 and 24 of row 0 are in that word too, and the last written wins.
    vram->write_pixel(Psm::Odd3f, 0, 2, 24, 0, 0x3);
    CHECK(vram->read_pixel(Psm::Ct32, 0, 1, 0, 0) == 0x33345678);

    // Its blocks are PSMT4's, not the Z formats', though its number is past theirs.
    CHECK(vram->byte_address(Psm::Odd3f, 0, 2, 32, 0) == vram->byte_address(Psm::T4, 0, 2, 32, 0));
}

TEST_CASE("pages run across a buffer, then down") {
    CHECK(address(Psm::Ct32, 64, 0, 2) == 1 * page);
    CHECK(address(Psm::Ct32, 0, 32, 2) == 2 * page);
    CHECK(address(Psm::Ct16, 0, 64, 2) == 2 * page);
    CHECK(address(Psm::T8, 128, 0, 4) == 1 * page);
    CHECK(address(Psm::T8, 0, 64, 4) == 2 * page);
    CHECK(address(Psm::T4, 0, 128, 2) == 1 * page);
}

TEST_CASE("the base pointer offsets by blocks") {
    const Vram vram;

    CHECK(vram.byte_address(Psm::Ct32, 3, 1, 0, 0) == 3 * block);
}

TEST_CASE("every pixel of a format has its own storage") {
    const Psm psm =
        GENERATE(Psm::Ct32, Psm::Ct24, Psm::Ct16, Psm::Ct16s, Psm::T8, Psm::T4, Psm::T8h, Psm::T4hl,
                 Psm::T4hh, Psm::Z32, Psm::Z24, Psm::Z16, Psm::Z16s);
    INFO(static_cast<int>(psm));

    constexpr u32 size = 256;
    constexpr u32 width = 4;
    const u32 mask = transfer_bits_per_pixel(psm) == 4    ? 0xF
                     : transfer_bits_per_pixel(psm) == 8  ? 0xFF
                     : transfer_bits_per_pixel(psm) == 16 ? 0xFFFF
                                                          : 0xFFFFFF;

    const auto value = [&](u32 x, u32 y) { return (x * 7 + y * 251 + (x * y >> 3)) & mask; };

    auto vram = std::make_unique<Vram>();

    for (u32 y = 0; y < size; ++y) {
        for (u32 x = 0; x < size; ++x) {
            vram->write_pixel(psm, 0, width, x, y, value(x, y));
        }
    }

    bool intact = true;
    for (u32 y = 0; y < size; ++y) {
        for (u32 x = 0; x < size; ++x) {
            intact = intact && vram->read_pixel(psm, 0, width, x, y) == value(x, y);
        }
    }
    CHECK(intact);
}

TEST_CASE("a page holds exactly its pixels") {
    const auto [psm, page_width, page_height] = GENERATE(table<Psm, u32, u32>({
        {Psm::Ct32, 64, 32},
        {Psm::Ct16, 64, 64},
        {Psm::Ct16s, 64, 64},
        {Psm::T8, 128, 64},
        {Psm::Z32, 64, 32},
        {Psm::Z16, 64, 64},
        {Psm::Z16s, 64, 64},
    }));
    INFO(static_cast<int>(psm));

    const Vram vram;
    const u32 pixel_bytes = transfer_bits_per_pixel(psm) / 8;

    auto used = std::make_unique<std::array<bool, page>>();
    bool unique = true;

    for (u32 y = 0; y < page_height; ++y) {
        for (u32 x = 0; x < page_width; ++x) {
            const u32 location = vram.byte_address(psm, 0, 2, x, y);
            unique = unique && location + pixel_bytes <= page && !(*used)[location];
            (*used)[location] = true;
        }
    }
    CHECK(unique);
}

TEST_CASE("formats share memory, as the manual says") {
    Vram vram;

    vram.write_pixel(Psm::Ct32, 0, 1, 0, 0, 0x44332211);

    CHECK(vram.read_pixel(Psm::Ct24, 0, 1, 0, 0) == 0x332211);
    CHECK(vram.read_pixel(Psm::Ct16, 0, 1, 0, 0) == 0x2211);
    CHECK(vram.read_pixel(Psm::Ct16, 0, 1, 8, 0) == 0x4433);
    CHECK(vram.read_pixel(Psm::T8, 0, 1, 0, 0) == 0x11);
    CHECK(vram.read_pixel(Psm::T8, 0, 1, 8, 0) == 0x33);
    CHECK(vram.read_pixel(Psm::T4, 0, 1, 0, 0) == 0x1);
    CHECK(vram.read_pixel(Psm::T8h, 0, 1, 0, 0) == 0x44);
    CHECK(vram.read_pixel(Psm::T4hl, 0, 1, 0, 0) == 0x4);
    CHECK(vram.read_pixel(Psm::T4hh, 0, 1, 0, 0) == 0x4);
}

TEST_CASE("partial formats keep the rest of the word") {
    Vram vram;
    vram.write_pixel(Psm::Ct32, 0, 1, 0, 0, 0xAABBCCDD);

    vram.write_pixel(Psm::Ct24, 0, 1, 0, 0, 0x112233);
    CHECK(vram.read_pixel(Psm::Ct32, 0, 1, 0, 0) == 0xAA112233);

    vram.write_pixel(Psm::T8h, 0, 1, 0, 0, 0x55);
    CHECK(vram.read_pixel(Psm::Ct32, 0, 1, 0, 0) == 0x55112233);

    vram.write_pixel(Psm::T4hl, 0, 1, 0, 0, 0xC);
    CHECK(vram.read_pixel(Psm::Ct32, 0, 1, 0, 0) == 0x5C112233);

    vram.write_pixel(Psm::T4hh, 0, 1, 0, 0, 0xD);
    CHECK(vram.read_pixel(Psm::Ct32, 0, 1, 0, 0) == 0xDC112233);
}

TEST_CASE("the page tables agree across pages, bases and widths") {
    const auto vram = std::make_unique<Vram>();

    // Moving a whole page along or down must move the address by exactly one page.
    for (const Psm psm : {Psm::Ct32, Psm::Ct16, Psm::Ct16s, Psm::T8, Psm::T4, Psm::Z32, Psm::Z16}) {
        constexpr u32 page_bytes = 8192;
        const u32 near = vram->byte_address(psm, 32, 2, 5, 3);

        CHECK(vram->byte_address(psm, 64, 2, 5, 3) == near + page_bytes);
    }
}

TEST_CASE("addresses wrap at the end of memory") {
    const auto vram = std::make_unique<Vram>();

    CHECK(vram->byte_address(Psm::Ct32, 16384, 1, 0, 0) == 0);
}

TEST_CASE("a row read gives what reading each pixel gives") {
    Vram vram;
    std::mt19937 random{3};
    for (u32 y = 0; y < 1024; ++y) { // All 4 MB, as 1024 by 1024 32-bit pixels
        for (u32 x = 0; x < 1024; ++x) {
            vram.write_pixel(Psm::Ct32, 0, 16, x, y, static_cast<u32>(random()));
        }
    }
    for (const Psm psm :
         {Psm::Ct32, Psm::Ct24, Psm::Ct16, Psm::Ct16s, Psm::Z32, Psm::Z16s, Psm::T8}) {
        for (const u32 width : {1u, 5u, 10u}) {
            const VramView view = vram.view(psm, 96, width);
            for (const u32 y : {0u, 31u, 32u, 63u, 64u, 200u}) {
                std::array<u32, 300> row{};
                view.read_row(17, y, static_cast<u32>(row.size()), row.data());
                for (u32 i = 0; i < row.size(); ++i) {
                    REQUIRE(row[i] == view.read(17 + i, y));
                }
            }
        }
    }
}
