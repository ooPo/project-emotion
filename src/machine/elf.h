#pragma once

#include "bus/bus.h"
#include "common/types.h"

#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>

struct ElfImage {
    u32 entry;
};

// Copies a 32-bit little-endian MIPS executable onto the bus at its physical load addresses.
// Nothing about the file is trusted, so every failure is an error rather than a crash.
std::expected<ElfImage, std::string> load_elf(std::span<const u8> file, Bus& bus);

// Where a ROM image's file of this name starts running, if the image has it and it's an ELF
// file. The image's directory is an entry of 16 bytes for each file, a name in ten and a size
// in the last four, found by its first name, RESET, and the files lie in that order from the
// image's start, each on the next 16 bytes.
std::optional<u32> rom_program_entry(std::span<const u8> rom, std::string_view name);
