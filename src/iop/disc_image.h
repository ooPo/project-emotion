#pragma once

#include "common/types.h"

#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

// A track as a disc's table of contents lists it.
struct DiscTrack {
    u32 number = 1;
    bool audio = false;
    u8 mode = 1;   // 1 or 2, for data
    u32 start = 0; // Where INDEX 01 is, as a sector number
};

// How a disc is laid out, for the table of contents and the sector IDs a drive reports.
struct DiscLayout {
    u32 sectors = 0;              // All of them, up to the lead-out
    std::vector<DiscTrack> tracks; // From the first, in order
    std::optional<u32> layer1_start; // A dual-layer DVD's second layer
};

inline constexpr std::size_t disc_sector_size = 2048;
inline constexpr std::size_t disc_raw_sector_size = 2352;

// A disc image: plain sectors of 2048 bytes, as in an .iso, raw sectors of 2352 bytes, as in a
// .bin, or a .cue sheet naming one or more .bin files with tracks in any of the usual modes.
// Sectors past the end, and pregaps the files leave out, read as zeros.
class DiscImage {
public:
    static std::expected<DiscImage, std::string> open(const std::filesystem::path& path);

    // Too big for a CD, and with sectors of 2048 bytes, it's a DVD.
    bool dvd() const { return dvd_; }
    const DiscLayout& layout() const { return layout_; }

    // A sector's 2048 bytes of user data.
    void read(u32 sector, std::span<u8> out) const;
    // A whole 2352-byte CD sector, with its sync, header and subheader made up where the image
    // only has the user data.
    void read_raw(u32 sector, std::span<u8> out) const;

    // Where each run of sectors lives. Public for the tests, which build images in memory.
    struct Extent {
        u32 first = 0;          // Sector number
        u32 count = 0;
        u32 file = 0;           // Index into the files, or none for a gap
        u64 offset = 0;         // Bytes into the file
        u32 sector_size = 2048; // 2048, 2336 or 2352
        bool audio = false;
        u8 mode = 1;
        bool gap = false;
    };

private:
    struct File;

    const Extent* extent_for(u32 sector) const;
    void read_bytes(const Extent& extent, u32 sector, std::span<u8> out) const;

    std::vector<std::shared_ptr<File>> files_;
    std::vector<Extent> extents_;
    DiscLayout layout_;
    bool dvd_ = false;

    friend std::expected<DiscImage, std::string> parse_cue(const std::filesystem::path& path);
};

// Makes up the sync, header and subheader of a mode 2 form 1 sector around 2048 bytes of data,
// for a drive asked for more of a sector than an image holds.
void make_raw_sector(u32 sector, std::span<const u8> data, std::span<u8> out);
