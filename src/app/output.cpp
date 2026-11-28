#include "app/output.h"

#include "machine/ps2.h"

#include <algorithm>
#include <array>
#include <format>
#include <fstream>
#include <iterator>
#include <print>

std::expected<std::vector<u8>, std::string> read_file(const std::filesystem::path& path) {
    std::ifstream file{path, std::ios::binary};
    if (!file) {
        return std::unexpected{std::format("can't open {}", path.string())};
    }
    return std::vector<u8>{std::istreambuf_iterator<char>{file}, {}};
}

void write_ram(Ps2& ps2, std::string_view path) {
    const auto ram = ps2.ram.bytes();
    std::ofstream{std::string{path} + ".ee", std::ios::binary}.write(
        reinterpret_cast<const char*>(ram.data()), static_cast<std::streamsize>(ram.size()));
    std::vector<u32> iop(ps2_iop_ram_size / 4);
    for (u32 i = 0; i < iop.size(); ++i) {
        iop[i] = ps2.iop_bus.read<u32>(i * 4);
    }
    std::ofstream{std::string{path} + ".iop", std::ios::binary}.write(
        reinterpret_cast<const char*>(iop.data()), static_cast<std::streamsize>(iop.size() * 4));
    for (u32 reg = 0; reg < 32; ++reg) {
        std::println("iop r{} {:#010x}", reg, ps2.iop.state().gpr[reg]);
    }
    constexpr std::array<const char*, 15> names = {
        "pmode",   "smode1",   "smode2",  "srfsh",    "synch1",  "synch2",   "syncv",  "dispfb1",
        "display1", "dispfb2", "display2", "extbuf", "extdata", "extwrite", "bgcolor"};
    for (u32 reg = 0; reg < names.size(); ++reg) {
        std::println("gs {} {:#018x}", names[reg], ps2.gs.privileged()[reg]);
    }
}

void write_ppm(const GsFrame& frame, std::string_view path) {
    std::ofstream file{std::filesystem::path{path}, std::ios::binary};
    file << std::format("P6 {} {} 255\n", frame.width, frame.height);
    for (const u32 pixel : frame.pixels) {
        const char rgb[] = {static_cast<char>(pixel), static_cast<char>(pixel >> 8),
                            static_cast<char>(pixel >> 16)};
        file.write(rgb, sizeof(rgb));
    }
}

void write_wav(std::span<const s16> samples, std::string_view path) {
    constexpr u32 header_after_size = 36;
    constexpr u32 channels = 2;
    constexpr u32 bytes_per_sample = sizeof(s16);

    const auto u32_bytes = [](u32 value) {
        return std::array<char, 4>{static_cast<char>(value), static_cast<char>(value >> 8),
                                   static_cast<char>(value >> 16), static_cast<char>(value >> 24)};
    };
    const auto u16_bytes = [](u32 value) {
        return std::array<char, 2>{static_cast<char>(value), static_cast<char>(value >> 8)};
    };

    std::ofstream file{std::filesystem::path{path}, std::ios::binary};
    const auto put = [&file](const auto& bytes) {
        file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    };
    const u32 data_bytes = static_cast<u32>(samples.size_bytes());

    file << "RIFF";
    put(u32_bytes(header_after_size + data_bytes));
    file << "WAVEfmt ";
    put(u32_bytes(16));
    put(u16_bytes(1)); // Uncompressed.
    put(u16_bytes(channels));
    put(u32_bytes(Spu2::sample_rate));
    put(u32_bytes(Spu2::sample_rate * channels * bytes_per_sample));
    put(u16_bytes(channels * bytes_per_sample));
    put(u16_bytes(bytes_per_sample * 8));
    file << "data";
    put(u32_bytes(data_bytes));
    file.write(reinterpret_cast<const char*>(samples.data()),
               static_cast<std::streamsize>(data_bytes));
}

void write_png(const GsFrame& frame, const std::filesystem::path& path) {
    constexpr std::size_t bytes_per_pixel = 3;
    constexpr std::size_t largest_block = 0xFFFF;

    std::array<u32, 256> crc_table{};
    for (u32 i = 0; i < crc_table.size(); ++i) {
        u32 value = i;
        for (int bit = 0; bit < 8; ++bit) {
            value = (value & 1) != 0 ? 0xEDB88320 ^ (value >> 1) : value >> 1;
        }
        crc_table[i] = value;
    }

    const auto put_u32 = [](std::string& out, u32 value) {
        for (int shift = 24; shift >= 0; shift -= 8) {
            out.push_back(static_cast<char>(value >> shift));
        }
    };

    std::ofstream file{path, std::ios::binary};
    const auto put_chunk = [&](std::string_view type, std::string_view body) {
        std::string chunk;
        put_u32(chunk, static_cast<u32>(body.size()));
        chunk += type;
        chunk += body;

        u32 crc = 0xFFFFFFFF;
        for (const char byte : std::string_view{chunk}.substr(4)) {
            crc = crc_table[(crc ^ static_cast<u8>(byte)) & 0xFF] ^ (crc >> 8);
        }
        put_u32(chunk, ~crc);
        file.write(chunk.data(), static_cast<std::streamsize>(chunk.size()));
    };

    std::string rows;
    rows.reserve((frame.width * bytes_per_pixel + 1) * frame.height);
    for (u32 y = 0; y < frame.height; ++y) {
        rows.push_back(0); // No filter.
        for (u32 x = 0; x < frame.width; ++x) {
            const u32 pixel = frame.pixels[y * frame.width + x];
            rows.push_back(static_cast<char>(pixel));
            rows.push_back(static_cast<char>(pixel >> 8));
            rows.push_back(static_cast<char>(pixel >> 16));
        }
    }

    // A zlib stream of stored blocks, which only need a checksum.
    std::string compressed{"\x78\x01", 2};
    u32 low = 1;
    u32 high = 0;
    for (const char byte : rows) {
        low = (low + static_cast<u8>(byte)) % 65521;
        high = (high + low) % 65521;
    }
    for (std::size_t at = 0; at < rows.size(); at += largest_block) {
        const std::size_t size = std::min(largest_block, rows.size() - at);
        const u32 length = static_cast<u32>(size);
        const bool last = at + size == rows.size();

        compressed.push_back(last ? 1 : 0);
        compressed.push_back(static_cast<char>(length));
        compressed.push_back(static_cast<char>(length >> 8));
        compressed.push_back(static_cast<char>(~length));
        compressed.push_back(static_cast<char>(~length >> 8));
        compressed.append(rows, at, size);
    }
    put_u32(compressed, high << 16 | low);

    std::string header;
    put_u32(header, frame.width);
    put_u32(header, frame.height);
    header.append("\x08\x02\x00\x00\x00", 5); // 8-bit RGB.

    file.write("\x89PNG\r\n\x1A\n", 8);
    put_chunk("IHDR", header);
    put_chunk("IDAT", compressed);
    put_chunk("IEND", {});
}

GsFrame as_shown_on_tv(const GsFrame& frame) {
    const u32 wanted_height = frame.width * 3 / 4;
    const u32 repeats = std::max((wanted_height + frame.height / 2) / frame.height, 1u);

    GsFrame shown{.width = frame.width, .height = frame.height * repeats, .pixels = {}};
    shown.pixels.reserve(std::size_t{shown.width} * shown.height);
    for (u32 y = 0; y < frame.height; ++y) {
        for (u32 repeat = 0; repeat < repeats; ++repeat) {
            const auto row = frame.pixels.begin() + std::size_t{y} * frame.width;
            shown.pixels.insert(shown.pixels.end(), row, row + frame.width);
        }
    }
    return shown;
}

void take_screenshot(const GsFrame& frame, std::string_view subject, Tick time) {
    if (frame.width == 0) {
        return;
    }
    const double seconds = static_cast<double>(time) / ticks_per_ee_cycle / ee_cycles_per_second;
    const std::filesystem::path folder{"screenshots"};
    std::filesystem::create_directories(folder);
    write_png(as_shown_on_tv(frame), folder / std::format("{}_{:010.3f}s.png", subject, seconds));
}

void print_state(const EeState& state) {
    std::println("pc {:#010x}", state.pc);
    for (std::size_t reg = 1; reg < state.gpr.size(); ++reg) {
        const auto [low, high] = state.gpr[reg].dwords;
        if (low != 0 || high != 0) {
            std::println("r{:<2} {:016x} {:016x}", reg, high, low);
        }
    }
}
