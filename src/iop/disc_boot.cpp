#include "iop/disc_boot.h"

#include <algorithm>
#include <cctype>
#include <ranges>

namespace {

constexpr std::size_t sector_size = 2048;
constexpr u32 volume_descriptor_sector = 16;
constexpr std::size_t root_record_offset = 156;
constexpr std::size_t record_sector_offset = 2;
constexpr std::size_t record_size_offset = 10;
constexpr std::size_t record_name_length_offset = 32;
constexpr std::size_t record_name_offset = 33;
constexpr std::size_t record_flags_offset = 25;
constexpr u8 record_directory = 0x02;
// Deeper than any disc goes, which stops a directory that holds itself.
constexpr int deepest_directory = 16;

constexpr std::string_view volume_magic = "CD001";
constexpr std::string_view config_file = "SYSTEM.CNF;1";
constexpr std::string_view boot_key = "BOOT2";

// "SLUS_123.45", where the four letters and five digits are what the key holds.
constexpr std::size_t name_length = 11;
constexpr std::size_t letters_in_name = 4;
constexpr std::array<std::size_t, 5> digit_positions{5, 6, 7, 9, 10};

constexpr std::size_t key_flag_index = 15;
constexpr std::size_t key_digits_index = 14;
constexpr u8 key_flag = 0x01;
constexpr u8 key_flag_extended = 0x05;
constexpr u8 key_digits_marker = 0x04;

using Sector = std::array<u8, sector_size>;

u32 read_u32(std::span<const u8> bytes, std::size_t at) {
    return u32{bytes[at]} | (u32{bytes[at + 1]} << 8) | (u32{bytes[at + 2]} << 16) |
           (u32{bytes[at + 3]} << 24);
}

std::string_view as_text(std::span<const u8> bytes) {
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

// Finds a file in the root directory, and gives back the sector it starts on.
u32 find_in_root(const DiscSectorReader& read_sector, u32 root, u32 root_size,
                 std::string_view name) {
    Sector sector{};

    for (u32 done = 0; done < root_size; done += sector_size) {
        read_sector(root + static_cast<u32>(done / sector_size), sector);

        for (std::size_t at = 0; at < sector_size && sector[at] != 0; at += sector[at]) {
            const std::size_t length = sector[at + record_name_length_offset];
            const auto entry = std::span{sector}.subspan(at + record_name_offset, length);

            if (at + record_name_offset + length <= sector_size && as_text(entry) == name) {
                return read_u32(sector, at + record_sector_offset);
            }
        }
    }
    return 0;
}

void list_directory(const DiscSectorReader& read_sector, u32 first, u32 size,
                    const std::string& prefix, int depth, std::vector<DiscFile>& files) {
    Sector sector{};
    for (u32 done = 0; done < size; done += sector_size) {
        read_sector(first + static_cast<u32>(done / sector_size), sector);
        for (std::size_t at = 0; at < sector_size && sector[at] != 0; at += sector[at]) {
            const std::size_t length = sector[at + record_name_length_offset];
            if (at + record_name_offset + length > sector_size || length == 0) {
                break;
            }
            const std::string_view name =
                as_text(std::span{sector}.subspan(at + record_name_offset, length));
            if (name.size() == 1 && (name[0] == '\0' || name[0] == '\1')) {
                continue; // The directory itself and its parent
            }
            const u32 start = read_u32(sector, at + record_sector_offset);
            const u32 bytes = read_u32(sector, at + record_size_offset);
            const std::string path = prefix + std::string{name.substr(0, name.find(';'))};
            if ((sector[at + record_flags_offset] & record_directory) != 0) {
                if (depth < deepest_directory) {
                    list_directory(read_sector, start, bytes, path + "/", depth + 1, files);
                }
            } else {
                files.push_back({path, start,
                                 static_cast<u32>((u64{bytes} + sector_size - 1) / sector_size)});
            }
        }
    }
}

bool has_key_form(std::string_view name) {
    return name.size() == name_length && std::ranges::all_of(digit_positions, [&](std::size_t at) {
               return std::isdigit(static_cast<unsigned char>(name[at])) != 0;
           });
}

} // namespace

std::string find_disc_boot_name(const DiscSectorReader& read_sector) {
    Sector sector{};

    read_sector(volume_descriptor_sector, sector);
    if (as_text(std::span{sector}.subspan(1, volume_magic.size())) != volume_magic) {
        return {};
    }

    const auto root = std::span{sector}.subspan(root_record_offset);
    const u32 root_sector = read_u32(root, record_sector_offset);
    const u32 root_size = read_u32(root, record_size_offset);

    const u32 config = find_in_root(read_sector, root_sector, root_size, config_file);
    if (config == 0) {
        return {};
    }

    read_sector(config, sector);
    const std::string_view text = as_text(sector);

    const std::size_t key = text.find(boot_key);
    if (key == std::string_view::npos) {
        return {};
    }

    const std::size_t start = text.find('\\', key);
    const std::size_t end = text.find(';', key);
    if (start == std::string_view::npos || end == std::string_view::npos || end < start) {
        return {};
    }
    return std::string{text.substr(start + 1, end - start - 1)};
}

std::vector<DiscFile> list_disc_files(const DiscSectorReader& read_sector) {
    Sector sector{};
    read_sector(volume_descriptor_sector, sector);
    if (as_text(std::span{sector}.subspan(1, volume_magic.size())) != volume_magic) {
        return {};
    }
    const auto root = std::span{sector}.subspan(root_record_offset);
    std::vector<DiscFile> files;
    list_directory(read_sector, read_u32(root, record_sector_offset),
                   read_u32(root, record_size_offset), "", 0, files);
    return files;
}

std::array<u8, 16> disc_key_for(std::string_view boot_name, bool extended) {
    std::array<u8, 16> key{};

    if (!has_key_form(boot_name)) {
        key[key_flag_index] = key_flag;
        return key;
    }

    u32 digits = 0;
    for (const std::size_t at : digit_positions) {
        digits = digits * 10 + static_cast<u32>(boot_name[at] - '0');
    }

    // The first letter ends up in the top bits, as OSDSYS unpacks them.
    u32 letters = 0;
    for (std::size_t i = 0; i < letters_in_name; ++i) {
        letters = (letters << 7) | (static_cast<u8>(boot_name[i]) & 0x7Fu);
    }

    const u32 first_word = ((digits >> 10) & 0x7F) | (letters << 7);
    key[0] = static_cast<u8>(first_word);
    key[1] = static_cast<u8>(first_word >> 8);
    key[2] = static_cast<u8>(first_word >> 16);
    key[3] = static_cast<u8>(first_word >> 24);
    key[4] = static_cast<u8>(((digits & 0x1F) << 3) | ((letters >> 25) & 0x07));

    key[key_flag_index] = extended ? key_flag_extended : key_flag;
    if (extended) {
        key[key_digits_index] = static_cast<u8>(((digits & 0x3E0) >> 2) | key_digits_marker);
    }
    return key;
}
