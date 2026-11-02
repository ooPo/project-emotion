#pragma once

#include "common/log.h"
#include "common/state_archive.h"
#include "common/types.h"

#include <cstddef>
#include <span>
#include <vector>

// An 8 MB PlayStation 2 memory card on the far end of SIO2. It exchanges one byte for each byte
// sent. Its contents are pages of 512 data bytes and 16 ECC bytes, in the layout of a .ps2 image.
class MemoryCard {
public:
    void serialize(StateArchive& archive) { archive(image_, address_, page_, terminator_); }

    static constexpr u32 page_size = 512;
    static constexpr u32 ecc_size = 16;
    static constexpr u32 pages = 0x4000;
    static constexpr u32 pages_per_block = 16;
    static constexpr u32 image_size = (page_size + ecc_size) * pages;

    bool inserted() const { return !image_.empty(); }

    // Erased flash reads as all ones, so a blank card is what an empty image starts as.
    void insert_blank() { image_.assign(image_size, 0xFF); }
    void insert(std::span<const u8> image);
    std::span<const u8> image() const { return image_; }

    // `reply` is as long as `command`, whose first byte is the peripheral byte.
    void exchange(std::span<const u8> command, std::span<u8> reply);

private:
    void read_data(std::span<const u8> command, std::span<u8> reply);
    void write_data(std::span<const u8> command);
    void write_specs(std::span<u8> reply) const;
    static void close_data(std::span<u8> reply, std::size_t data_offset);
    void erase_block();

    std::vector<u8> image_;
    u32 address_ = 0;
    u32 page_ = 0;
    u8 terminator_ = 0x55;
    logging::FirstSeen warned_;
};
