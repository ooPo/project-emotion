#pragma once

#include "bus/bus.h"
#include "common/types.h"

#include <expected>
#include <span>
#include <string>

struct ElfImage {
    u32 entry;
};

// Copies a 32-bit little-endian MIPS executable onto the bus at its physical load addresses.
// Nothing about the file is trusted, so every failure is an error rather than a crash.
std::expected<ElfImage, std::string> load_elf(std::span<const u8> file, Bus& bus);
