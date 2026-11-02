#include "iop/disc_boot.h"

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace {

constexpr u32 root_sector = 20;
constexpr u32 config_sector = 21;
constexpr std::size_t sector_size = 2048;

void put_u32(std::vector<u8>& bytes, std::size_t at, u32 value) {
    for (std::size_t i = 0; i < 4; ++i) {
        bytes[at + i] = static_cast<u8>(value >> (i * 8));
    }
}

// What a small ISO9660 disc holds, sector by sector.
std::map<u32, std::vector<u8>> make_disc(const std::string& config) {
    std::vector<u8> volume(sector_size);
    std::memcpy(volume.data(), "\1CD001", 6);
    put_u32(volume, 156 + 2, root_sector);
    put_u32(volume, 156 + 10, sector_size);

    const std::string name = "SYSTEM.CNF;1";
    std::vector<u8> root(sector_size);
    root[0] = 34;
    root[32] = 1;
    root[34] = 46;
    put_u32(root, 34 + 2, config_sector);
    root[34 + 32] = static_cast<u8>(name.size());
    std::memcpy(&root[34 + 33], name.data(), name.size());

    std::vector<u8> file(sector_size);
    std::memcpy(file.data(), config.data(), config.size());

    return {{16, volume}, {root_sector, root}, {config_sector, file}};
}

DiscSectorReader reader_for(std::map<u32, std::vector<u8>> disc) {
    return [disc = std::move(disc)](u32 sector, std::span<u8> out) {
        std::ranges::fill(out, u8{0});
        if (const auto found = disc.find(sector); found != disc.end()) {
            std::ranges::copy(found->second, out.begin());
        }
    };
}

// OSDSYS's own unpacking of a key, from its code.
std::string unpack_key(const std::array<u8, 16>& key) {
    const u32 digits = (u32{key[4]} >> 3) | ((u32{key[14]} >> 3) << 5) | ((key[0] & 0x7Fu) << 10);

    std::string name(11, '?');
    name[0] = static_cast<char>((key[3] >> 4) | ((key[4] & 0x07) << 4));
    name[1] = static_cast<char>((key[2] >> 5) | ((key[3] & 0x0F) << 3));
    name[2] = static_cast<char>((key[1] >> 6) | ((key[2] & 0x1F) << 2));
    name[3] = static_cast<char>((key[0] >> 7) | ((key[1] & 0x3F) << 1));
    name[4] = '_';
    name[5] = static_cast<char>('0' + digits / 10000 % 10);
    name[6] = static_cast<char>('0' + digits / 1000 % 10);
    name[7] = static_cast<char>('0' + digits / 100 % 10);
    name[8] = '.';
    name[9] = static_cast<char>('0' + digits / 10 % 10);
    name[10] = static_cast<char>('0' + digits % 10);
    return name;
}

} // namespace

TEST_CASE("the boot name comes from SYSTEM.CNF") {
    const auto read = reader_for(make_disc("BOOT2 = cdrom0:\\SLUS_123.45;1\r\nVER = 1.00\r\n"));

    CHECK(find_disc_boot_name(read) == "SLUS_123.45");
}

TEST_CASE("a disc that isn't ISO9660 has no boot name") {
    CHECK(find_disc_boot_name(reader_for({})).empty());
}

TEST_CASE("a disc with no BOOT2 line has no boot name") {
    CHECK(find_disc_boot_name(reader_for(make_disc("VER = 1.00\r\n"))).empty());
}

TEST_CASE("a key unpacks to its boot name the way OSDSYS does it") {
    CHECK(unpack_key(disc_key_for("SLUS_123.45", true)) == "SLUS_123.45");
    CHECK(unpack_key(disc_key_for("SCES_509.61", true)) == "SCES_509.61");
    CHECK(unpack_key(disc_key_for("SLPM_000.01", true)) == "SLPM_000.01");
}

TEST_CASE("both key modes agree on the first five bytes") {
    const auto extended = disc_key_for("SLUS_123.45", true);
    const auto plain = disc_key_for("SLUS_123.45", false);

    CHECK(std::ranges::equal(std::span{extended}.first(5), std::span{plain}.first(5)));
    CHECK(extended[15] == 0x05);
    CHECK(plain[15] == 0x01);
    CHECK(plain[14] == 0);
}

TEST_CASE("a name in another form gives an empty key") {
    const auto key = disc_key_for("MYGAME.ELF", true);

    CHECK(std::ranges::all_of(std::span{key}.first(5), [](u8 byte) { return byte == 0; }));
}
