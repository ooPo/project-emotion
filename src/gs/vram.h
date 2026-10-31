#pragma once

#include "common/types.h"

#include <array>
#include <vector>

// Pixel storage modes, with their register values.
enum class Psm : u8 {
    Ct32 = 0x00,
    Ct24 = 0x01,
    Ct16 = 0x02,
    Ct16s = 0x0A,
    T8 = 0x13,
    T4 = 0x14,
    T8h = 0x1B,
    T4hl = 0x24,
    T4hh = 0x2C,
    Z32 = 0x30,
    Z24 = 0x31,
    Z16 = 0x32,
    Z16s = 0x3A,
};

// Bits per pixel in a host transfer, which packs CT24 and Z24 into three bytes.
unsigned transfer_bits_per_pixel(Psm psm);

// The GS's 4 MB of local memory. Pixels reach it through the page, block and column arrangement in
// chapter 8 of the GS User's Manual. `base` is in blocks of 256 bytes, and `width` in units of 64
// pixels, as they appear in the GS registers.
class Vram {
public:
    static constexpr u32 size = 4 * 1024 * 1024;

    Vram() : bytes_(size) {}

    u32 read_pixel(Psm psm, u32 base, u32 width, u32 x, u32 y) const;
    void write_pixel(Psm psm, u32 base, u32 width, u32 x, u32 y, u32 value);

    // The location of a pixel's data, exposed so tests can check the arrangement.
    u32 byte_address(Psm psm, u32 base, u32 width, u32 x, u32 y) const;

    const std::vector<u8>& bytes() const { return bytes_; }

private:
    std::vector<u8> bytes_;
};
