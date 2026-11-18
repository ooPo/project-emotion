#pragma once

#include "common/types.h"

#include <array>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Fills a span of 2048 bytes with one sector of a disc.
using DiscSectorReader = std::function<void(u32 sector, std::span<u8> out)>;

// The name of the program in a disc's SYSTEM.CNF, such as "SLUS_123.45". It's empty if the disc
// isn't ISO9660 or doesn't have one.
std::string find_disc_boot_name(const DiscSectorReader& read_sector);

// A file on an ISO9660 disc: its path from the root, as "SZ/SONIC.ELF", and its sectors.
struct DiscFile {
    std::string path;
    u32 first = 0;
    u32 sectors = 0;
};

// Every file on an ISO9660 disc, in no order; none if it isn't one.
std::vector<DiscFile> list_disc_files(const DiscSectorReader& read_sector);

// A pressed disc's key spells out its boot program, in a form OSDSYS checks against SYSTEM.CNF.
// Only the key's first five bytes and its last two are used, and byte 14 holds three digits.
// `extended` is the mode that asks for it. A name that isn't in the usual form gives an all-zero
// key.
std::array<u8, 16> disc_key_for(std::string_view boot_name, bool extended);
