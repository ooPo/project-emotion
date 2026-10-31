#include "common/log.h"
#include "common/types.h"
#include "ee/ee_decoder.h"
#include "ee/ee_interpreter.h"
#include "ee/ee_state.h"
#include "machine/elf.h"
#include "machine/ps2.h"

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

void print_state(const EeState& state) {
    std::println("pc {:#010x}", state.pc);
    for (std::size_t reg = 1; reg < state.gpr.size(); ++reg) {
        const auto [low, high] = state.gpr[reg].dwords;
        if (low != 0 || high != 0) {
            std::println("r{:<2} {:016x} {:016x}", reg, high, low);
        }
    }
}

int run(Ps2& ps2, u64 cycles) {
    int status = 0;

    try {
        ps2.machine.run_until(cycles * ticks_per_ee_cycle);
    } catch (const std::exception& error) {
        std::println(stderr, "stopped: {}", error.what());
        status = 1;
    }

    print_state(ps2.ee.state());
    return status;
}

int usage() {
    std::println(stderr, "usage: ps2emu [options] <program.elf> [cycles]");
    std::println(stderr, "       ps2emu [options] --bios <bios.bin> [cycles]");
    std::println(stderr, "options:");
    std::println(stderr, "  --trace-io    log every device access");
    std::println(stderr, "  --trace       also log every instruction");
    return 2;
}

// Writes instructions to the log, so that they interleave with device accesses.
void trace_instructions(Ps2& ps2) {
    auto engine = std::make_unique<EeInterpreter>(ps2.bus);

    engine->set_trace_hook([](const EeState&, u32 address, u32 raw) {
        logging::trace("ee", "{:08x} {:08x} {}", address, raw, ee_op_name(decode_ee({raw})));
    });
    ps2.ee.set_engine(std::move(engine));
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
        if (trace) {
            trace_instructions(ps2);
        }
        return run(ps2, cycles);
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
    return run(ps2, cycles);
}
