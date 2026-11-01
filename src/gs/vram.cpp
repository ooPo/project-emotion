#include "gs/vram.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>

namespace {

constexpr u32 blocks = Vram::size / 256;
constexpr u32 blocks_per_page = 32;
constexpr u32 z_block_swizzle = 24;

using BlockTable = std::array<u8, 32>;

// Block numbers within a page, in rows of the table's width.
constexpr BlockTable blocks_wide = {0, 1, 4,  5,  16, 17, 20, 21, 2,  3,  6,  7,  18, 19, 22, 23,
                                    8, 9, 12, 13, 24, 25, 28, 29, 10, 11, 14, 15, 26, 27, 30, 31};

constexpr BlockTable blocks_tall = {0,  2,  8,  10, 1,  3,  9,  11, 4,  6,  12, 14, 5,  7,  13, 15,
                                    16, 18, 24, 26, 17, 19, 25, 27, 20, 22, 28, 30, 21, 23, 29, 31};

constexpr BlockTable blocks_tall_s = {0, 2, 16, 18, 1, 3, 17, 19, 8,  10, 24, 26, 9,  11, 25, 27,
                                      4, 6, 20, 22, 5, 7, 21, 23, 12, 14, 28, 30, 13, 15, 29, 31};

// 32-bit word addresses in a column, for two rows of eight positions.
constexpr std::array<std::array<u8, 8>, 2> column_words = {{
    {0, 1, 4, 5, 8, 9, 12, 13},
    {2, 3, 6, 7, 10, 11, 14, 15},
}};

constexpr u32 column_word(u32 row, u32 x) {
    return column_words[row][x];
}

// PSMT8 and PSMT4 swap the sides of the word table in alternate rows of a column.
constexpr u32 rotated_column_word(u32 row, u32 x) {
    return column_words[row][(x + 4) % 8];
}

struct Layout {
    u32 page_width;
    u32 page_height;
    u32 block_width;
    u32 block_height;
    u32 block_table_width;
    const BlockTable& block_table;
};

constexpr Layout layout_32{64, 32, 8, 8, 8, blocks_wide};
constexpr Layout layout_16{64, 64, 16, 8, 4, blocks_tall};
constexpr Layout layout_16s{64, 64, 16, 8, 4, blocks_tall_s};
constexpr Layout layout_8{128, 64, 16, 16, 8, blocks_wide};
constexpr Layout layout_4{128, 128, 32, 16, 4, blocks_tall};

const Layout& layout_of(Psm psm) {
    switch (psm) {
    case Psm::Ct16:
    case Psm::Z16: return layout_16;
    case Psm::Ct16s:
    case Psm::Z16s: return layout_16s;
    case Psm::T8: return layout_8;
    case Psm::T4: return layout_4;
    default: return layout_32;
    }
}

constexpr bool is_z(Psm psm) {
    return static_cast<u8>(psm) >= static_cast<u8>(Psm::Z32);
}

// Pixels per word, as bits. Formats that share a CT32 word keep their own field within it.
unsigned stored_bits(Psm psm) {
    switch (psm) {
    case Psm::Ct16:
    case Psm::Ct16s:
    case Psm::Z16:
    case Psm::Z16s: return 16;
    case Psm::T8: return 8;
    case Psm::T4: return 4;
    default: return 32;
    }
}

// Byte address, plus which nibble of that byte a 4-bit pixel uses.
struct Location {
    u32 address;
    bool high_nibble;
};

// The full calculation, from the manual's arrangement. Tables below hold its answers for one page.
Location calculate_location(Psm psm, u32 base, u32 width, u32 x, u32 y) {
    const Layout& layout = layout_of(psm);
    const unsigned bits = stored_bits(psm);

    const u32 pages_per_row = std::max(1u, bits <= 8 ? width / 2 : width);
    const u32 page = (y / layout.page_height) * pages_per_row + x / layout.page_width;

    const u32 block_column = (x % layout.page_width) / layout.block_width;
    const u32 block_row = (y % layout.page_height) / layout.block_height;

    u32 block = layout.block_table[block_row * layout.block_table_width + block_column];
    if (is_z(psm)) {
        block ^= z_block_swizzle;
    }

    const u32 absolute_block = (base + page * blocks_per_page + block) % blocks;
    const u32 block_x = x % layout.block_width;
    const u32 block_y = y % layout.block_height;
    const u32 column = block_y / (layout.block_height / 4);
    const u32 block_address = absolute_block * 256 + column * 64;

    switch (bits) {
    case 32: return {block_address + column_word(block_y & 1, block_x) * 4, false};
    case 16: {
        const u32 half = block_x / 8;
        return {block_address + column_word(block_y & 1, block_x % 8) * 4 + half * 2, false};
    }
    default: {
        // Each four-row column pairs two rows of low bytes or nibbles with two rows of high ones.
        const u32 row = block_y & 1;
        const bool lower_rows = (block_y & 2) != 0;
        const bool rotated = lower_rows != ((column & 1) != 0);
        const u32 position = block_x % 8;
        const u32 word = rotated ? rotated_column_word(row, position) : column_word(row, position);

        if (bits == 8) {
            const u32 byte = (block_x / 8) * 2 + (lower_rows ? 1 : 0);
            return {block_address + word * 4 + byte, false};
        }
        return {block_address + word * 4 + block_x / 8, lower_rows};
    }
    }
}

// Every page of a format has the same arrangement, so one table of offsets serves them all.
struct PageTable {
    std::vector<u32> offsets; // Bytes into the page, shifted left, with the high nibble in bit 0
    u32 x_mask;
    u32 y_mask;
    unsigned x_shift;
    unsigned y_shift;
    unsigned row_shift;
};

PageTable make_page_table(Psm psm) {
    const Layout& layout = layout_of(psm);

    PageTable table{
        .offsets = {},
        .x_mask = layout.page_width - 1,
        .y_mask = layout.page_height - 1,
        .x_shift = static_cast<unsigned>(std::countr_zero(layout.page_width)),
        .y_shift = static_cast<unsigned>(std::countr_zero(layout.page_height)),
        .row_shift = stored_bits(psm) <= 8 ? 1u : 0u,
    };

    table.offsets.reserve(std::size_t{layout.page_width} * layout.page_height);
    for (u32 y = 0; y < layout.page_height; ++y) {
        for (u32 x = 0; x < layout.page_width; ++x) {
            const Location location = calculate_location(psm, 0, 1, x, y);
            table.offsets.push_back((location.address << 1) | (location.high_nibble ? 1 : 0));
        }
    }
    return table;
}

const PageTable& page_table(Psm psm) {
    static const std::array<PageTable, 64> tables = [] {
        std::array<PageTable, 64> built{};
        for (u32 i = 0; i < built.size(); ++i) {
            built[i] = make_page_table(static_cast<Psm>(i));
        }
        return built;
    }();
    return tables[static_cast<u8>(psm) & 0x3F];
}

Location locate(Psm psm, u32 base, u32 width, u32 x, u32 y) {
    const PageTable& table = page_table(psm);

    const u32 pages_per_row = std::max(1u, width >> table.row_shift);
    const u32 page = (y >> table.y_shift) * pages_per_row + (x >> table.x_shift);
    const u32 entry = table.offsets[((y & table.y_mask) << table.x_shift) | (x & table.x_mask)];
    const u32 address = (base + page * blocks_per_page) * 256 + (entry >> 1);

    return {address & (Vram::size - 1), (entry & 1) != 0};
}

u32 load_u32(const std::vector<u8>& bytes, u32 address) {
    u32 value;
    std::memcpy(&value, bytes.data() + address, sizeof(value));
    return value;
}

void store_u32(std::vector<u8>& bytes, u32 address, u32 value) {
    std::memcpy(bytes.data() + address, &value, sizeof(value));
}

} // namespace

unsigned transfer_bits_per_pixel(Psm psm) {
    switch (psm) {
    case Psm::Ct24:
    case Psm::Z24: return 24;
    case Psm::T8h: return 8;
    case Psm::T4hl:
    case Psm::T4hh: return 4;
    default: return stored_bits(psm);
    }
}

u32 Vram::byte_address(Psm psm, u32 base, u32 width, u32 x, u32 y) const {
    return locate(psm, base, width, x, y).address;
}

u32 Vram::read_pixel(Psm psm, u32 base, u32 width, u32 x, u32 y) const {
    const Location location = locate(psm, base, width, x, y);

    switch (psm) {
    case Psm::Ct32:
    case Psm::Z32: return load_u32(bytes_, location.address);
    case Psm::Ct24:
    case Psm::Z24: return load_u32(bytes_, location.address) & 0xFFFFFF;
    case Psm::T8h: return load_u32(bytes_, location.address) >> 24;
    case Psm::T4hl: return (load_u32(bytes_, location.address) >> 24) & 0xF;
    case Psm::T4hh: return load_u32(bytes_, location.address) >> 28;
    case Psm::T8: return bytes_[location.address];
    case Psm::T4: {
        const u8 byte = bytes_[location.address];
        return location.high_nibble ? byte >> 4 : byte & 0xF;
    }
    default: return u32{bytes_[location.address]} | (u32{bytes_[location.address + 1]} << 8);
    }
}

void Vram::write_pixel(Psm psm, u32 base, u32 width, u32 x, u32 y, u32 value) {
    const Location location = locate(psm, base, width, x, y);
    const auto merge = [&](u32 mask, unsigned shift) {
        const u32 kept = load_u32(bytes_, location.address) & ~mask;
        store_u32(bytes_, location.address, kept | ((value << shift) & mask));
    };

    switch (psm) {
    case Psm::Ct32:
    case Psm::Z32: store_u32(bytes_, location.address, value); break;
    case Psm::Ct24:
    case Psm::Z24: merge(0x00FFFFFF, 0); break;
    case Psm::T8h: merge(0xFF000000, 24); break;
    case Psm::T4hl: merge(0x0F000000, 24); break;
    case Psm::T4hh: merge(0xF0000000, 28); break;
    case Psm::T8: bytes_[location.address] = static_cast<u8>(value); break;
    case Psm::T4: {
        u8& byte = bytes_[location.address];
        byte = location.high_nibble ? static_cast<u8>((byte & 0x0F) | (value << 4))
                                    : static_cast<u8>((byte & 0xF0) | (value & 0x0F));
        break;
    }
    default:
        bytes_[location.address] = static_cast<u8>(value);
        bytes_[location.address + 1] = static_cast<u8>(value >> 8);
        break;
    }
}
