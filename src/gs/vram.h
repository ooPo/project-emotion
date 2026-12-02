#pragma once

#include "common/state_archive.h"
#include "common/types.h"

#include <algorithm>
#include <array>
#include <cstring>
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
    // No format the manual lists, but a transfer in it writes, by a rule a console showed
    // (docs/hardware/gs-hardware.md, "Z formats as textures, and formats that aren't"): each
    // pixel takes 32 bits of the data, and its low four go to both halves of the top byte of
    // the word that holds PSMT4's pixel there. Ōkami sends one.
    Odd3f = 0x3F,
};

// Bits per pixel in a host transfer, which packs CT24 and Z24 into three bytes.
unsigned transfer_bits_per_pixel(Psm psm);

// Every page of a format has the same arrangement, so one table of offsets serves them all.
struct VramPageTable {
    std::vector<u32> offsets; // Bytes into the page, shifted left, with the high nibble in bit 0
    u32 x_mask;
    u32 y_mask;
    unsigned x_shift;
    unsigned y_shift;
    unsigned row_shift;
};

const VramPageTable& vram_page_table(Psm psm);

inline constexpr u32 vram_size = 4 * 1024 * 1024;

// One image in local memory, for reading. It looks up its format's table once, and its pixel
// accesses are inline, because drawing makes them for every pixel. `base` is in blocks of 256
// bytes, and `width` in units of 64 pixels, as they appear in the GS registers.
class VramView {
public:
    struct Location {
        u32 address;
        bool high_nibble;
    };

    VramView() = default;
    VramView(const u8* bytes, Psm psm, u32 base, u32 width)
        : bytes_{bytes}, table_{&vram_page_table(psm)}, psm_{psm}, base_{base},
          pages_per_row_{std::max(1u, width >> table_->row_shift)} {}

    Location locate(u32 x, u32 y) const {
        constexpr u32 blocks_per_page = 32;
        constexpr u32 bytes_per_block = 256;

        const VramPageTable& table = *table_;
        const u32 page = (y >> table.y_shift) * pages_per_row_ + (x >> table.x_shift);
        const u32 entry = table.offsets[((y & table.y_mask) << table.x_shift) | (x & table.x_mask)];
        const u32 address = (base_ + page * blocks_per_page) * bytes_per_block + (entry >> 1);

        return {address & (vram_size - 1), (entry & 1) != 0};
    }

    u32 read(u32 x, u32 y) const {
        const Location location = locate(x, y);

        switch (psm_) {
        case Psm::Ct32:
        case Psm::Z32: return load_word(location.address);
        case Psm::Ct24:
        case Psm::Z24: return load_word(location.address) & 0xFFFFFF;
        case Psm::T8h: return load_word(location.address) >> 24;
        case Psm::T4hl: return (load_word(location.address) >> 24) & 0xF;
        case Psm::T4hh: return load_word(location.address) >> 28;
        // Not measured: what a transfer in the format wrote, read back from where it went.
        case Psm::Odd3f: return (load_word(location.address & ~3u) >> 24) & 0xF;
        case Psm::T8: return bytes_[location.address];
        case Psm::T4: {
            const u8 byte = bytes_[location.address];
            return location.high_nibble ? byte >> 4 : byte & 0xF;
        }
        default: return u32{bytes_[location.address]} | (u32{bytes_[location.address + 1]} << 8);
        }
    }

    // `count` pixels of row `y` from `x`, as read() gives them, with the row's place in the page
    // table and the format worked out once.
    void read_row(u32 x, u32 y, u32 count, u32* out) const {
        switch (psm_) {
        case Psm::Ct32:
        case Psm::Z32: read_row_as<Psm::Ct32>(x, y, count, out); break;
        case Psm::Ct24:
        case Psm::Z24: read_row_as<Psm::Ct24>(x, y, count, out); break;
        case Psm::Ct16:
        case Psm::Ct16s:
        case Psm::Z16:
        case Psm::Z16s: read_row_as<Psm::Ct16>(x, y, count, out); break;
        default:
            for (u32 i = 0; i < count; ++i) {
                out[i] = read(x + i, y);
            }
            break;
        }
    }

protected:
    // A row's place in the page table, worked out once for the pixels along it.
    struct Row {
        u32 first_page;
        const u32* offsets;
    };
    Row row(u32 y) const {
        const VramPageTable& table = *table_;
        return {(y >> table.y_shift) * pages_per_row_,
                table.offsets.data() + ((y & table.y_mask) << table.x_shift)};
    }
    // As locate() gives it, for column `x` of `row`.
    Location locate(const Row& row, u32 x) const {
        constexpr u32 blocks_per_page = 32;
        constexpr u32 bytes_per_block = 256;

        const VramPageTable& table = *table_;
        const u32 page = row.first_page + (x >> table.x_shift);
        const u32 entry = row.offsets[x & table.x_mask];
        const u32 address = (base_ + page * blocks_per_page) * bytes_per_block + (entry >> 1);
        return {address & (vram_size - 1), (entry & 1) != 0};
    }

    template <Psm psm> void read_row_as(u32 x, u32 y, u32 count, u32* out) const {
        const Row at = row(y);
        for (u32 i = 0; i < count; ++i) {
            const u32 address = locate(at, x + i).address;
            if constexpr (psm == Psm::Ct32) {
                out[i] = load_word(address);
            } else if constexpr (psm == Psm::Ct24) {
                out[i] = load_word(address) & 0xFFFFFF;
            } else {
                out[i] = u32{bytes_[address]} | (u32{bytes_[address + 1]} << 8);
            }
        }
    }

    u32 load_word(u32 address) const {
        u32 value;
        std::memcpy(&value, bytes_ + address, sizeof(value));
        return value;
    }

    Psm psm() const { return psm_; }

private:
    const u8* bytes_ = nullptr;
    const VramPageTable* table_ = nullptr;
    Psm psm_ = Psm::Ct32;
    u32 base_ = 0;
    u32 pages_per_row_ = 1;
};

// The same, for drawing too.
class VramSurface : public VramView {
public:
    VramSurface(u8* bytes, Psm psm, u32 base, u32 width)
        : VramView{bytes, psm, base, width}, bytes_{bytes} {}

    void write(u32 x, u32 y, u32 value) {
        const Location location = locate(x, y);
        by_format([&]<Psm psm>() { store<psm>(location, value); });
    }

    // `count` pixels into row `y` from `x`, as write() puts them, with the row's place in the page
    // table and the format worked out once. The row mustn't wrap past the coordinates' range.
    void write_row(u32 x, u32 y, u32 count, const u32* in) {
        const Row at = row(y);
        by_format([&]<Psm psm>() {
            for (u32 i = 0; i < count; ++i) {
                store<psm>(locate(at, x + i), in[i]);
            }
        });
    }

private:
    // Calls `f` with the format whose stores the surface's matches.
    template <typename F> void by_format(F&& f) {
        switch (psm()) {
        case Psm::Ct32:
        case Psm::Z32: f.template operator()<Psm::Ct32>(); break;
        case Psm::Ct24:
        case Psm::Z24: f.template operator()<Psm::Ct24>(); break;
        case Psm::T8h: f.template operator()<Psm::T8h>(); break;
        case Psm::T4hl: f.template operator()<Psm::T4hl>(); break;
        case Psm::T4hh: f.template operator()<Psm::T4hh>(); break;
        case Psm::T8: f.template operator()<Psm::T8>(); break;
        case Psm::T4: f.template operator()<Psm::T4>(); break;
        case Psm::Odd3f: f.template operator()<Psm::Odd3f>(); break;
        default: f.template operator()<Psm::Ct16>(); break;
        }
    }

    template <Psm psm> void store(Location location, u32 value) {
        const auto merge = [&](u32 mask, unsigned shift) {
            const u32 kept = load_word(location.address) & ~mask;
            store_word(location.address, kept | ((value << shift) & mask));
        };
        if constexpr (psm == Psm::Ct32) {
            store_word(location.address, value);
        } else if constexpr (psm == Psm::Ct24) {
            merge(0x00FFFFFF, 0);
        } else if constexpr (psm == Psm::T8h) {
            merge(0xFF000000, 24);
        } else if constexpr (psm == Psm::T4hl) {
            merge(0x0F000000, 24);
        } else if constexpr (psm == Psm::T4hh) {
            merge(0xF0000000, 28);
        } else if constexpr (psm == Psm::Odd3f) {
            const u32 word = location.address & ~3u;
            store_word(word, (load_word(word) & 0x00FFFFFF) | ((value & 0xF) * 0x11 << 24));
        } else if constexpr (psm == Psm::T8) {
            bytes_[location.address] = static_cast<u8>(value);
        } else if constexpr (psm == Psm::T4) {
            u8& byte = bytes_[location.address];
            byte = location.high_nibble ? static_cast<u8>((byte & 0x0F) | (value << 4))
                                        : static_cast<u8>((byte & 0xF0) | (value & 0x0F));
        } else {
            bytes_[location.address] = static_cast<u8>(value);
            bytes_[location.address + 1] = static_cast<u8>(value >> 8);
        }
    }

    void store_word(u32 address, u32 value) {
        std::memcpy(bytes_ + address, &value, sizeof(value));
    }

    u8* bytes_;
};

// The GS's 4 MB of local memory. Pixels reach it through the page, block and column arrangement in
// chapter 8 of the GS User's Manual.
class Vram {
public:
    void serialize(StateArchive& archive) { archive(bytes_); }

    static constexpr u32 size = vram_size;

    Vram() : bytes_(size) {}

    VramView view(Psm psm, u32 base, u32 width) const {
        return VramView{bytes_.data(), psm, base, width};
    }

    VramSurface surface(Psm psm, u32 base, u32 width) {
        return VramSurface{bytes_.data(), psm, base, width};
    }

    u32 read_pixel(Psm psm, u32 base, u32 width, u32 x, u32 y) const {
        return view(psm, base, width).read(x, y);
    }

    void write_pixel(Psm psm, u32 base, u32 width, u32 x, u32 y, u32 value) {
        surface(psm, base, width).write(x, y, value);
    }

    // The location of a pixel's data, exposed so tests can check the arrangement.
    u32 byte_address(Psm psm, u32 base, u32 width, u32 x, u32 y) const;

    const std::vector<u8>& bytes() const { return bytes_; }

    // All of it, for keeping a copy elsewhere in step, as the GPU's.
    u8* data() { return bytes_.data(); }

private:
    std::vector<u8> bytes_;
};
