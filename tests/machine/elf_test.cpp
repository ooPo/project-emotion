#include "bus/bus.h"
#include "machine/elf.h"

#include <algorithm>
#include <array>
#include <catch2/catch_test_macros.hpp>
#include <cstring>
#include <span>
#include <string>
#include <vector>

namespace {

constexpr u32 header_size = 52;
constexpr u32 program_header_size = 32;

struct Segment {
    u32 type = 1;
    u32 physical = 0x1000;
    u32 memory_size = 0;
    std::vector<u8> data;
};

template <class T> void put(std::vector<u8>& file, std::size_t offset, T value) {
    std::memcpy(file.data() + offset, &value, sizeof(T));
}

// Builds a minimal valid ELF, which tests can then damage.
std::vector<u8> make_elf(const std::vector<Segment>& segments, u32 entry = 0x1000) {
    u32 data_offset = header_size + program_header_size * static_cast<u32>(segments.size());
    std::vector<u8> file(data_offset);

    constexpr std::array<u8, 6> identity{0x7F, 'E', 'L', 'F', 1, 1};
    std::memcpy(file.data(), identity.data(), identity.size());
    put<u16>(file, 16, 2);
    put<u16>(file, 18, 8);
    put<u32>(file, 24, entry);
    put<u32>(file, 28, header_size);
    put<u16>(file, 42, program_header_size);
    put<u16>(file, 44, static_cast<u16>(segments.size()));

    for (std::size_t i = 0; i < segments.size(); ++i) {
        const Segment& segment = segments[i];
        const std::size_t entry_offset = header_size + program_header_size * i;
        const auto file_size = static_cast<u32>(segment.data.size());

        put<u32>(file, entry_offset, segment.type);
        put<u32>(file, entry_offset + 4, data_offset);
        put<u32>(file, entry_offset + 12, segment.physical);
        put<u32>(file, entry_offset + 16, file_size);
        put<u32>(file, entry_offset + 20, std::max(segment.memory_size, file_size));

        file.insert(file.end(), segment.data.begin(), segment.data.end());
        data_offset += file_size;
    }

    return file;
}

struct LoadTarget {
    LoadTarget() { bus.map_memory(0, ram, Bus::Access::ReadWrite); }

    Bus bus;
    Memory ram{16 * Bus::page_size};
};

} // namespace

TEST_CASE("an ELF loads at its physical address") {
    LoadTarget target;

    const auto image =
        load_elf(make_elf({{.physical = 0x2000, .data = {1, 2, 3, 4}}}, 0x2000), target.bus);

    REQUIRE(image.has_value());
    CHECK(image->entry == 0x2000);
    CHECK(target.bus.read<u32>(0x2000) == 0x04030201);
}

TEST_CASE("memory past a segment's file data is cleared") {
    LoadTarget target;
    target.bus.write<u32>(0x2004, 0xFFFFFFFF);

    const auto image = load_elf(
        make_elf({{.physical = 0x2000, .memory_size = 8, .data = {1, 2, 3, 4}}}), target.bus);

    REQUIRE(image.has_value());
    CHECK(target.bus.read<u32>(0x2004) == 0);
}

TEST_CASE("only loadable segments are copied") {
    LoadTarget target;

    const auto image =
        load_elf(make_elf({{.type = 4, .physical = 0x2000, .data = {1, 2, 3, 4}}}), target.bus);

    REQUIRE(image.has_value());
    CHECK(target.bus.read<u32>(0x2000) == 0);
}

TEST_CASE("bad files are errors") {
    LoadTarget target;
    const std::vector<u8> valid = make_elf({{.data = {1, 2, 3, 4}}});

    const auto with_byte = [&](std::size_t offset, u8 value) {
        std::vector<u8> file = valid;
        file[offset] = value;
        return load_elf(file, target.bus);
    };

    SECTION("too small") {
        CHECK_FALSE(load_elf(std::span{valid}.first(10), target.bus).has_value());
    }
    SECTION("empty") {
        CHECK_FALSE(load_elf({}, target.bus).has_value());
    }
    SECTION("wrong magic") {
        CHECK_FALSE(with_byte(0, 0).has_value());
    }
    SECTION("64-bit") {
        CHECK_FALSE(with_byte(4, 2).has_value());
    }
    SECTION("big-endian") {
        CHECK_FALSE(with_byte(5, 2).has_value());
    }
    SECTION("not executable") {
        CHECK_FALSE(with_byte(16, 3).has_value());
    }
    SECTION("wrong machine") {
        CHECK_FALSE(with_byte(18, 62).has_value());
    }
}

TEST_CASE("truncated data is an error") {
    LoadTarget target;
    std::vector<u8> file = make_elf({{.data = {1, 2, 3, 4}}});

    SECTION("segment data") {
        file.pop_back();
        CHECK_FALSE(load_elf(file, target.bus).has_value());
    }
    SECTION("program headers") {
        put<u32>(file, 28, 0xFFFFFFF0);
        CHECK_FALSE(load_elf(file, target.bus).has_value());
    }
    SECTION("undersized program headers") {
        put<u16>(file, 42, 4);
        CHECK_FALSE(load_elf(file, target.bus).has_value());
    }
}

TEST_CASE("a segment with less memory than file data is an error") {
    LoadTarget target;
    std::vector<u8> file = make_elf({{.data = {1, 2, 3, 4}}});
    put<u32>(file, header_size + 20, 1);

    CHECK_FALSE(load_elf(file, target.bus).has_value());
}

TEST_CASE("a segment outside mapped memory is an error") {
    LoadTarget target;

    const auto image =
        load_elf(make_elf({{.physical = 0x40000000, .data = {1, 2, 3, 4}}}), target.bus);

    REQUIRE_FALSE(image.has_value());
    CHECK(image.error().find("0x40000000") != std::string::npos);
}

TEST_CASE("a segment that wraps the address space is an error") {
    LoadTarget target;

    const auto image = load_elf(
        make_elf({{.physical = 0xFFFFFFFC, .memory_size = 8, .data = {1, 2, 3, 4}}}), target.bus);

    CHECK_FALSE(image.has_value());
}

TEST_CASE("a ROM image's program is found by its directory, and says where it starts") {
    // RESET, of 20 bytes, then the directory, then an ELF file's header as OSDSYS.
    std::vector<u8> rom(0x200);
    const auto entry = [&](std::size_t at, std::string_view name, u32 size) {
        std::ranges::copy(name, rom.begin() + static_cast<std::ptrdiff_t>(at));
        for (u32 i = 0; i < 4; ++i) {
            rom[at + 12 + i] = static_cast<u8>(size >> (8 * i));
        }
    };
    entry(0x20, "RESET", 20);
    entry(0x30, "ROMDIR", 0x40);
    entry(0x40, "OSDSYS", 0x34);
    entry(0x50, "OTHER", 8);
    const std::size_t file = 0x20 + 0x40;
    rom[file] = 0x7F, rom[file + 1] = 'E', rom[file + 2] = 'L', rom[file + 3] = 'F';
    rom[file + 24] = 0x08, rom[file + 26] = 0x10; // 0x00100008

    CHECK(rom_program_entry(rom, "OSDSYS") == 0x00100008u);
    CHECK_FALSE(rom_program_entry(rom, "OTHER")); // Not an ELF file
    CHECK_FALSE(rom_program_entry(rom, "MISSING"));
    CHECK_FALSE(rom_program_entry(std::vector<u8>(64), "OSDSYS")); // No directory
}
