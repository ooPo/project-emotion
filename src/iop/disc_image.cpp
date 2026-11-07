#include "iop/disc_image.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <format>
#include <fstream>
#include <sstream>

namespace {

constexpr std::uintmax_t largest_cd = 900'000'000;
constexpr std::array<u8, 12> sync_pattern = {0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
                                             0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00};
constexpr std::size_t header_size = 16;    // Sync and header
constexpr std::size_t subheader_size = 8;  // Mode 2's, twice over
constexpr u32 frames_per_second = 75;
constexpr u32 lead_in_frames = 150;        // Sector 0 is at 00:02:00
constexpr u32 volume_descriptor_sector = 16;

constexpr u8 to_bcd(u32 value) {
    return static_cast<u8>(((value / 10) << 4) | (value % 10));
}

bool is_volume_descriptor(std::span<const u8> sector) {
    return sector[0] == 1 && std::memcmp(sector.data() + 1, "CD001", 5) == 0;
}

} // namespace

struct DiscImage::File {
    std::ifstream stream;
    u64 size = 0;
};

void make_raw_sector(u32 sector, std::span<const u8> data, std::span<u8> out) {
    std::ranges::fill(out, u8{0});
    std::ranges::copy(sync_pattern, out.begin());
    const u32 address = sector + lead_in_frames;
    out[12] = to_bcd(address / (60 * frames_per_second));
    out[13] = to_bcd(address / frames_per_second % 60);
    out[14] = to_bcd(address % frames_per_second);
    out[15] = 2;
    // Form 1 data, in both copies of the subheader.
    out[18] = 0x08;
    out[22] = 0x08;
    std::ranges::copy(data.first(std::min(data.size(), disc_sector_size)),
                      out.begin() + header_size + subheader_size);
}

const DiscImage::Extent* DiscImage::extent_for(u32 sector) const {
    const auto after = std::ranges::upper_bound(extents_, sector, {}, &Extent::first);
    if (after == extents_.begin()) {
        return nullptr;
    }
    const Extent& extent = *(after - 1);
    return sector < extent.first + extent.count ? &extent : nullptr;
}

void DiscImage::read_bytes(const Extent& extent, u32 sector, std::span<u8> out) const {
    std::ranges::fill(out, u8{0});
    File& file = *files_[extent.file];
    file.stream.clear();
    file.stream.seekg(static_cast<std::streamoff>(extent.offset + u64{sector - extent.first} *
                                                                      extent.sector_size));
    file.stream.read(reinterpret_cast<char*>(out.data()),
                     static_cast<std::streamsize>(std::min<std::size_t>(out.size(),
                                                                        extent.sector_size)));
}

void DiscImage::read(u32 sector, std::span<u8> out) const {
    std::ranges::fill(out, u8{0});
    const Extent* extent = extent_for(sector);
    if (extent == nullptr || extent->gap) {
        return;
    }
    std::array<u8, disc_raw_sector_size> bytes;
    read_bytes(*extent, sector, bytes);

    std::size_t at = 0;
    if (extent->sector_size == 2336) {
        at = subheader_size;
    } else if (extent->sector_size == disc_raw_sector_size && !extent->audio) {
        // The sector's own header says its mode, which can differ from the track's.
        at = bytes[15] == 1 ? header_size : header_size + subheader_size;
    }
    std::copy_n(bytes.begin() + static_cast<std::ptrdiff_t>(at),
                std::min(out.size(), disc_sector_size), out.begin());
}

void DiscImage::read_raw(u32 sector, std::span<u8> out) const {
    std::ranges::fill(out, u8{0});
    const Extent* extent = extent_for(sector);
    if (extent == nullptr || extent->gap) {
        return;
    }
    if (extent->sector_size == disc_raw_sector_size) {
        read_bytes(*extent, sector, out);
        return;
    }
    std::array<u8, disc_raw_sector_size> bytes;
    read_bytes(*extent, sector, bytes);
    if (extent->sector_size == 2336) {
        make_raw_sector(sector, {}, out);
        std::copy_n(bytes.begin(), 2336, out.begin() + header_size);
    } else {
        make_raw_sector(sector, std::span{bytes}.first(disc_sector_size), out);
    }
}

namespace {

struct CueTrack {
    u32 number = 0;
    u32 sector_size = 2352;
    u8 mode = 1;
    bool audio = false;
    u32 pregap = 0;
    u32 postgap = 0;
    std::optional<u32> index0;
    std::optional<u32> index1;
};

struct CueFile {
    std::filesystem::path path;
    std::vector<CueTrack> tracks;
};

std::optional<u32> parse_msf(const std::string& text) {
    u32 minutes = 0;
    u32 seconds = 0;
    u32 frames = 0;
    char colon1 = 0;
    char colon2 = 0;
    std::istringstream in{text};
    if (!(in >> minutes >> colon1 >> seconds >> colon2 >> frames) || colon1 != ':' ||
        colon2 != ':') {
        return std::nullopt;
    }
    return (minutes * 60 + seconds) * frames_per_second + frames;
}

std::string upper(std::string text) {
    std::ranges::transform(text, text.begin(),
                           [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    return text;
}

} // namespace

std::expected<DiscImage, std::string> parse_cue(const std::filesystem::path& path) {
    std::ifstream in{path};
    if (!in) {
        return std::unexpected{std::format("can't open {}", path.string())};
    }

    std::vector<CueFile> files;
    std::string line;
    while (std::getline(in, line)) {
        std::istringstream words{line};
        std::string keyword;
        words >> keyword;
        keyword = upper(keyword);
        if (keyword == "FILE") {
            std::string rest;
            std::getline(words >> std::ws, rest);
            std::string name;
            std::string type;
            if (!rest.empty() && rest.front() == '"') {
                const auto close = rest.find('"', 1);
                if (close == std::string::npos) {
                    return std::unexpected{std::format("{}: unclosed name: {}", path.string(), line)};
                }
                name = rest.substr(1, close - 1);
                type = rest.substr(close + 1);
            } else {
                std::istringstream parts{rest};
                parts >> name >> type;
            }
            std::istringstream type_words{type};
            type_words >> type;
            if (upper(type) != "BINARY") {
                return std::unexpected{
                    std::format("{}: only BINARY files are supported: {}", path.string(), line)};
            }
            files.push_back({path.parent_path() / name, {}});
        } else if (keyword == "TRACK") {
            if (files.empty()) {
                return std::unexpected{std::format("{}: a track before any file", path.string())};
            }
            CueTrack track;
            std::string mode;
            words >> track.number >> mode;
            mode = upper(mode);
            if (mode == "AUDIO") {
                track.audio = true;
            } else if (mode == "MODE1/2048") {
                track.sector_size = 2048;
            } else if (mode == "MODE1/2352") {
                track.sector_size = 2352;
            } else if (mode == "MODE2/2352") {
                track.mode = 2;
            } else if (mode == "MODE2/2336") {
                track.mode = 2;
                track.sector_size = 2336;
            } else if (mode == "MODE2/2048") {
                track.mode = 2;
                track.sector_size = 2048;
            } else {
                return std::unexpected{
                    std::format("{}: unsupported track mode: {}", path.string(), line)};
            }
            files.back().tracks.push_back(track);
        } else if (keyword == "INDEX" || keyword == "PREGAP" || keyword == "POSTGAP") {
            if (files.empty() || files.back().tracks.empty()) {
                return std::unexpected{
                    std::format("{}: {} outside a track", path.string(), keyword)};
            }
            CueTrack& track = files.back().tracks.back();
            u32 index = 0;
            if (keyword == "INDEX") {
                words >> index;
            }
            std::string time;
            words >> time;
            const std::optional<u32> frames = parse_msf(time);
            if (!frames) {
                return std::unexpected{std::format("{}: bad time: {}", path.string(), line)};
            }
            if (keyword == "PREGAP") {
                track.pregap = *frames;
            } else if (keyword == "POSTGAP") {
                track.postgap = *frames;
            } else if (index == 0) {
                track.index0 = *frames;
            } else if (index == 1) {
                track.index1 = *frames;
            }
        }
    }

    DiscImage image;
    u32 cursor = 0;
    for (const CueFile& cue_file : files) {
        auto file = std::make_shared<DiscImage::File>();
        file->stream.open(cue_file.path, std::ios::binary);
        if (!file->stream) {
            return std::unexpected{std::format("can't open {}", cue_file.path.string())};
        }
        file->size = std::filesystem::file_size(cue_file.path);
        const auto file_index = static_cast<u32>(image.files_.size());
        image.files_.push_back(file);

        u64 offset = 0;
        for (std::size_t i = 0; i < cue_file.tracks.size(); ++i) {
            const CueTrack& track = cue_file.tracks[i];
            if (!track.index1) {
                return std::unexpected{
                    std::format("{}: track {} has no INDEX 01", path.string(), track.number)};
            }
            const u32 first = track.index0.value_or(*track.index1);
            if (i == 0) {
                offset = u64{first} * track.sector_size;
            }

            u32 count = 0;
            if (i + 1 < cue_file.tracks.size()) {
                const CueTrack& next = cue_file.tracks[i + 1];
                count = next.index0.value_or(next.index1.value_or(first)) - first;
            } else if (file->size > offset) {
                count = static_cast<u32>((file->size - offset + track.sector_size - 1) /
                                         track.sector_size);
            }

            if (track.pregap != 0) {
                image.extents_.push_back({.first = cursor, .count = track.pregap, .gap = true});
                cursor += track.pregap;
            }
            image.layout_.tracks.push_back({.number = track.number,
                                            .audio = track.audio,
                                            .mode = track.mode,
                                            .start = cursor + (*track.index1 - first)});
            image.extents_.push_back({.first = cursor,
                                      .count = count,
                                      .file = file_index,
                                      .offset = offset,
                                      .sector_size = track.sector_size,
                                      .audio = track.audio,
                                      .mode = track.mode});
            cursor += count;
            offset += u64{count} * track.sector_size;
            if (track.postgap != 0) {
                image.extents_.push_back({.first = cursor, .count = track.postgap, .gap = true});
                cursor += track.postgap;
            }
        }
    }
    if (image.layout_.tracks.empty()) {
        return std::unexpected{std::format("{}: no tracks", path.string())};
    }
    image.layout_.sectors = cursor;
    return image;
}

std::expected<DiscImage, std::string> DiscImage::open(const std::filesystem::path& path) {
    if (upper(path.extension().string()) == ".CUE") {
        return parse_cue(path);
    }

    auto file = std::make_shared<File>();
    file->stream.open(path, std::ios::binary);
    if (!file->stream) {
        return std::unexpected{std::format("can't open {}", path.string())};
    }
    file->size = std::filesystem::file_size(path);

    std::array<u8, header_size> start{};
    file->stream.read(reinterpret_cast<char*>(start.data()), start.size());
    const bool raw = file->size % disc_raw_sector_size == 0 &&
                     std::equal(sync_pattern.begin(), sync_pattern.end(), start.begin());

    DiscImage image;
    image.files_.push_back(file);
    const u32 sector_size = raw ? static_cast<u32>(disc_raw_sector_size)
                                : static_cast<u32>(disc_sector_size);
    const auto count = static_cast<u32>((file->size + sector_size - 1) / sector_size);
    const u8 mode = raw && start[15] == 1 ? u8{1} : u8{2};
    image.extents_.push_back({.first = 0, .count = count, .sector_size = sector_size, .mode = mode});
    image.layout_.sectors = count;
    image.layout_.tracks.push_back({.number = 1, .mode = raw ? mode : u8{1}, .start = 0});
    image.dvd_ = !raw && file->size > largest_cd;

    // A dual-layer DVD image holds both layers, one after the other. The first layer's volume
    // descriptor gives its size, and the second layer starts with one of its own.
    if (image.dvd_) {
        std::array<u8, disc_sector_size> sector{};
        image.read(volume_descriptor_sector, sector);
        if (is_volume_descriptor(sector)) {
            u32 layer0 = 0;
            std::memcpy(&layer0, sector.data() + 80, sizeof(layer0));
            if (layer0 > volume_descriptor_sector && layer0 < count) {
                image.read(layer0, sector);
                if (is_volume_descriptor(sector)) {
                    image.layout_.layer1_start = layer0;
                }
            }
        }
    }
    return image;
}
