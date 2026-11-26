#include <cstdlib>
#include "app/input_script.h"
#include "common/log.h"
#include "common/types.h"
#include "common/usage.h"
#include "ee/ee_decoder.h"
#include "ee/ee_interpreter.h"
#include "ee/ee_jit.h"
#include "ee/ee_state.h"
#include "host/audio.h"
#include "host/window.h"
#include "iop/disc_boot.h"
#include "iop/disc_image.h"
#include "iop/host_files.h"
#include "machine/elf.h"
#include "machine/ps2.h"
#include "vu/vu_arithmetic.h"

#if PS2_HAS_VULKAN
#include "gs/vulkan/gpu_drawing.h"
#endif

#include <SDL3/SDL_timer.h>
#include <algorithm>
#include <atomic>
#include <array>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <exception>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <optional>
#include <print>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

constexpr u64 default_cycles = 1'000'000;

std::expected<std::vector<u8>, std::string> read_file(const std::filesystem::path& path) {
    std::ifstream file{path, std::ios::binary};
    if (!file) {
        return std::unexpected{std::format("can't open {}", path.string())};
    }
    return std::vector<u8>{std::istreambuf_iterator<char>{file}, {}};
}

// EE RAM and IOP RAM, as they stand at the end of a run, for disassembling where a program
// stopped, and the IOP's registers, which the end of a run doesn't otherwise print.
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

// Writes a frame as a binary PPM, which needs no libraries to produce or read.
void write_ppm(const GsFrame& frame, std::string_view path) {
    std::ofstream file{std::filesystem::path{path}, std::ios::binary};
    file << std::format("P6 {} {} 255\n", frame.width, frame.height);
    for (const u32 pixel : frame.pixels) {
        const char rgb[] = {static_cast<char>(pixel), static_cast<char>(pixel >> 8),
                            static_cast<char>(pixel >> 16)};
        file.write(rgb, sizeof(rgb));
    }
}

// Writes interleaved stereo samples as a WAV file.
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

// Writes a frame as an uncompressed PNG, which any image viewer can open.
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

// A TV shows every picture at 4:3, however many lines it has. A field-sized frame needs each line
// doubled to look right, so this repeats lines by whole numbers only.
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

constexpr double ee_cycles_per_second = 294'912'000.0;

// Saves the current frame in screenshots/, named by its subject and the guest time it was taken,
// in seconds, so that a run's pictures sort in order and never share a name.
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

// One field, which is how often a window shows a new frame.
constexpr Tick ticks_per_field = 262 * Gs::ticks_per_line;
constexpr u64 milliseconds_per_field = 17;

constexpr u64 progress_interval = 1'000'000'000;
constexpr u64 press_cycles = 300'000'000;

struct ScriptedPress {
    Pad::Button button;
    u64 cycle;
};

struct ScriptedStick {
    Pad::Stick stick;
    u8 x;
    u8 y;
    u64 cycle;
    u64 duration;
};

struct Options {
    bool window = false;
    bool progress = false;
    bool reference = false; // One domain, the interpreters and every measured timing
    bool realtime = false;  // The realtime machine: the playable one with its licences
    bool threaded = true;    // The playable emulator's: off with --one-thread
    bool jit = true;         // The playable emulator's: off with --interpreter
    bool unit_costs = false; // The JIT charging one cycle an instruction, to check its work
    bool gpu_gs = true; // Where there's a Vulkan device
    bool exact_floats = false;
    bool stats = false;
    u64 lookahead = 0; // In EE cycles, or none for the default
    u64 cut_steps = 0; // A seed for cutting the domains' steps at random, or none
    std::optional<Granularity> quanta; // Realtime's steps, from --quanta
    std::vector<ScriptedPress> presses;
    std::vector<ScriptedStick> sticks;
    std::vector<ScriptStep> steps;
    bool watch_picture = false; // Print when the picture settles, moves and changes
    std::string_view dump_path;
    std::string_view ram_dump_path;
    std::string_view usage_path;
    std::string_view audio_dump_path;
    std::string_view save_state_path;
    u64 save_state_cycle = 0;
    std::string_view load_state_path;
    std::string_view screenshot_subject;
    u64 screenshot_interval = 0;
    std::string_view record_gs_path;
    u64 record_gs_frames = 0;
    std::string_view config_path;
    std::string_view memory_card_path;
    std::string_view disc_path;
    std::string_view elf_path;
    std::string_view host_path;
    std::string_view stop_on; // Stop once a console line holds this
    // A picture taken a while after the first console line holding some text, so that runs
    // whose timing differs can be compared at the same point in what the guest did.
    std::string_view milestone;
    u64 milestone_after = 0;
    std::string_view milestone_path;
};

// The kernel starts OSDSYS here, with the machine fully set up, which is the moment to swap a
// program in instead.
constexpr u32 osdsys_entry = 0x00100008;

// Writes every GS register write, as scripts/gs-frame's probe commands, until `frames` FINISH
// writes, which samples make once a frame. The same file then runs on a PS2 and through
// gs-replay, so whole frames can be compared with the hardware's.
void record_gs(Ps2& ps2, const Options& options) {
    if (options.record_gs_path.empty()) {
        return;
    }
    auto file =
        std::make_shared<std::ofstream>(std::string{options.record_gs_path}, std::ios::binary);
    file->write("GSPROBE1", 8);
    const auto write = [&file](u8 address, u64 value) {
        const std::array<u64, 3> command{1, address, value};
        file->write(reinterpret_cast<const char*>(command.data()), sizeof(command));
    };

    // What the GS already holds, for a recording that starts partway, as from a saved state:
    // every page of VRAM that isn't all zero, since the playback clears VRAM first, then the
    // drawing registers. TEX0 goes without its CLUT load; the CLUT buffer itself isn't restored.
    constexpr u32 pages = 512;
    constexpr u32 vram_width_units = 32; // 2048 32-bit pixels across, 512 down
    Vram& vram = ps2.gs.vram();
    for (u32 page = 0; page < pages; ++page) {
        const u32 left = page % vram_width_units * 64;
        const u32 top = page / vram_width_units * 32;
        bool used = false;
        for (u32 y = top; y < top + 32 && !used; ++y) {
            for (u32 x = left; x < left + 64 && !used; ++x) {
                used = vram.read_pixel(Psm::Ct32, 0, vram_width_units, x, y) != 0;
            }
        }
        if (!used) {
            continue;
        }
        write(Gs::reg_bitbltbuf, u64{vram_width_units} << 48);
        write(Gs::reg_trxpos, (u64{left} << 32) | (u64{top} << 48));
        write(Gs::reg_trxreg, 64 | (u64{32} << 32));
        write(Gs::reg_trxdir, 0);
        for (u32 y = top; y < top + 32; ++y) {
            for (u32 x = left; x < left + 64; x += 2) {
                write(Gs::reg_hwreg,
                      vram.read_pixel(Psm::Ct32, 0, vram_width_units, x, y) |
                          (u64{vram.read_pixel(Psm::Ct32, 0, vram_width_units, x + 1, y)} << 32));
            }
        }
    }
    constexpr u64 without_clut_load = ~(u64{7} << 61);
    // Both contexts' drawing registers, then the shared ones, PRIM last.
    constexpr std::array<u8, 39> restored = {
        0x01, 0x02, 0x03, 0x0A, 0x06, 0x07, 0x08, 0x09, 0x14, 0x15, 0x18, 0x19, 0x1A,
        0x1B, 0x1C, 0x22, 0x34, 0x35, 0x36, 0x37, 0x3B, 0x3D, 0x40, 0x41, 0x42, 0x43,
        0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4A, 0x4B, 0x4C, 0x4D, 0x4E, 0x4F, 0x00};
    for (const u8 address : restored) {
        const u64 value = ps2.gs.general_register(address);
        write(address, address == 0x06 || address == 0x07 ? value & without_clut_load : value);
    }

    constexpr u8 reg_finish = 0x61;
    ps2.gs.on_register_write = [file, frames = options.record_gs_frames](u8 address,
                                                                          u64 value) mutable {
        if (frames == 0) {
            return;
        }
        const std::array<u64, 3> command{1, address, value};
        file->write(reinterpret_cast<const char*>(command.data()), sizeof(command));
        if (address == reg_finish && --frames == 0) {
            file->flush();
        }
    };
}

// Set once a console line holds --stop-on's text, from whichever thread printed it.
std::atomic<bool> stop_seen = false;
// The guest time of the first milestone holding --milestone-frame's text, once it comes.
constexpr Tick no_milestone = ~Tick{0};
std::atomic<Tick> milestone_seen = no_milestone;

// A milestone: a console line, or the first read of a file on the disc. `time` gives its guest
// time.
void note_milestone(const Options& options, std::string_view text,
                    const std::function<Tick()>& time) {
    if (!options.milestone.empty() && milestone_seen == no_milestone &&
        text.find(options.milestone) != std::string_view::npos) {
        milestone_seen = time();
    }
}

// The --step script, if any, which hears what the guest does from any domain's thread.
InputScript* input_script = nullptr;

// With --watch-picture, the picture as each field ends: when it settles, starts to move and
// changes sharply, as a step waiting on it would see, for scripts/recipe-steps.
struct PictureLog {
    PictureWatch watch;
    bool still = false;

    void look(const GsFrame& frame, Tick now) {
        watch.look(frame, now);
        const bool now_still = watch.still_since() < now;
        if (now_still != still) {
            std::println("stats: picture at {} cycles: {}",
                         (now_still ? watch.still_since() : now) / ticks_per_ee_cycle,
                         now_still ? "still" : "moving");
        }
        if (watch.changed()) {
            std::println("stats: picture at {} cycles: change", now / ticks_per_ee_cycle);
        }
        still = now_still;
    }
};
std::optional<PictureLog> picture_log;

void note_console(const Options& options, std::string_view tag, std::string_view message,
                  const std::function<Tick()>& time) {
    if (tag != "console" && tag != "iop console") {
        return;
    }
    if (input_script != nullptr) {
        input_script->heard_line(message, time());
    }
    if (!options.stop_on.empty() && message.find(options.stop_on) != std::string_view::npos) {
        stop_seen = true;
    }
    note_milestone(options, message, time);
}

// Tells of each read of a file on a disc, with its guest time and whether it's the file's first:
// milestones a game reaches, such as a film or a level loading, where it prints nothing.
using FileRead = std::function<void(std::string_view path, Tick time, bool first)>;

class DiscReads {
public:
    DiscReads(std::vector<DiscFile> files, const Scheduler& scheduler, FileRead file_read)
        : files_{std::move(files)}, read_(files_.size()), scheduler_{scheduler},
          file_read_{std::move(file_read)} {
        std::ranges::sort(files_, {}, &DiscFile::first);
    }

    // From now: inserting the disc reads it, to find its program, before the guest does.
    void start() { started_ = true; }

    void read(u32 sector) {
        if (!started_) {
            return;
        }
        const auto after = std::ranges::upper_bound(files_, sector, {}, &DiscFile::first);
        if (after == files_.begin()) {
            return;
        }
        const auto file = std::prev(after);
        const auto index = static_cast<std::size_t>(file - files_.begin());
        if (sector - file->first < std::max<u32>(file->sectors, 1)) {
            file_read_(file->path, scheduler_.now(), !read_[index]);
            read_[index] = true;
        }
    }

private:
    std::vector<DiscFile> files_;
    std::vector<bool> read_;
    const Scheduler& scheduler_;
    FileRead file_read_;
    bool started_ = false;
};

// Reads of the disc's files, printed with --stats and watched for --milestone-frame.
FileRead disc_milestones(const Options& options) {
    if (!options.stats && options.milestone.empty() && input_script == nullptr) {
        return {};
    }
    return [&options](std::string_view path, Tick time, bool first) {
        if (input_script != nullptr) {
            input_script->heard_read(path, time);
        }
        if (!first) {
            return;
        }
        if (options.stats) {
            std::println("stats: disc at {} cycles: {}", time / ticks_per_ee_cycle, path);
            std::fflush(stdout); // Whole, among stderr's lines in the same log
        }
        note_milestone(options, path, [time] { return time; });
    };
}

// An .iso, a raw .bin or a .cue sheet. Images of plain sectors too big for a CD are DVDs.
// `first_read`, if any, hears of each read of a file.
bool insert_disc(Ps2& ps2, const std::filesystem::path& path, FileRead first_read) {
    auto opened = DiscImage::open(path);
    if (!opened) {
        std::println(stderr, "{}", opened.error());
        return false;
    }
    auto image = std::make_shared<const DiscImage>(std::move(*opened));
    std::shared_ptr<DiscReads> reads;
    if (first_read) {
        // The drive is the IOP's, so its domain's time is a read's.
        const Scheduler& scheduler = ps2.machine.scheduler(ps2.machine.domains() > 1 ? 1 : 0);
        reads = std::make_shared<DiscReads>(
            list_disc_files([&image](u32 sector, std::span<u8> out) { image->read(sector, out); }),
            scheduler, std::move(first_read));
    }
    ps2.cdvd.insert_disc(
        image->dvd() ? Cdvd::DiscType::Ps2Dvd : Cdvd::DiscType::Ps2Cd,
        [image, reads](u32 sector, std::span<u8> out) {
            if (reads) {
                reads->read(sector);
            }
            image->read(sector, out);
        },
        image->layout(),
        [image, reads](u32 sector, std::span<u8> out) {
            if (reads) {
                reads->read(sector);
            }
            image->read_raw(sector, out);
        });
    if (reads) {
        reads->start();
    }
    return true;
}

// Keys for a keyboard in the shape of a controller. SDL reports upper-case key names.
std::optional<Pad::Button> button_for_key(std::string_view key) {
    constexpr std::array<std::pair<std::string_view, Pad::Button>, 16> keys = {{
        {"Up", Pad::Button::Up},
        {"Down", Pad::Button::Down},
        {"Left", Pad::Button::Left},
        {"Right", Pad::Button::Right},
        {"X", Pad::Button::Cross},
        {"Z", Pad::Button::Circle},
        {"A", Pad::Button::Square},
        {"S", Pad::Button::Triangle},
        {"Return", Pad::Button::Start},
        {"Backspace", Pad::Button::Select},
        {"Q", Pad::Button::L1},
        {"W", Pad::Button::R1},
        {"1", Pad::Button::L2},
        {"2", Pad::Button::R2},
        {"3", Pad::Button::L3},
        {"4", Pad::Button::R3},
    }};

    for (const auto& [text, button] : keys) {
        if (text == key) {
            return button;
        }
    }
    return std::nullopt;
}

// Keys that push the sticks all the way: IJKL for the left, and TFGH for the right.
class StickKeys {
public:
    void update(std::string_view key, bool pressed, Pad& pad) {
        for (std::size_t i = 0; i < keys_.size(); ++i) {
            if (keys_[i] == key) {
                held_[i] = pressed;
                const std::size_t side = i / keys_per_stick * keys_per_stick;
                const auto [x, y] = position(side);
                pad.set_stick(side == 0 ? Pad::Stick::Left : Pad::Stick::Right, x, y);
            }
        }
    }

private:
    static constexpr std::size_t keys_per_stick = 4;
    static constexpr std::array<std::string_view, 8> keys_ = {"J", "L", "I", "K",
                                                              "F", "H", "T", "G"};

    static u8 axis(bool low, bool high) {
        if (low == high) {
            return Pad::stick_centre;
        }
        return low ? u8{0} : u8{255};
    }

    std::pair<u8, u8> position(std::size_t side) const {
        return {axis(held_[side], held_[side + 1]), axis(held_[side + 2], held_[side + 3])};
    }

    std::array<bool, 8> held_{};
};

// Reads <left|right>:<x>,<y>@<cycle>+<cycles>, with the position from 0 to 255 on each axis.
std::optional<ScriptedStick> parse_stick(std::string_view text) {
    const std::size_t colon = text.find(':');
    if (colon == std::string_view::npos) {
        return std::nullopt;
    }

    const std::string_view name = text.substr(0, colon);
    if (name != "left" && name != "right") {
        return std::nullopt;
    }

    ScriptedStick result{name == "left" ? Pad::Stick::Left : Pad::Stick::Right, 0, 0, 0, 0};
    const char* at = text.data() + colon + 1;
    const char* const end = text.data() + text.size();

    const auto number = [&](auto& value, char after) {
        const auto [next, error] = std::from_chars(at, end, value);
        if (error != std::errc{} || (after != 0 && (next == end || *next != after))) {
            return false;
        }
        at = after != 0 ? next + 1 : next;
        return true;
    };

    if (!number(result.x, ',') || !number(result.y, '@') || !number(result.cycle, '+') ||
        !number(result.duration, 0) || at != end) {
        return std::nullopt;
    }
    return result;
}

// In the playable emulator, PS2EMU_JIT can name the parts to compile, as a list of ee, vu0 and vu1, and the
// rest are interpreted: for narrowing down which JIT a fault is in.
bool jit_part(std::string_view part) {
    const char* parts = std::getenv("PS2EMU_JIT");
    if (parts == nullptr) {
        return true;
    }
    const std::string_view list{parts};
    std::size_t at = 0;
    while (at <= list.size()) {
        const std::size_t comma = list.find(',', at);
        const std::string_view item =
            list.substr(at, comma == std::string_view::npos ? std::string_view::npos : comma - at);
        if (item == part) {
            return true;
        }
        if (comma == std::string_view::npos) {
            break;
        }
        at = comma + 1;
    }
    return false;
}

// Draws on the GPU, where there's a Vulkan device: the one part of the playable emulator that
// make_playable() leaves to the program.
void use_gpu(Ps2& ps2, const Options& options) {
    if (!options.gpu_gs) {
        return;
    }
#if PS2_HAS_VULKAN
    std::unique_ptr<VulkanContext> context = VulkanContext::create();
    if (!context) {
        logging::info("gs", "no Vulkan device to draw with, so drawing on the CPU");
        return;
    }
    logging::info("gs", "drawing on {}", context->device_name());
    ps2.gs.use_drawing([&context](Vram& vram) {
        return std::make_unique<GpuDrawing>(std::move(context), vram);
    });
#else
    (void)ps2;
    logging::debug("gs", "built without Vulkan, so drawing on the CPU");
#endif
}

// Holds and releases buttons at fixed cycles, so that a boot without a window can get past menus.
void schedule_presses(Ps2& ps2, const Options& options) {
    for (const ScriptedStick& move : options.sticks) {
        Scheduler& scheduler = ps2.iop_scheduler;
        Pad& pad = ps2.sio2.pad();

        if (move.cycle * ticks_per_ee_cycle < ps2.machine.latest_time()) {
            continue;
        }

        scheduler.schedule(move.cycle * ticks_per_ee_cycle,
                           [&pad, move] { pad.set_stick(move.stick, move.x, move.y); });
        scheduler.schedule((move.cycle + move.duration) * ticks_per_ee_cycle, [&pad, move] {
            pad.set_stick(move.stick, Pad::stick_centre, Pad::stick_centre);
        });
    }

    for (const ScriptedPress& press : options.presses) {
        Scheduler& scheduler = ps2.iop_scheduler;
        Pad& pad = ps2.sio2.pad();
        const Pad::Button button = press.button;

        if (press.cycle * ticks_per_ee_cycle < ps2.machine.latest_time()) {
            continue; // It falls before a loaded state.
        }

        scheduler.schedule(press.cycle * ticks_per_ee_cycle,
                           [&pad, button] { pad.set_button(button, true); });
        scheduler.schedule((press.cycle + press_cycles) * ticks_per_ee_cycle,
                           [&pad, button] { pad.set_button(button, false); });
    }
}

// Runs to `target`, stopping to save the machine if that falls on the way.
class Runner {
public:
    Runner(Ps2& ps2, const Options& options)
        : ps2_{ps2}, milestone_path_{options.milestone_path},
          milestone_after_{options.milestone_after * ticks_per_ee_cycle},
          save_path_{options.save_state_path},
          save_at_{options.save_state_cycle * ticks_per_ee_cycle},
          subject_{options.screenshot_subject},
          interval_{options.screenshot_interval * ticks_per_ee_cycle} {
        if (interval_ != 0) {
            next_screenshot_ = (ps2.machine.latest_time() / interval_ + 1) * interval_;
        }
    }

    void run_until(Tick target) {
        run_to_milestone(target);
        while (interval_ != 0 && next_screenshot_ <= target) {
            run_and_save(next_screenshot_);
            take_screenshot(ps2_.gs.current_frame(), subject_, next_screenshot_);
            next_screenshot_ += interval_;
        }
        run_and_save(target);
    }

private:
    // Runs in hundredths of a second until the milestone's line comes, then to the picture's
    // time, if they're before `target`.
    void run_to_milestone(Tick target);

    // Runs field by field while the --step script waits on something, carrying out each step
    // as its trigger comes. The fields are counted from boot, so a resumed run looks at the same
    // times.
    void run_scripted(Tick target) {
        while ((input_script != nullptr && !input_script->finished()) || picture_log) {
            const Tick now = ps2_.machine.latest_time();
            const Tick field_end = (now / ticks_per_field + 1) * ticks_per_field;
            if (field_end > target) {
                break;
            }
            ps2_.machine.run_until(field_end);
            if (input_script != nullptr) {
                input_script->advance(ps2_, field_end);
            }
            if (picture_log) {
                picture_log->look(ps2_.gs.current_frame(), field_end);
            }
        }
        ps2_.machine.run_until(target);
    }

    void run_and_save(Tick target) {
        if (!save_path_.empty() && target >= save_at_) {
            run_scripted(save_at_);

            const std::vector<u8> state = ps2_.machine.save_state();
            std::ofstream file{std::filesystem::path{save_path_}, std::ios::binary};

            file.write(reinterpret_cast<const char*>(state.data()),
                       static_cast<std::streamsize>(state.size()));
            std::println(stderr, "saved {} bytes at cycle {}, {}", state.size(),
                         ps2_.machine.latest_time() / ticks_per_ee_cycle,
                         ps2_.machine.saved_portable() ? "for any layout"
                                                       : "for these domains only");
            if (input_script != nullptr) {
                input_script->save_progress(std::string{save_path_} + ".script");
            }
            save_path_ = {};
        }
        run_scripted(target);
    }

    Ps2& ps2_;
    std::string_view milestone_path_; // Cleared once the picture is taken
    Tick milestone_after_;
    std::string_view save_path_;
    Tick save_at_;
    std::string_view subject_;
    Tick interval_;
    Tick next_screenshot_ = 0;
};

// Reports how fast a run went, and how each thread spent its time, so that the slowest part
// stands out. A thread's time is running its domain, or waiting for the others.
void print_stats(const Ps2& ps2, Tick guest, std::chrono::nanoseconds wall) {
    const auto seconds = [](std::chrono::nanoseconds time) {
        return std::chrono::duration<double>(time).count();
    };
    const double host = seconds(wall);
    const double cycles = static_cast<double>(guest / ticks_per_ee_cycle);
    const auto share = [host](double part) { return host > 0 ? 100.0 * part / host : 0.0; };

    std::println("stats: {:.0f} cycles in {:.2f} s, {:.1f}% of real speed", cycles, host,
                 100.0 * cycles / ee_cycles_per_second / host);

    const std::size_t domains = ps2.machine.domains();
    constexpr std::array<std::string_view, 4> names = {"EE", "IOP", "graphics", "GS"};
    const std::size_t gs_domain = domains == 4 ? 3 : 0;
    const GsDrawing::HostTime drawing = ps2.gs.drawing_time();
    const auto clock = ps2.machine.clock_stats();

    // What the game itself managed, in guest time: a game that slows down in guest time can
    // look no different above.
    const Gs::Pictures pictures = ps2.gs.pictures();
    const double guest_seconds = cycles / ee_cycles_per_second;
    std::println("stats: guest     {} fields, {} new pictures, {:.1f} pictures per second",
                 pictures.fields, pictures.new_pictures,
                 guest_seconds > 0 ? static_cast<double>(pictures.new_pictures) / guest_seconds
                                   : 0.0);

    for (std::size_t domain = 0; domain < domains; ++domain) {
        const double running = clock ? seconds(clock->running[domain]) : host;
        const std::string_view name = domains == 1 ? "machine" : names[domain];
        std::print("stats: {:<9} running {:6.2f} s {:5.1f}%, waiting {:6.2f} s {:5.1f}%", name,
                   running, share(running), host - running, share(host - running));
        if (domain == gs_domain) {
            std::print(", of its running {:.2f} s waiting for drawing", seconds(drawing.waiting));
        }
        std::println("");
    }

    const double drawn = seconds(drawing.drawing);
    std::println("stats: drawing   {} threads, {:.2f} s of work, {:.1f}% of each thread",
                 drawing.threads, drawn, share(drawn / drawing.threads));

    if (clock) {
        // Why the EE's domain waited: held back by a follower too far behind, counted by the one
        // furthest behind, or reading another domain that hadn't caught up.
        std::print("stats: EE held   {:.2f} s, behind", seconds(clock->held));
        for (std::size_t domain = 1; domain < domains; ++domain) {
            std::print(" {} {}", names[domain], clock->held_by[domain]);
        }
        std::println(" times");
        std::print("stats: EE reads  {:.2f} s waiting,", seconds(clock->reading));
        for (std::size_t domain = 1; domain < domains; ++domain) {
            std::print(" {} {} of {}", names[domain], clock->read_waits[domain],
                       clock->reads[domain]);
        }
        std::println("");
        // Why each follower's thread waited: for the domain whose time held it back.
        for (std::size_t domain = 1; domain < domains && domain < clock->waited_on.size();
             ++domain) {
            std::print("stats: {:8} waited", names[domain]);
            for (std::size_t other = 0; other < domains; ++other) {
                std::print(" {} {:.2f} s", other == domain ? "target" : names[other],
                           seconds(clock->waited_on[domain][other]));
            }
            std::println("");
        }
        std::print("stats: messages ");
        for (std::size_t domain = 0; domain < domains; ++domain) {
            std::print(" {} {}", names[domain], clock->messages[domain]);
        }
        std::println(" sent");
    }

    for (const auto& [name, count] : ps2.ee.engine().counts()) {
        std::println("stats: EE engine {} {}", count, name);
    }
}

void Runner::run_to_milestone(Tick target) {
    constexpr Tick slice = 2'949'120 * ticks_per_ee_cycle;
    while (!milestone_path_.empty()) {
        const Tick seen = milestone_seen;
        if (seen != no_milestone) {
            const Tick at = std::max(seen + milestone_after_, ps2_.machine.latest_time());
            if (at > target) {
                return;
            }
            run_and_save(at);
            write_ppm(ps2_.gs.current_frame(), milestone_path_);
            std::println(stderr, "milestone at cycle {}, picture at cycle {}",
                         seen / ticks_per_ee_cycle, at / ticks_per_ee_cycle);
            milestone_path_ = {};
            return;
        }
        const Tick now = ps2_.machine.latest_time();
        if (now >= target) {
            return;
        }
        run_and_save(std::min(target, (now / slice + 1) * slice));
    }
}

int run(Ps2& ps2, u64 cycles, const Options& options) {
    int status = 0;
    // A console line's guest time. A line comes from the EE's domain or the IOP's, on its
    // thread, so that domain's time is the line's. The EE's console is a device, which brings
    // its time up to date; the IOP's is caught from inside a run, so it needs the exact time.
    Scheduler& ee_scheduler = ps2.machine.scheduler(0);
    const Iop& iop = ps2.iop;
    const auto line_time = [&ee_scheduler, &iop](std::string_view tag) {
        return tag == "console" ? ee_scheduler.now() : iop.exact_time();
    };
    if (!options.stop_on.empty() || !options.milestone.empty() || input_script != nullptr) {
        logging::set_sink([&options, line_time](logging::Level level, std::string_view tag,
                                                std::string_view message) {
            logging::write_to_stderr(level, tag, message);
            note_console(options, tag, message, [&] { return line_time(tag); });
        });
    }
    const Tick started_at = ps2.machine.latest_time();
    const auto run_started = std::chrono::steady_clock::now();
    if (options.stats) {
        ps2.machine.time_host();
        ps2.gs.count_pictures();
        // Each console line with the guest time it came at, such as when a disc's program
        // loaded.
        logging::set_sink([&options, line_time](logging::Level level, std::string_view tag,
                                                std::string_view message) {
            logging::write_to_stderr(level, tag, message);
            note_console(options, tag, message, [&] { return line_time(tag); });
            if (tag == "console" || tag == "iop console") {
                std::println("stats: {} at {} cycles: {}", tag,
                             line_time(tag) / ticks_per_ee_cycle, message);
                std::fflush(stdout); // Whole, among stderr's lines in the same log
            }
        });
    }
    Runner runner{ps2, options};
    std::vector<s16> recorded;

    const auto record = [&](s16 left, s16 right) {
        if (!options.audio_dump_path.empty()) {
            recorded.push_back(left);
            recorded.push_back(right);
        }
    };

    ps2.spu2.on_sample = record;

    try {
        if (options.window) {
            auto window = HostWindow::open("ps2emu");
            if (!window) {
                std::println(stderr, "{}", window.error());
                return 1;
            }

            // Declared after the window, because closing the window shuts SDL down.
            std::optional<HostAudio> audio;

            if (auto opened = HostAudio::open(Spu2::sample_rate)) {
                audio.emplace(std::move(*opened));
                ps2.spu2.on_sample = [&](s16 left, s16 right) {
                    record(left, right);
                    audio->play(left, right);
                };
            } else {
                std::println(stderr, "no sound: {}", opened.error());
            }

            const Tick limit = cycles * ticks_per_ee_cycle;

            StickKeys stick_keys;

            const auto on_key = [&ps2, &stick_keys](std::string_view key, bool pressed) {
                if (const auto button = button_for_key(key)) {
                    ps2.sio2.pad().set_button(*button, pressed);
                }
                stick_keys.update(key, pressed, ps2.sio2.pad());
            };

            const Tick first = ps2.machine.latest_time() + ticks_per_field;

            for (Tick now = first; now <= limit && window->poll_events(on_key);
                 now += ticks_per_field) {
                const u64 started = SDL_GetTicks();

                runner.run_until(now);
                window->present(ps2.gs.current_frame());

                const u64 spent = SDL_GetTicks() - started;
                if (spent < milliseconds_per_field) {
                    SDL_Delay(static_cast<Uint32>(milliseconds_per_field - spent));
                }
            }
            ps2.spu2.on_sample = {};
        } else if (options.progress) {
            for (u64 done = progress_interval; done < cycles; done += progress_interval) {
                runner.run_until(done * ticks_per_ee_cycle);
                const GsFrame frame = ps2.gs.current_frame();
                std::println(stderr, "{} cycles: ee {:#010x} iop {:#010x} frame {:#018x}", done,
                             ps2.ee.state().pc, ps2.iop.state().pc,
                             frame.width != 0 ? hash_frame(frame) : 0);
            }
            runner.run_until(cycles * ticks_per_ee_cycle);
        } else if (!options.stop_on.empty()) {
            // In slices of a hundredth of a second, stopping after the one the line came in.
            constexpr u64 slice = 2'949'120;
            const Tick limit = cycles * ticks_per_ee_cycle;
            Tick at = ps2.machine.latest_time();
            while (at < limit && !stop_seen) {
                at = std::min<Tick>(limit, (at / ticks_per_ee_cycle + slice) * ticks_per_ee_cycle);
                runner.run_until(at);
            }
            if (stop_seen) {
                std::println(stderr, "stopped on \"{}\" at cycle {}", options.stop_on,
                             ps2.machine.latest_time() / ticks_per_ee_cycle);
            }
        } else {
            runner.run_until(cycles * ticks_per_ee_cycle);
        }
    } catch (const std::exception& error) {
        std::println(stderr, "stopped: {}", error.what());
        status = 1;
    }

    if (options.stats) {
        print_stats(ps2, ps2.machine.latest_time() - started_at,
                    std::chrono::steady_clock::now() - run_started);
    }
    // A step that never came is where a recipe broke, so it's said whatever else is printed.
    if (input_script != nullptr) {
        if (const auto waiting = input_script->waiting()) {
            std::println("script: step {} still waiting: {}", waiting->first, waiting->second);
        }
    }

    ps2.spu2.on_sample = {};
    if (!options.audio_dump_path.empty()) {
        write_wav(recorded, options.audio_dump_path);
    }

    if (!options.memory_card_path.empty()) {
        const auto image = ps2.sio2.memory_card().image();
        std::ofstream file{std::filesystem::path{options.memory_card_path}, std::ios::binary};
        file.write(reinterpret_cast<const char*>(image.data()),
                   static_cast<std::streamsize>(image.size()));
    }

    if (!options.config_path.empty()) {
        const auto config = ps2.cdvd.config();
        std::ofstream file{std::filesystem::path{options.config_path}, std::ios::binary};
        file.write(reinterpret_cast<const char*>(config.data()),
                   static_cast<std::streamsize>(config.size()));
    }

    print_state(ps2.ee.state());
    std::println("iop pc {:#010x}", ps2.iop.state().pc);

    const GsFrame frame = ps2.gs.current_frame();
    if (frame.width != 0) {
        std::println("frame {}x{} hash {:#018x}", frame.width, frame.height, hash_frame(frame));
    }
    if (!options.dump_path.empty()) {
        write_ppm(frame, options.dump_path);
    }
    if (!options.ram_dump_path.empty()) {
        write_ram(ps2, options.ram_dump_path);
    }
    if (!options.usage_path.empty() && !usage::save(options.usage_path)) {
        std::println(stderr, "can't write {}", options.usage_path);
    }
    logging::set_sink({}); // It refers to the machine, which goes with the caller
    input_script = nullptr;
    return status;
}

int print_usage() {
    std::println(stderr, "usage: ps2emu [options] <program.elf> [cycles]");
    std::println(stderr, "       ps2emu [options] --bios <bios.bin> [cycles]");
    std::println(stderr, "options:");
    std::println(stderr, "  --trace-io    log every device access");
    std::println(stderr, "  --trace       also log every instruction");
    std::println(stderr, "  --reference   run the reference: one domain, interpreted, with every");
    std::println(stderr, "                timing measured on a PS2, exact floats and the software");
    std::println(stderr, "                GS (docs/layers.md); slow. Without it, the playable");
    std::println(stderr, "                emulator runs: four domains on threads, the JITs, the GPU");
    std::println(stderr, "  --realtime    run the realtime machine: the playable emulator with the");
    std::println(stderr, "                licences docs/realtime-mode.md lists, looser for speed");
    std::println(stderr, "  --quanta vif1=N,vu1=N,path1=N,gif=N,dmac=N,catch-up=word|event");
    std::println(stderr,
                 "                realtime's steps an event, to measure them (granularity.md)");
    std::println(stderr, "  --window      show the display in a window");
    std::println(stderr, "  --progress    print the machine's state every billion cycles");
    std::println(stderr, "  --one-thread  run the playable emulator's domains all on one thread,");
    std::println(stderr, "                which gives the same results, more slowly");
    std::println(stderr, "  --interpreter  interpret EE and VU code instead of compiling it,");
    std::println(stderr, "                charging a cycle an instruction");
    std::println(stderr, "  --unit-costs  charge the JIT's code a cycle an EE instruction, as the");
    std::println(stderr, "                interpreter does, so that the results match it");
    std::println(stderr, "  --stats       report the speed, and where host time went");
    std::println(stderr, "  --exact-floats  round VU floats exactly as the PS2 does, more slowly");
    std::println(stderr, "  --software-gs  draw on the CPU instead of the GPU");
    std::println(stderr, "  --elf <path>  with --bios, run a program once the kernel is up");
    std::println(stderr, "  --host <folder>  serve the host: device from a folder");
    std::println(stderr, "  --stop-on <text>  stop once a line of the EE's or IOP's console holds "
                         "<text>, the cycles a timeout");
    std::println(stderr, "  --milestone-frame <text> <cycles> <path>  write the frame shown <cycles> "
                         "after the first line of the EE's or IOP's console, the first read "
                         "of a file on the disc or the first --step, as \"step <n>: ...\", "
                         "holding <text>, as a PPM");
    std::println(stderr, "  --step <step>  a step of input, waiting for something the game does: "
                         "see src/app/input_script.h");
    std::println(stderr, "  --watch-picture  print when the picture settles, moves and changes");
    std::println(stderr, "  --config <path>  keep the console's settings in a file");
    std::println(stderr, "  --memcard <path>  keep a memory card in slot 1 in a file");
    std::println(stderr, "  --lookahead <cycles>  how far domains may run apart, which only");
    std::println(stderr, "                software sensitive to their timing should notice");
    std::println(stderr, "  --cut-steps <seed>  cut the domains' steps short at random points from");
    std::println(stderr, "                <seed>, which must change nothing but the speed");
    std::println(stderr, "  --disc <path>  put a disc image in the drive: .iso, .bin or .cue");
    std::println(stderr, "  --press <button>@<cycle>  press a controller button, and repeat");
    std::println(stderr, "  --dump-frame <path>  write the final frame as a PPM");
    std::println(stderr, "  --dump-ram <path>  write EE RAM to <path>.ee and IOP RAM to <path>.iop,");
    std::println(stderr, "                     with the IOP's and the GS's display registers, for");
    std::println(stderr, "                     looking into a stop");
    std::println(stderr, "  --dump-audio <path>  write everything played as a WAV file");
    std::println(stderr, "  --usage <path>  write which hardware features the program used, for");
    std::println(stderr, "                  scripts/usage; with --elf, from when the program starts");
    std::println(stderr,
                 "  --stick <left|right>:<x>,<y>@<cycle>+<cycles>  hold a stick, each axis");
    std::println(stderr, "                                 from 0 to 255, with 128 at rest");
    std::println(stderr, "  --screenshots <name>@<cycles>  save a picture every so many cycles");
    std::println(stderr, "  --record-gs <path>@<frames>  record GS register writes as probe commands,");
    std::println(stderr, "                               up to so many FINISH writes");
    std::println(stderr, "  --save-state <path>@<cycle>  save the machine on reaching a cycle");
    std::println(stderr, "  --load-state <path>  with --bios, start from a saved machine, given");
    std::println(stderr, "                       the same --disc; [cycles] is still a total");
    return 2;
}

// Writes instructions to the log, so that they interleave with device accesses.
void trace_instructions(Ps2& ps2, const Options& options) {
    auto engine = std::make_unique<EeInterpreter>(ps2.bus, &ps2.vector_units);
    engine->use_timing(options.reference);

    engine->set_trace_hook([](const EeState&, u32 address, u32 raw) {
        logging::trace("ee", "{:08x} {:08x} {}", address, raw, ee_op_name(decode_ee({raw})));
    });
    ps2.ee.set_engine(std::move(engine));
}

constexpr u32 max_console_write = 1024;

// The IOP has no console device. Its print routines are in RAM, and ps2tek lists where they land,
// so this catches their arguments. The addresses suit the BIOSes ps2tek's authors tested.
void capture_iop_console(Ps2& ps2) {
    ps2.iop.watch({0x12C48, 0x1420C, 0x1430C},
                  [&ps2, line = std::string{}](const IopState& state) mutable {
                      // Other code can land at these addresses once modules move around.
                      if (state.gpr[6] > max_console_write) {
                          return;
                      }
                      for (u32 i = 0; i < state.gpr[6]; ++i) {
                          const char c = static_cast<char>(ps2.iop_bus.read<u8>(state.gpr[5] + i));
                          if (c == '\r') {
                              continue;
                          }
                          if (c != '\n') {
                              line.push_back(c);
                              continue;
                          }
                          logging::info("iop console", "{}", line);
                          line.clear();
                      }
                  });
}

} // namespace

int main(int argc, char** argv) {
    std::vector<std::string_view> args(argv + 1, argv + argc);

    const auto take_flag = [&](std::string_view flag) {
        const auto found = std::ranges::find(args, flag);
        if (found == args.end()) {
            return false;
        }
        args.erase(found);
        return true;
    };

    Options options;
    options.window = take_flag("--window");
    options.progress = take_flag("--progress");
    options.reference = take_flag("--reference");
    options.realtime = take_flag("--realtime");
    options.threaded = !take_flag("--one-thread") && !options.reference;
    options.jit = !take_flag("--interpreter") && !options.reference;
    options.unit_costs = take_flag("--unit-costs");
    options.gpu_gs = !take_flag("--software-gs") && !options.reference;
    options.stats = take_flag("--stats");
    options.watch_picture = take_flag("--watch-picture");
    // The vector units' floats are done with the host's SIMD unless asked to be bit-exact.
    options.exact_floats = take_flag("--exact-floats");

    for (auto found = std::ranges::find(args, std::string_view{"--press"}); found != args.end();
         found = std::ranges::find(args, std::string_view{"--press"})) {
        if (found + 1 == args.end()) {
            return print_usage();
        }

        const std::string_view text = *(found + 1);
        const std::size_t at = text.find('@');
        const auto button = button_named(text.substr(0, at));
        u64 cycle = 0;

        if (at == std::string_view::npos || !button ||
            std::from_chars(text.data() + at + 1, text.data() + text.size(), cycle).ec !=
                std::errc{}) {
            return print_usage();
        }
        options.presses.push_back({*button, cycle});
        args.erase(found, found + 2);
    }

    for (auto found = std::ranges::find(args, std::string_view{"--step"}); found != args.end();
         found = std::ranges::find(args, std::string_view{"--step"})) {
        if (found + 1 == args.end()) {
            return print_usage();
        }
        auto step = parse_step(*(found + 1));
        if (!step) {
            std::println(stderr, "{}", step.error());
            return 1;
        }
        options.steps.push_back(std::move(*step));
        args.erase(found, found + 2);
    }

    for (auto found = std::ranges::find(args, std::string_view{"--stick"}); found != args.end();
         found = std::ranges::find(args, std::string_view{"--stick"})) {
        if (found + 1 == args.end()) {
            return print_usage();
        }

        const auto stick = parse_stick(*(found + 1));
        if (!stick) {
            return print_usage();
        }
        options.sticks.push_back(*stick);
        args.erase(found, found + 2);
    }

    if (const auto found = std::ranges::find(args, std::string_view{"--host"});
        found != args.end()) {
        if (found + 1 == args.end()) {
            return print_usage();
        }
        options.host_path = *(found + 1);
        args.erase(found, found + 2);
    }

    if (const auto found = std::ranges::find(args, std::string_view{"--stop-on"});
        found != args.end()) {
        if (found + 1 == args.end()) {
            return print_usage();
        }
        options.stop_on = *(found + 1);
        args.erase(found, found + 2);
    }

    if (const auto found = std::ranges::find(args, std::string_view{"--milestone-frame"});
        found != args.end()) {
        if (args.end() - found < 4) {
            return print_usage();
        }
        options.milestone = *(found + 1);
        options.milestone_after = std::stoull(std::string{*(found + 2)});
        options.milestone_path = *(found + 3);
        args.erase(found, found + 4);
    }

    if (const auto found = std::ranges::find(args, std::string_view{"--elf"});
        found != args.end()) {
        if (found + 1 == args.end()) {
            return print_usage();
        }
        options.elf_path = *(found + 1);
        args.erase(found, found + 2);
    }

    if (const auto found = std::ranges::find(args, std::string_view{"--disc"});
        found != args.end()) {
        if (found + 1 == args.end()) {
            return print_usage();
        }
        options.disc_path = *(found + 1);
        args.erase(found, found + 2);
    }

    if (const auto found = std::ranges::find(args, std::string_view{"--lookahead"});
        found != args.end()) {
        if (found + 1 == args.end()) {
            return print_usage();
        }
        const std::string_view text = *(found + 1);
        const auto [end, error] =
            std::from_chars(text.data(), text.data() + text.size(), options.lookahead);
        if (error != std::errc{} || end != text.data() + text.size() || options.lookahead == 0) {
            return print_usage();
        }
        args.erase(found, found + 2);
    }

    if (const auto found = std::ranges::find(args, std::string_view{"--cut-steps"});
        found != args.end()) {
        if (found + 1 == args.end()) {
            return print_usage();
        }
        const std::string_view text = *(found + 1);
        const auto [end, error] =
            std::from_chars(text.data(), text.data() + text.size(), options.cut_steps);
        if (error != std::errc{} || end != text.data() + text.size() || options.cut_steps == 0) {
            return print_usage();
        }
        args.erase(found, found + 2);
    }

    // --quanta vif1=512,path1=64,...: realtime's steps, to measure them (docs/granularity.md).
    if (const auto found = std::ranges::find(args, std::string_view{"--quanta"});
        found != args.end()) {
        if (found + 1 == args.end()) {
            return print_usage();
        }
        Granularity g = RealtimeLicences{}.granularity;
        std::string_view list = *(found + 1);
        while (!list.empty()) {
            const std::size_t comma = list.find(',');
            const std::string_view item = list.substr(0, comma);
            list = comma == std::string_view::npos ? std::string_view{} : list.substr(comma + 1);
            const std::size_t equals = item.find('=');
            if (equals == std::string_view::npos) {
                return print_usage();
            }
            const std::string_view name = item.substr(0, equals);
            const std::string_view text = item.substr(equals + 1);
            if (name == "catch-up") {
                if (text != "word" && text != "event") {
                    return print_usage();
                }
                g.vu1_catch_up_each_word = text == "word";
                continue;
            }
            u32 value = 0;
            const auto [end, error] =
                std::from_chars(text.data(), text.data() + text.size(), value);
            if (error != std::errc{} || end != text.data() + text.size() || value == 0) {
                return print_usage();
            }
            if (name == "vif1") {
                g.vif1_words = value;
            } else if (name == "vu1") {
                g.vu1_burst_cycles = value;
            } else if (name == "path1") {
                g.path1_quadwords = value;
            } else if (name == "gif") {
                g.gif_quadwords = value;
            } else if (name == "dmac") {
                g.dmac_quadwords = value;
            } else {
                return print_usage();
            }
        }
        options.quanta = g;
        args.erase(found, found + 2);
    }

    if (const auto found = std::ranges::find(args, std::string_view{"--memcard"});
        found != args.end()) {
        if (found + 1 == args.end()) {
            return print_usage();
        }
        options.memory_card_path = *(found + 1);
        args.erase(found, found + 2);
    }

    if (const auto found = std::ranges::find(args, std::string_view{"--config"});
        found != args.end()) {
        if (found + 1 == args.end()) {
            return print_usage();
        }
        options.config_path = *(found + 1);
        args.erase(found, found + 2);
    }

    if (const auto found = std::ranges::find(args, std::string_view{"--screenshots"});
        found != args.end()) {
        if (found + 1 == args.end()) {
            return print_usage();
        }

        const std::string_view text = *(found + 1);
        const std::size_t at = text.rfind('@');
        if (at == std::string_view::npos) {
            return print_usage();
        }

        const char* end = text.data() + text.size();
        if (std::from_chars(text.data() + at + 1, end, options.screenshot_interval).ptr != end ||
            options.screenshot_interval == 0) {
            return print_usage();
        }
        options.screenshot_subject = text.substr(0, at);
        args.erase(found, found + 2);
    }

    if (const auto found = std::ranges::find(args, std::string_view{"--record-gs"});
        found != args.end()) {
        if (found + 1 == args.end()) {
            return print_usage();
        }
        const std::string_view text = *(found + 1);
        const std::size_t at = text.rfind('@');
        const char* end = text.data() + text.size();
        if (at == std::string_view::npos ||
            std::from_chars(text.data() + at + 1, end, options.record_gs_frames).ptr != end ||
            options.record_gs_frames == 0) {
            return print_usage();
        }
        options.record_gs_path = text.substr(0, at);
        args.erase(found, found + 2);
    }

    if (const auto found = std::ranges::find(args, std::string_view{"--save-state"});
        found != args.end()) {
        if (found + 1 == args.end()) {
            return print_usage();
        }

        const std::string_view text = *(found + 1);
        const std::size_t at = text.rfind('@');
        if (at == std::string_view::npos) {
            return print_usage();
        }

        const char* end = text.data() + text.size();
        if (std::from_chars(text.data() + at + 1, end, options.save_state_cycle).ptr != end) {
            return print_usage();
        }
        options.save_state_path = text.substr(0, at);
        args.erase(found, found + 2);
    }

    if (const auto found = std::ranges::find(args, std::string_view{"--load-state"});
        found != args.end()) {
        if (found + 1 == args.end()) {
            return print_usage();
        }
        options.load_state_path = *(found + 1);
        args.erase(found, found + 2);
    }

    if (const auto found = std::ranges::find(args, std::string_view{"--dump-audio"});
        found != args.end()) {
        if (found + 1 == args.end()) {
            return print_usage();
        }
        options.audio_dump_path = *(found + 1);
        args.erase(found, found + 2);
    }

    if (const auto found = std::ranges::find(args, std::string_view{"--dump-ram"});
        found != args.end()) {
        if (found + 1 == args.end()) {
            return print_usage();
        }
        options.ram_dump_path = *(found + 1);
        args.erase(found, found + 2);
    }

    if (const auto found = std::ranges::find(args, std::string_view{"--dump-frame"});
        found != args.end()) {
        if (found + 1 == args.end()) {
            return print_usage();
        }
        options.dump_path = *(found + 1);
        args.erase(found, found + 2);
    }

    if (const auto found = std::ranges::find(args, std::string_view{"--usage"});
        found != args.end()) {
        if (found + 1 == args.end()) {
            return print_usage();
        }
        options.usage_path = *(found + 1);
        args.erase(found, found + 2);
    }

    if (options.reference && (options.lookahead != 0 || options.unit_costs || options.cut_steps != 0)) {
        std::println(stderr, "--reference runs one domain, interpreted, with the measured timing, "
                             "so it takes no --lookahead, --unit-costs or --cut-steps");
        return 1;
    }
    if (options.quanta && !options.realtime) {
        std::println(stderr, "--quanta sets the realtime machine's steps, so it needs --realtime");
        return 1;
    }
    if (options.reference && options.realtime) {
        std::println(stderr, "--reference and --realtime are different machines; choose one");
        return 1;
    }
    if (options.unit_costs && !options.jit) {
        std::println(stderr, "--unit-costs is the JIT's, so it can't go with --interpreter");
        return 1;
    }

    const bool trace = take_flag("--trace");
    const bool trace_io = take_flag("--trace-io");

    if (trace || trace_io) {
        logging::set_level(logging::Level::Trace);
    }

    const auto make_machine = [&options](std::span<const u8> bios) {
        if (options.reference) {
            return make_reference(bios);
        }
        const bool jit_ee = options.jit && jit_part("ee");
        PlayableSettings settings{.jit_ee = jit_ee,
                                  .jit_vu0 = options.jit && jit_part("vu0"),
                                  .jit_vu1 = options.jit && jit_part("vu1"),
                                  .unit_costs = options.unit_costs && jit_ee,
                                  .threaded = options.threaded,
                                  .exact_floats = options.exact_floats,
                                  .lookahead = MachineBuilder::default_window,
                                  .cut_steps = 0,
                                  .granularity = PlayableSettings{}.granularity};
        if (options.lookahead != 0) {
            settings.lookahead = options.lookahead * ticks_per_ee_cycle;
        }
        settings.cut_steps = options.cut_steps;
        RealtimeSettings realtime{.playable = settings, .licences = {}};
        if (options.quanta) {
            realtime.licences.granularity = *options.quanta;
        }
        Ps2 ps2 = options.realtime ? make_realtime(bios, realtime) : make_playable(bios, settings);
        use_gpu(ps2, options);
        return ps2;
    };
    const bool boot_bios = !args.empty() && args[0] == "--bios";

    // A program run after the BIOS counts from when it starts, so the boot isn't counted with it.
    if (!options.usage_path.empty() && !(boot_bios && !options.elf_path.empty())) {
        usage::enable();
    }
    const std::size_t path_index = boot_bios ? 1 : 0;

    if (args.size() <= path_index || args.size() > path_index + 2) {
        return print_usage();
    }

    u64 cycles = default_cycles;
    if (args.size() == path_index + 2) {
        const std::string_view text = args[path_index + 1];
        const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), cycles);
        if (error != std::errc{} || end != text.data() + text.size()) {
            return print_usage();
        }
    }

    const auto file = read_file(args[path_index]);
    if (!file) {
        std::println(stderr, "{}", file.error());
        return 1;
    }

    if (boot_bios) {
        if (file->size() > ps2_rom_size) {
            std::println(stderr, "BIOS is larger than the {} byte ROM", ps2_rom_size);
            return 1;
        }
        Ps2 ps2 = make_machine(*file);
        if (!options.config_path.empty()) {
            if (const auto saved = read_file(options.config_path);
                saved && saved->size() == ps2.cdvd.config().size()) {
                std::ranges::copy(*saved, ps2.cdvd.config().begin());
            }
        }
        if (!options.memory_card_path.empty()) {
            const auto saved = read_file(options.memory_card_path);
            if (saved) {
                ps2.sio2.memory_card().insert(*saved);
            } else {
                ps2.sio2.memory_card().insert_blank();
            }
        }
        InputScript script{options.steps};
        input_script = script.empty() ? nullptr : &script;
        script.on_step = [&options](std::string_view step, Tick time) {
            note_milestone(options, step, [time] { return time; });
        };
        if (options.watch_picture) {
            picture_log.emplace();
        }
        if (!options.disc_path.empty() &&
            !insert_disc(ps2, options.disc_path, disc_milestones(options))) {
            std::println(stderr, "can't open {}", options.disc_path);
            return 1;
        }
        if (!options.load_state_path.empty()) {
            const auto state = read_file(options.load_state_path);
            if (!state) {
                std::println(stderr, "{}", state.error());
                return 1;
            }
            try {
                ps2.machine.load_state(*state);
            } catch (const StateError& error) {
                std::println(stderr, "can't load {}: {}", options.load_state_path, error.what());
                return 1;
            }
            // How far the script got, saved beside the state.
            if (input_script != nullptr &&
                !input_script->load_progress(std::string{options.load_state_path} + ".script",
                                             ps2)) {
                std::println(stderr, "can't load the script's progress beside {}",
                             options.load_state_path);
                return 1;
            }
        }
        capture_iop_console(ps2);
        schedule_presses(ps2, options);
        record_gs(ps2, options);

        std::optional<HostFiles> host_files;
        if (!options.host_path.empty()) {
            host_files.emplace(ps2.iop_bus, options.host_path);
            ps2.iop.set_import_hook(
                [&host_files](IopState& state, std::string_view module, u32 index) {
                    return host_files->handle(state, module, index);
                });
        }

        std::vector<u8> program;
        if (!options.elf_path.empty()) {
            const auto elf = read_file(options.elf_path);
            if (!elf) {
                std::println(stderr, "{}", elf.error());
                return 1;
            }
            program = *elf;
        }
        if (trace) {
            trace_instructions(ps2, options);
        }
        if (!program.empty()) {
            ps2.ee.set_breakpoint(osdsys_entry, [&ps2, &program, &options](EeState& state) {
                if (!options.usage_path.empty()) {
                    usage::enable();
                }
                const auto image = load_elf(program, ps2.bus);
                if (!image) {
                    throw std::runtime_error{image.error()};
                }
                state.jump_to(image->entry);
            });
        }
        return run(ps2, cycles, options);
    }

    Ps2 ps2 = make_machine({});
    const auto image = load_elf(*file, ps2.bus);
    if (!image) {
        std::println(stderr, "{}", image.error());
        return 1;
    }

    if (trace) {
        trace_instructions(ps2, options);
    }
    ps2.ee.state().jump_to(image->entry);
    return run(ps2, cycles, options);
}
