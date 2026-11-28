#include "iop/disc_image.h"

#include <algorithm>
#include <array>
#include <catch2/catch_test_macros.hpp>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;

// A directory of its own for each test's files, removed afterwards.
class Scratch {
public:
    Scratch() {
        path_ = fs::temp_directory_path() /
                ("ps2emu-disc-" + std::to_string(reinterpret_cast<std::uintptr_t>(this)));
        fs::create_directories(path_);
    }
    ~Scratch() { fs::remove_all(path_); }

    fs::path operator/(const std::string& name) const { return path_ / name; }

private:
    fs::path path_;
};

void write_file(const fs::path& path, const std::vector<u8>& bytes) {
    std::ofstream out{path, std::ios::binary};
    out.write(reinterpret_cast<const char*>(bytes.data()),
              static_cast<std::streamsize>(bytes.size()));
}

// 2048 bytes, each the sector's number plus its position, so that misplaced data shows.
std::array<u8, disc_sector_size> data_of(u32 sector) {
    std::array<u8, disc_sector_size> data{};
    for (std::size_t i = 0; i < data.size(); ++i) {
        data[i] = static_cast<u8>(sector * 7 + i);
    }
    return data;
}

std::vector<u8> plain_image(u32 sectors) {
    std::vector<u8> bytes;
    for (u32 sector = 0; sector < sectors; ++sector) {
        const auto data = data_of(sector);
        bytes.insert(bytes.end(), data.begin(), data.end());
    }
    return bytes;
}

// Raw sectors of mode 1, with data after a 16-byte header, or mode 2, after 24.
std::vector<u8> raw_image(u32 sectors, u8 mode, u32 first = 0) {
    std::vector<u8> bytes;
    for (u32 sector = first; sector < first + sectors; ++sector) {
        std::array<u8, disc_raw_sector_size> raw{};
        make_raw_sector(sector, data_of(sector), raw);
        if (mode == 1) {
            raw[15] = 1;
            std::ranges::fill(std::span{raw}.subspan(16, 8), u8{0});
            const auto data = data_of(sector);
            std::ranges::copy(data, raw.begin() + 16);
        }
        bytes.insert(bytes.end(), raw.begin(), raw.end());
    }
    return bytes;
}

std::array<u8, disc_sector_size> read(const DiscImage& image, u32 sector) {
    std::array<u8, disc_sector_size> out{};
    image.read(sector, out);
    return out;
}

} // namespace

TEST_CASE("an image of plain sectors reads back as written") {
    Scratch scratch;
    write_file(scratch / "game.iso", plain_image(40));

    const auto image = DiscImage::open(scratch / "game.iso");
    REQUIRE(image);
    CHECK_FALSE(image->dvd());
    CHECK(image->layout().sectors == 40);
    CHECK(read(*image, 0) == data_of(0));
    CHECK(read(*image, 39) == data_of(39));
    CHECK(read(*image, 40) == std::array<u8, disc_sector_size>{}); // Past the end
}

TEST_CASE("raw sectors give their data, after the header their mode says") {
    Scratch scratch;
    for (const u8 mode : {u8{1}, u8{2}}) {
        const auto path = scratch / ("mode" + std::to_string(mode) + ".bin");
        write_file(path, raw_image(20, mode));

        const auto image = DiscImage::open(path);
        REQUIRE(image);
        CHECK_FALSE(image->dvd());
        CHECK(image->layout().sectors == 20);
        CHECK(image->layout().tracks.front().mode == mode);
        CHECK(read(*image, 3) == data_of(3));
        CHECK(read(*image, 19) == data_of(19));

        std::array<u8, disc_raw_sector_size> raw{};
        image->read_raw(5, raw);
        const auto written = raw_image(20, mode);
        CHECK(std::equal(raw.begin(), raw.end(), written.begin() + 5 * disc_raw_sector_size));
    }
}

TEST_CASE("a made-up raw sector has the sync, its address and form 1's subheader") {
    std::array<u8, disc_raw_sector_size> raw{};
    make_raw_sector(16, data_of(16), raw);

    CHECK(raw[0] == 0x00);
    CHECK(raw[1] == 0xFF);
    CHECK(raw[11] == 0x00);
    // Sector 16 is 150 + 16 frames in: 00:02:16.
    CHECK(raw[12] == 0x00);
    CHECK(raw[13] == 0x02);
    CHECK(raw[14] == 0x16);
    CHECK(raw[15] == 2);
    CHECK(raw[18] == 0x08);
    CHECK(std::equal(raw.begin() + 24, raw.begin() + 24 + 2048, data_of(16).begin()));
}

TEST_CASE("a cue sheet maps tracks across files, with pregaps and indexes") {
    Scratch scratch;
    // A data track of 30 sectors, then an audio track in a file of its own, with a two-second
    // pregap the file leaves out, then a third track after an INDEX 00 in the same file.
    write_file(scratch / "data.bin", raw_image(30, 2));
    std::vector<u8> audio(60 * disc_raw_sector_size);
    for (std::size_t i = 0; i < audio.size(); ++i) {
        audio[i] = static_cast<u8>(i / disc_raw_sector_size + 1);
    }
    write_file(scratch / "audio.bin", audio);
    {
        std::ofstream cue{scratch / "game.cue"};
        cue << "FILE \"data.bin\" BINARY\n"
               "  TRACK 01 MODE2/2352\n"
               "    INDEX 01 00:00:00\n"
               "FILE \"audio.bin\" BINARY\n"
               "  TRACK 02 AUDIO\n"
               "    PREGAP 00:02:00\n"
               "    INDEX 01 00:00:00\n"
               "  TRACK 03 AUDIO\n"
               "    INDEX 00 00:00:20\n"
               "    INDEX 01 00:00:25\n";
    }

    const auto image = DiscImage::open(scratch / "game.cue");
    REQUIRE(image);
    CHECK_FALSE(image->dvd());

    const DiscLayout& layout = image->layout();
    REQUIRE(layout.tracks.size() == 3);
    CHECK(layout.tracks[0].start == 0);
    CHECK(layout.tracks[0].mode == 2);
    CHECK(layout.tracks[1].audio);
    CHECK(layout.tracks[1].start == 30 + 150);      // After the data and the pregap
    CHECK(layout.tracks[2].start == 30 + 150 + 25); // At its INDEX 01, past INDEX 00
    CHECK(layout.sectors == 30 + 150 + 60);

    CHECK(read(*image, 29) == data_of(29));

    std::array<u8, disc_raw_sector_size> raw{};
    image->read_raw(100, raw); // Inside the pregap, which isn't in any file
    CHECK(std::ranges::all_of(raw, [](u8 byte) { return byte == 0; }));
    image->read_raw(30 + 150, raw);
    CHECK(raw[0] == 1); // The audio file's first sector
    image->read_raw(30 + 150 + 59, raw);
    CHECK(raw[0] == 60); // Its last, in track 3
}

TEST_CASE("a cue sheet's mistakes are reported") {
    Scratch scratch;
    {
        std::ofstream cue{scratch / "bad.cue"};
        cue << "FILE \"missing.bin\" BINARY\n  TRACK 01 MODE2/2352\n    INDEX 01 00:00:00\n";
    }
    CHECK_FALSE(DiscImage::open(scratch / "bad.cue"));

    write_file(scratch / "data.bin", raw_image(2, 2));
    {
        std::ofstream cue{scratch / "mode.cue"};
        cue << "FILE \"data.bin\" BINARY\n  TRACK 01 CDG\n    INDEX 01 00:00:00\n";
    }
    CHECK_FALSE(DiscImage::open(scratch / "mode.cue"));
}

TEST_CASE("a dual-layer DVD image finds its second layer from the first's volume size") {
    Scratch scratch;
    const auto path = scratch / "dual.iso";
    constexpr u32 layer0 = 300'000;
    constexpr u32 total = 500'000; // A gigabyte, more than a CD holds; sparse, so it's quick

    {
        std::ofstream out{path, std::ios::binary};
        std::array<u8, disc_sector_size> descriptor{};
        descriptor[0] = 1;
        std::memcpy(descriptor.data() + 1, "CD001", 5);
        std::memcpy(descriptor.data() + 80, &layer0, sizeof(layer0));
        out.seekp(16 * disc_sector_size);
        out.write(reinterpret_cast<const char*>(descriptor.data()), descriptor.size());
        out.seekp(std::streamoff{layer0} * disc_sector_size);
        out.write(reinterpret_cast<const char*>(descriptor.data()), descriptor.size());
    }
    fs::resize_file(path, std::uintmax_t{total} * disc_sector_size);

    const auto image = DiscImage::open(path);
    REQUIRE(image);
    CHECK(image->dvd());
    CHECK(image->layout().layer1_start == layer0);
}
