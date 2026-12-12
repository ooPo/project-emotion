#include "machine/elf.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <format>
#include <limits>

namespace {

constexpr std::array<u8, 4> magic{0x7F, 'E', 'L', 'F'};
constexpr std::size_t header_size = 52;
constexpr std::size_t program_header_size = 32;

constexpr u8 class_32_bit = 1;
constexpr u8 data_little_endian = 1;
constexpr u16 type_executable = 2;
constexpr u16 machine_mips = 8;
constexpr u32 segment_load = 1;

template <class T> T read(std::span<const u8> file, std::size_t offset) {
    T value;
    std::memcpy(&value, file.data() + offset, sizeof(T));
    return value;
}

} // namespace

std::expected<ElfImage, std::string> load_elf(std::span<const u8> file, Bus& bus) {
    if (file.size() < header_size) {
        return std::unexpected{"file is too small to be an ELF"};
    }
    if (!std::ranges::equal(file.first(magic.size()), magic)) {
        return std::unexpected{"not an ELF file"};
    }
    if (file[4] != class_32_bit || file[5] != data_little_endian) {
        return std::unexpected{"ELF isn't 32-bit little-endian"};
    }
    if (read<u16>(file, 16) != type_executable || read<u16>(file, 18) != machine_mips) {
        return std::unexpected{"ELF isn't a MIPS executable"};
    }

    const u32 table = read<u32>(file, 28);
    const u16 entry_size = read<u16>(file, 42);
    const u16 entry_count = read<u16>(file, 44);

    if (entry_count != 0 && entry_size < program_header_size) {
        return std::unexpected{"ELF program headers are too small"};
    }
    if (u64{table} + u64{entry_size} * entry_count > file.size()) {
        return std::unexpected{"ELF program headers are truncated"};
    }

    for (u16 i = 0; i < entry_count; ++i) {
        const std::size_t entry = std::size_t{table} + std::size_t{entry_size} * i;

        if (read<u32>(file, entry) != segment_load) {
            continue;
        }

        const u32 file_offset = read<u32>(file, entry + 4);
        const u32 physical = read<u32>(file, entry + 12);
        const u32 file_size = read<u32>(file, entry + 16);
        const u32 memory_size = read<u32>(file, entry + 20);

        if (u64{file_offset} + file_size > file.size()) {
            return std::unexpected{std::format("ELF segment {} is truncated", i)};
        }
        if (file_size > memory_size) {
            return std::unexpected{std::format("ELF segment {} has a bad size", i)};
        }
        if (u64{physical} + memory_size > u64{std::numeric_limits<u32>::max()} + 1) {
            return std::unexpected{std::format("ELF segment {} leaves the address space", i)};
        }

        for (u32 offset = 0; offset < memory_size; ++offset) {
            const u32 address = physical + offset;
            if (!bus.writable(address)) {
                return std::unexpected{
                    std::format("ELF segment {} loads to unmapped {:#010x}", i, address)};
            }
            bus.write<u8>(address, offset < file_size ? file[file_offset + offset] : u8{0});
        }
    }

    return ElfImage{read<u32>(file, 24)};
}

std::optional<u32> rom_program_entry(std::span<const u8> rom, std::string_view name) {
    constexpr std::size_t entry_size = 16;
    constexpr std::size_t name_size = 10;
    constexpr std::size_t entry_point = 24; // In an ELF file's header
    const auto name_at = [&](std::size_t at) {
        const auto* text = reinterpret_cast<const char*>(rom.data() + at);
        return std::string_view{text, strnlen(text, name_size)};
    };

    std::size_t directory = 0;
    while (directory + entry_size <= rom.size() && name_at(directory) != "RESET") {
        directory += entry_size;
    }
    std::size_t offset = 0;
    for (std::size_t at = directory; at + entry_size <= rom.size() && rom[at] != 0;
         at += entry_size) {
        const u32 size = read<u32>(rom, at + 12);
        if (name_at(at) == name) {
            const bool is_elf = offset + header_size <= rom.size() && size >= header_size &&
                                std::ranges::equal(rom.subspan(offset, magic.size()), magic);
            return is_elf ? std::optional{read<u32>(rom, offset + entry_point)} : std::nullopt;
        }
        offset += (size + entry_size - 1) & ~(entry_size - 1);
    }
    return std::nullopt;
}
