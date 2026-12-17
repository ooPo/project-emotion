#include "app/gs_record.h"
#include "app/input_script.h"
#include "app/options.h"
#include "app/output.h"
#include "app/run.h"
#include "app/target_link.h"
#include "app/watch.h"
#include "common/log.h"
#include "common/types.h"
#include "common/usage.h"
#include "ee/ee_decoder.h"
#include "ee/ee_interpreter.h"
#include "ee/ee_state.h"
#include "iop/host_files.h"
#include "machine/elf.h"
#include "machine/ps2.h"
#include "target/target.h"

#if PS2_HAS_VULKAN
#include "gs/vulkan/gpu_drawing.h"
#endif

#include <algorithm>
#include <array>
#include <cstdlib>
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

// The kernel starts OSDSYS here, with the machine fully set up, which is the moment to swap a
// program in instead. It's where Sony's OSDSYS starts in every BIOS met. A program given with
// --elf goes by the image's own OSDSYS when that can be read, which a BIOS that isn't Sony's
// (Project Tabula's) needs.
constexpr u32 osdsys_entry = 0x00100008;

// In the playable emulator, PS2EMU_JIT can name the parts to compile, as a list of ee, vu0 and vu1,
// and the rest are interpreted: for narrowing down which JIT a fault is in.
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
    ps2.gs.use_drawing(
        [&context](Vram& vram) { return std::make_unique<GpuDrawing>(std::move(context), vram); });
#else
    (void)ps2;
    logging::debug("gs", "built without Vulkan, so drawing on the CPU");
#endif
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

// The machine the options ask for: the reference, the playable emulator or realtime.
// Gives the drive what its console's drive answered with, for a BIOS whose own console was
// asked: its model name (docs/hardware/README.md), and for a later drive its region
// (docs/discoveries.md). Any other BIOS leaves the drive's zeros.
void tell_console(Ps2& ps2, std::span<const u8> bios) {
    constexpr std::array<u8, Cdvd::region_size> scph_70011 = {
        0x00, 0x02, 0x00, 'A', 'A', 'e', 'n', 'g', 'A', 'U', 0x00, 0x00, 0x00, 0xFF, 0x00};
    const std::string version = target::rom_version(bios);
    if (version == "0110AC20000727") {
        ps2.cdvd.set_model("SCPH-30001");
    } else if (version == "0200AC20040614") {
        ps2.cdvd.set_model("SCPH-70011");
        ps2.cdvd.set_region(scph_70011);
    }
}

Ps2 make_machine(const Options& options, std::span<const u8> bios) {
    if (options.reference) {
        Ps2 ps2 = make_reference(bios);
        tell_console(ps2, bios);
        return ps2;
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
    RealtimeSettings realtime{.playable = settings,
                              .licences = options.licences.value_or(RealtimeLicences{})};
    if (options.quanta) {
        realtime.licences.granularity = *options.quanta;
    }
    Ps2 ps2 = options.realtime ? make_realtime(bios, realtime) : make_playable(bios, settings);
    use_gpu(ps2, options);
    tell_console(ps2, bios);
    return ps2;
}

// Puts in the machine what the options keep in files: the console's settings and a memory card.
void furnish(Ps2& ps2, const Options& options) {
    if (!options.config_path.empty()) {
        if (const auto saved = read_file(options.config_path);
            saved && saved->size() == ps2.cdvd.config().size()) {
            std::ranges::copy(*saved, ps2.cdvd.config().begin());
        }
    }
    const auto insert = [](MemoryCard& card, std::string_view path) {
        if (path.empty()) {
            return;
        }
        if (const auto saved = read_file(path)) {
            card.insert(*saved);
        } else {
            card.insert_blank();
        }
    };
    insert(ps2.sio2.memory_card(), options.memory_card_path);
    insert(ps2.sio2.second_memory_card(), options.second_memory_card_path);
}

// Answers ps2mcp's protocol, for as long as it's asked (docs/ps2mcp-target.md).
int be_target(const Options& options, std::span<const u8> bios) {
    constexpr Tick boot_limit = Tick{60} * 294'912'000 * ticks_per_ee_cycle;
    target::Target target{[&options, bios] { return make_machine(options, bios); },
                          options.reference  ? "reference"
                          : options.realtime ? "realtime"
                                             : "playable",
                          [&options](Ps2& ps2) {
                              furnish(ps2, options);
                              // The console takes its writes, as a loader's does on a PS2.
                              capture_iop_console(ps2, true);
                          }};
    std::println(stderr, "target: booting");
    // What the machine prints goes to the host as well as to the log.
    logging::set_sink(
        [&target](logging::Level level, std::string_view tag, std::string_view message) {
            logging::write_to_stderr(level, tag, message);
            if (tag == "console") {
                target.tty(0, message);
            } else if (tag == "iop console") {
                target.tty(1, message);
            }
        });
    if (!target.boot(boot_limit)) {
        std::println(stderr, "the BIOS didn't reach OSDSYS in a minute of its time");
        return 1;
    }
    const int status = serve_target(target, static_cast<u16>(options.target_port));
    logging::set_sink({});
    return status;
}

// Boots the BIOS, with whatever the options put in the machine first: the console's settings, a
// memory card, a disc, a saved state, a program to run once the kernel is up.
int boot_bios(const Options& options) {
    const auto bios = read_file(options.bios_path);
    if (!bios) {
        std::println(stderr, "{}", bios.error());
        return 1;
    }
    if (bios->size() > ps2_rom_size) {
        std::println(stderr, "BIOS is larger than the {} byte ROM", ps2_rom_size);
        return 1;
    }
    if (options.target_port != 0) {
        return be_target(options, *bios);
    }
    Watch watch{options};
    Ps2 ps2 = make_machine(options, *bios);
    furnish(ps2, options);
    InputScript script{options.steps};
    if (std::ranges::any_of(options.steps, &ScriptStep::second_pad)) {
        ps2.sio2.plug_second_pad();
    }
    watch.script = script.empty() ? nullptr : &script;
    script.on_step = [&watch](std::string_view step, Tick time) {
        watch.milestone(step, [time] { return time; });
    };
    if (options.watch_picture) {
        watch.picture.emplace();
    }
    if (!options.disc_path.empty() && !insert_disc(ps2, options.disc_path, watch.disc_reads())) {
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
        if (watch.script != nullptr &&
            !watch.script->load_progress(std::string{options.load_state_path} + ".script", ps2)) {
            std::println(stderr, "can't load the script's progress beside {}",
                         options.load_state_path);
            return 1;
        }
    }
    capture_iop_console(ps2, options.console_takes_writes);
    std::unique_ptr<IoDevice> iop_console_port;
    if (options.iop_console_port) {
        iop_console_port = add_iop_console_port(ps2);
    }
    ps2.iop_dmac.watch_sif = options.watch_sif;
    schedule_presses(ps2, options);
    record_gs(ps2, options.record_gs_path, options.record_gs_frames);

    std::optional<HostFiles> host_files;
    if (!options.host_path.empty()) {
        host_files.emplace(ps2.iop_bus, options.host_path);
        ps2.iop.set_import_hook([&host_files](IopState& state, std::string_view module, u32 index) {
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
    if (options.trace) {
        trace_instructions(ps2, options);
    }
    if (!program.empty()) {
        const u32 entry = rom_program_entry(*bios, "OSDSYS").value_or(osdsys_entry);
        ps2.ee.set_breakpoint(entry, [&ps2, &program, &options](EeState& state) {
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
    return run(ps2, options, watch);
}

// Starts a program on a bare machine, with no BIOS under it.
int run_bare(const Options& options) {
    const auto file = read_file(options.program_path);
    if (!file) {
        std::println(stderr, "{}", file.error());
        return 1;
    }
    Watch watch{options};
    Ps2 ps2 = make_machine(options, {});
    const auto image = load_elf(*file, ps2.bus);
    if (!image) {
        std::println(stderr, "{}", image.error());
        return 1;
    }

    if (options.trace) {
        trace_instructions(ps2, options);
    }
    ps2.ee.state().jump_to(image->entry);
    return run(ps2, options, watch);
}

} // namespace

int main(int argc, char** argv) {
    const std::vector<std::string_view> args(argv + 1, argv + argc);
    const auto options = parse_options(args);
    if (!options) {
        return options.error();
    }
    if (options->trace || options->trace_io) {
        logging::set_level(logging::Level::Trace);
    }

    const bool bios = !options->bios_path.empty();
    // A program run after the BIOS counts from when it starts, so the boot isn't counted with it.
    if (!options->usage_path.empty() && !(bios && !options->elf_path.empty())) {
        usage::enable();
    }
    // A disc started from the reset: what the BIOS's own programs ask on the way to the game
    // is noted apart from what the game asks (common/usage.h).
    if (bios && options->elf_path.empty() && options->load_state_path.empty() &&
        !options->disc_path.empty()) {
        usage::await_program();
    }
    return bios ? boot_bios(*options) : run_bare(*options);
}
