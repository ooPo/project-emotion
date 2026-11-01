#include "common/log.h"
#include "common/types.h"
#include "ee/ee_decoder.h"
#include "ee/ee_interpreter.h"
#include "ee/ee_state.h"
#include "host/window.h"
#include "machine/elf.h"
#include "machine/ps2.h"

#include <SDL3/SDL_timer.h>
#include <algorithm>
#include <charconv>
#include <cstdio>
#include <exception>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <memory>
#include <print>
#include <string>
#include <string_view>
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

struct Options {
    bool window = false;
    bool progress = false;
    std::string_view dump_path;
};

int run(Ps2& ps2, u64 cycles, const Options& options) {
    int status = 0;

    try {
        if (options.window) {
            auto window = HostWindow::open("ps2emu");
            if (!window) {
                std::println(stderr, "{}", window.error());
                return 1;
            }

            const Tick limit = cycles * ticks_per_ee_cycle;

            for (Tick now = ticks_per_field; now <= limit && window->poll_events();
                 now += ticks_per_field) {
                const u64 started = SDL_GetTicks();

                ps2.machine.run_until(now);
                window->present(ps2.gs.current_frame());

                const u64 spent = SDL_GetTicks() - started;
                if (spent < milliseconds_per_field) {
                    SDL_Delay(static_cast<Uint32>(milliseconds_per_field - spent));
                }
            }
        } else if (options.progress) {
            for (u64 done = progress_interval; done < cycles; done += progress_interval) {
                ps2.machine.run_until(done * ticks_per_ee_cycle);
                std::println(stderr,
                             "{} cycles: ee {:#010x} iop {:#010x} vu0 {} {:#x} vu1 {} {:#x}", done,
                             ps2.ee.state().pc, ps2.iop.state().pc, ps2.vu0_core.running(),
                             ps2.vector_units.vu0().registers().tpc, ps2.vu1_core.running(),
                             ps2.vector_units.vu1().registers().tpc);
            }
            ps2.machine.run_until(cycles * ticks_per_ee_cycle);
        } else {
            ps2.machine.run_until(cycles * ticks_per_ee_cycle);
        }
    } catch (const std::exception& error) {
        std::println(stderr, "stopped: {}", error.what());
        status = 1;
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
    return status;
}

int usage() {
    std::println(stderr, "usage: ps2emu [options] <program.elf> [cycles]");
    std::println(stderr, "       ps2emu [options] --bios <bios.bin> [cycles]");
    std::println(stderr, "options:");
    std::println(stderr, "  --trace-io    log every device access");
    std::println(stderr, "  --trace       also log every instruction");
    std::println(stderr, "  --window      show the display in a window");
    std::println(stderr, "  --progress    print the machine's state every billion cycles");
    std::println(stderr, "  --dump-frame <path>  write the final frame as a PPM");
    return 2;
}

// Writes instructions to the log, so that they interleave with device accesses.
void trace_instructions(Ps2& ps2) {
    auto engine = std::make_unique<EeInterpreter>(ps2.bus, &ps2.vector_units);

    engine->set_trace_hook([](const EeState&, u32 address, u32 raw) {
        logging::trace("ee", "{:08x} {:08x} {}", address, raw, ee_op_name(decode_ee({raw})));
    });
    ps2.ee.set_engine(std::move(engine));
}

constexpr u32 max_console_write = 1024;

// The IOP has no console device. Its print routines are in RAM, and ps2tek lists where they land,
// so this catches their arguments. The addresses suit the BIOSes ps2tek's authors tested.
void capture_iop_console(Ps2& ps2) {
    ps2.iop.set_step_hook([&ps2, line = std::string{}](const IopState& state) mutable {
        const u32 address = state.pc & 0x1FFFFFFF;
        if (address != 0x12C48 && address != 0x1420C && address != 0x1430C) {
            return;
        }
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

    if (const auto found = std::ranges::find(args, std::string_view{"--dump-frame"});
        found != args.end()) {
        if (found + 1 == args.end()) {
            return usage();
        }
        options.dump_path = *(found + 1);
        args.erase(found, found + 2);
    }

    const bool trace = take_flag("--trace");
    const bool trace_io = take_flag("--trace-io");

    if (trace || trace_io) {
        logging::set_level(logging::Level::Trace);
    }

    const bool boot_bios = !args.empty() && args[0] == "--bios";
    const std::size_t path_index = boot_bios ? 1 : 0;

    if (args.size() <= path_index || args.size() > path_index + 2) {
        return usage();
    }

    u64 cycles = default_cycles;
    if (args.size() == path_index + 2) {
        const std::string_view text = args[path_index + 1];
        const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), cycles);
        if (error != std::errc{} || end != text.data() + text.size()) {
            return usage();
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
        Ps2 ps2 = make_ps2(*file);
        capture_iop_console(ps2);
        if (trace) {
            trace_instructions(ps2);
        }
        return run(ps2, cycles, options);
    }

    Ps2 ps2 = make_ps2();
    const auto image = load_elf(*file, ps2.bus);
    if (!image) {
        std::println(stderr, "{}", image.error());
        return 1;
    }

    if (trace) {
        trace_instructions(ps2);
    }
    ps2.ee.state().jump_to(image->entry);
    return run(ps2, cycles, options);
}
