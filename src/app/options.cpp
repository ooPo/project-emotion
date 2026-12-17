#include "app/options.h"

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <format>
#include <print>
#include <string>
#include <utility>

namespace {

using Values = std::span<const std::string_view>;

// An option: its name, its values as the usage shows them, one word for each, what it does, and
// a function that takes the values into the options, or says they can't be read.
struct Option {
    std::string_view name;
    std::string_view values;
    std::string_view help;
    bool (*take)(Options&, Values);
    bool repeats = false; // May be given more than once
};

// A whole number, with nothing after it.
bool number(std::string_view text, auto& value) {
    const char* const end = text.data() + text.size();
    const auto [stopped, error] = std::from_chars(text.data(), end, value);
    return error == std::errc{} && stopped == end;
}

template <bool Options::* member, bool value = true> bool flag(Options& options, Values) {
    options.*member = value;
    return true;
}

template <std::string_view Options::* member> bool text(Options& options, Values values) {
    options.*member = values[0];
    return true;
}

// A number that must be given as more than nothing, as nothing is the option left out.
template <u64 Options::* member> bool positive(Options& options, Values values) {
    return number(values[0], options.*member) && options.*member != 0;
}

// <text>@<number>, split at the last @.
template <std::string_view Options::* name, u64 Options::* count, bool may_be_zero = false>
bool text_at_number(Options& options, Values values) {
    const std::size_t at = values[0].rfind('@');
    if (at == std::string_view::npos || !number(values[0].substr(at + 1), options.*count) ||
        (options.*count == 0 && !may_be_zero)) {
        return false;
    }
    options.*name = values[0].substr(0, at);
    return true;
}

bool press(Options& options, Values values) {
    const std::size_t at = values[0].find('@');
    if (at == std::string_view::npos) {
        return false;
    }
    const auto button = button_named(values[0].substr(0, at));
    u64 cycle = 0;
    if (!button || !number(values[0].substr(at + 1), cycle)) {
        return false;
    }
    options.presses.push_back({*button, cycle});
    return true;
}

// <left|right>:<x>,<y>@<cycle>+<cycles>, with the position from 0 to 255 on each axis.
bool stick(Options& options, Values values) {
    const std::string_view all = values[0];
    const std::size_t colon = all.find(':');
    if (colon == std::string_view::npos) {
        return false;
    }

    const std::string_view name = all.substr(0, colon);
    if (name != "left" && name != "right") {
        return false;
    }

    ScriptedStick result{name == "left" ? Pad::Stick::Left : Pad::Stick::Right, 0, 0, 0, 0};
    const char* at = all.data() + colon + 1;
    const char* const end = all.data() + all.size();

    const auto next = [&](auto& value, char after) {
        const auto [stopped, error] = std::from_chars(at, end, value);
        if (error != std::errc{} || (after != 0 && (stopped == end || *stopped != after))) {
            return false;
        }
        at = after != 0 ? stopped + 1 : stopped;
        return true;
    };

    if (!next(result.x, ',') || !next(result.y, '@') || !next(result.cycle, '+') ||
        !next(result.duration, 0) || at != end) {
        return false;
    }
    options.sticks.push_back(result);
    return true;
}

bool step(Options& options, Values values) {
    auto parsed = parse_step(values[0]);
    if (!parsed) {
        std::println(stderr, "{}", parsed.error());
        return false;
    }
    options.steps.push_back(std::move(*parsed));
    return true;
}

bool milestone_frame(Options& options, Values values) {
    options.milestone = values[0];
    options.milestone_path = values[2];
    return number(values[1], options.milestone_after);
}

bool licences(Options& options, Values values) {
    options.licences = licences_named(values[0]);
    return options.licences.has_value();
}

// vif1=512,path1=64,...: realtime's steps, to measure them (docs/granularity.md).
bool quanta(Options& options, Values values) {
    Granularity granularity = RealtimeLicences{}.granularity;
    std::string_view list = values[0];
    while (!list.empty()) {
        const std::size_t comma = list.find(',');
        const std::string_view item = list.substr(0, comma);
        list = comma == std::string_view::npos ? std::string_view{} : list.substr(comma + 1);
        const std::size_t equals = item.find('=');
        if (equals == std::string_view::npos) {
            return false;
        }
        const std::string_view name = item.substr(0, equals);
        const std::string_view value = item.substr(equals + 1);
        if (name == "catch-up") {
            if (value != "word" && value != "event") {
                return false;
            }
            granularity.vu1_catch_up_each_word = value == "word";
            continue;
        }
        constexpr std::pair<std::string_view, u32 Granularity::*> steps[] = {
            {"vif1", &Granularity::vif1_words},       {"vu1", &Granularity::vu1_burst_cycles},
            {"path1", &Granularity::path1_quadwords}, {"gif", &Granularity::gif_quadwords},
            {"dmac", &Granularity::dmac_quadwords},
        };
        const auto found =
            std::ranges::find(steps, name, [](const auto& each) { return each.first; });
        u32 count = 0;
        if (found == std::end(steps) || !number(value, count) || count == 0) {
            return false;
        }
        granularity.*found->second = count;
    }
    options.quanta = granularity;
    return true;
}

constexpr Option table[] = {
    {"--bios", "<bios.bin>", "boot a BIOS, rather than start a program on a bare machine",
     text<&Options::bios_path>},
    {"--elf", "<path>", "with --bios, run a program once the kernel is up",
     text<&Options::elf_path>},
    {"--disc", "<path>", "put a disc image in the drive: .iso, .bin or .cue",
     text<&Options::disc_path>},
    {"--host", "<folder>", "serve the host: device from a folder", text<&Options::host_path>},
    {"--config", "<path>", "keep the console's settings in a file", text<&Options::config_path>},
    {"--memcard", "<path>", "keep a memory card in slot 1 in a file",
     text<&Options::memory_card_path>},
    {"--memcard2", "<path>", "keep a memory card in slot 2 in a file; it isn't in a saved state",
     text<&Options::second_memory_card_path>},
    {"--window", "", "show the display in a window", flag<&Options::window>},

    {"--reference", "",
     "run the reference: one domain, interpreted, with every timing measured on a PS2, exact "
     "floats and the software GS (docs/layers.md); slow. Without it, the playable emulator runs: "
     "four domains on threads, the JITs, the GPU",
     flag<&Options::reference>},
    {"--realtime", "",
     "run the realtime machine: the playable emulator with the licences docs/realtime-mode.md "
     "lists, looser for speed",
     flag<&Options::realtime>},
    {"--licences", "<lookahead,path1,unpack,steps,span,polls,idle,outer,flags,overlap|all|none>",
     "with --realtime, take only the licences named, to measure each (docs/realtime-mode.md)",
     licences},
    {"--quanta", "vif1=N,vu1=N,path1=N,gif=N,dmac=N,catch-up=word|event",
     "realtime's steps an event, to measure them (docs/granularity.md)", quanta},
    {"--one-thread", "",
     "run the playable emulator's domains all on one thread, which gives the same results, more "
     "slowly",
     flag<&Options::threaded, false>},
    {"--interpreter", "",
     "interpret EE and VU code instead of compiling it, charging a cycle an instruction",
     flag<&Options::jit, false>},
    {"--unit-costs", "",
     "charge the JIT's code a cycle an EE instruction, as the interpreter does, so that the "
     "results match it",
     flag<&Options::unit_costs>},
    {"--exact-floats", "", "round VU floats exactly as the PS2 does, more slowly",
     flag<&Options::exact_floats>},
    {"--software-gs", "", "draw on the CPU instead of the GPU", flag<&Options::gpu_gs, false>},
    {"--lookahead", "<cycles>",
     "how far domains may run apart, which only software sensitive to their timing should notice",
     positive<&Options::lookahead>},
    {"--cut-steps", "<seed>",
     "cut the domains' steps short at random points from <seed>, which must change nothing but "
     "the speed",
     positive<&Options::cut_steps>},

    {"--press", "<button>@<cycle>", "press a controller button, for about a second", press, true},
    {"--stick", "<left|right>:<x>,<y>@<cycle>+<cycles>",
     "hold a stick, each axis from 0 to 255, with 128 at rest", stick, true},
    {"--step", "<step>",
     "a step of input, waiting for something the game does: see src/app/input_script.h", step,
     true},
    {"--watch-picture", "", "print when the picture settles, moves and changes",
     flag<&Options::watch_picture>},
    {"--watch-disc", "",
     "print each run of sectors read from the disc, as the file and the sector of it the run "
     "starts at, or \"(no file)\" and the disc's sector",
     flag<&Options::watch_disc>},

    {"--stats", "", "report the speed, and where host time went", flag<&Options::stats>},
    {"--progress", "", "print the machine's state every billion cycles", flag<&Options::progress>},
    {"--trace-io", "", "log every device access", flag<&Options::trace_io>},
    {"--trace", "", "also log every instruction", flag<&Options::trace>},
    {"--console-takes-writes", "",
     "have the IOP's console take all of each write, as ps2link's does on a PS2, where the "
     "BIOS's own reports none taken and its file service then drops most of a line: for "
     "programs written to print through ps2link",
     flag<&Options::console_takes_writes>},
    {"--iop-console-port", "",
     "print each byte the IOP writes to 0x1F802023 as its console's: no hardware of a PS2's, "
     "but what a BIOS that isn't Sony's (Project Tabula's) prints through here",
     flag<&Options::iop_console_port>},
    {"--watch-sif", "",
     "log every transfer between the processors by SIF's DMA, as the IOP sends and takes it",
     flag<&Options::watch_sif>},
    {"--target", "<port>",
     "with --bios, be a target for ps2mcp: boot to where a program can start, then answer its "
     "protocol on this port of this computer, 19779 by its custom, for as long as it's asked "
     "(docs/ps2mcp-target.md)",
     positive<&Options::target_port>},
    {"--stop-on", "<text>",
     "stop once a line of the EE's or IOP's console holds <text>, the cycles a timeout",
     text<&Options::stop_on>},
    {"--milestone-frame", "<text> <cycles> <path>",
     "write the frame shown <cycles> after the first line of the EE's or IOP's console, the "
     "first read of a file on the disc or the first --step, as \"step <n>: ...\", holding "
     "<text>, as a PPM",
     milestone_frame},
    {"--usage", "<path>",
     "write which hardware features the program used, for scripts/usage; with --elf, from when "
     "the program starts",
     text<&Options::usage_path>},

    {"--dump-frame", "<path>", "write the final frame as a PPM", text<&Options::dump_path>},
    {"--dump-ram", "<path>",
     "write EE RAM to <path>.ee and IOP RAM to <path>.iop, with the IOP's and the GS's display "
     "registers, for looking into a stop",
     text<&Options::ram_dump_path>},
    {"--dump-audio", "<path>", "write everything played as a WAV file",
     text<&Options::audio_dump_path>},
    {"--screenshots", "<name>@<cycles>", "save a picture every so many cycles",
     text_at_number<&Options::screenshot_subject, &Options::screenshot_interval>},
    {"--frames", "<folder>@<cycles>",
     "write a PPM every so many cycles, named by its cycle, to compare two runs' pictures",
     text_at_number<&Options::frames_folder, &Options::frames_interval>},
    {"--record-gs", "<path>@<frames>",
     "record GS register writes as probe commands, up to so many FINISH writes",
     text_at_number<&Options::record_gs_path, &Options::record_gs_frames>},
    {"--save-state", "<path>@<cycle>", "save the machine on reaching a cycle",
     text_at_number<&Options::save_state_path, &Options::save_state_cycle, true>},
    {"--load-state", "<path>",
     "with --bios, start from a saved machine, given the same --disc; [cycles] is still a total",
     text<&Options::load_state_path>},
};

// How many values an option takes: one for each word its usage shows.
std::size_t values_of(const Option& option) {
    if (option.values.empty()) {
        return 0;
    }
    return static_cast<std::size_t>(std::ranges::count(option.values, ' ')) + 1;
}

int mistake(std::string_view what) {
    std::println(stderr, "ps2emu: {}", what);
    std::println(stderr, "ps2emu --help lists the options");
    return 2;
}

} // namespace

void print_usage() {
    constexpr std::size_t width = 80;
    constexpr std::string_view indent = "        ";

    std::println(stderr, "usage: ps2emu [options] <program.elf> [cycles]");
    std::println(stderr, "       ps2emu [options] --bios <bios.bin> [cycles]");
    std::println(stderr, "The EE runs 294,912,000 cycles a second; without [cycles], {}.",
                 Options::default_cycles);
    std::println(stderr, "options:");
    for (const Option& option : table) {
        std::println(stderr, "  {}{}{}", option.name, option.values.empty() ? "" : " ",
                     option.values);
        // The help, broken between words.
        std::string line{indent};
        std::string_view rest = option.help;
        while (!rest.empty()) {
            const std::size_t space = rest.find(' ');
            const std::string_view word = rest.substr(0, space);
            rest = space == std::string_view::npos ? std::string_view{} : rest.substr(space + 1);
            if (line.size() > indent.size() && line.size() + 1 + word.size() > width) {
                std::println(stderr, "{}", line);
                line = indent;
            }
            if (line.size() > indent.size()) {
                line += ' ';
            }
            line += word;
        }
        std::println(stderr, "{}", line);
    }
}

std::expected<Options, int> parse_options(std::span<const std::string_view> args) {
    Options options;
    std::vector<std::string_view> given; // The options seen, to refuse one given twice
    std::vector<std::string_view> rest;  // What isn't an option: the program and the cycles

    for (std::size_t at = 0; at < args.size(); ++at) {
        const std::string_view arg = args[at];
        if (arg == "--help") {
            print_usage();
            return std::unexpected{0};
        }
        if (!arg.starts_with("--")) {
            rest.push_back(arg);
            continue;
        }
        const auto option = std::ranges::find(table, arg, &Option::name);
        if (option == std::end(table)) {
            return std::unexpected{mistake(std::format("there's no option {}", arg))};
        }
        if (!option->repeats && std::ranges::contains(given, arg)) {
            return std::unexpected{mistake(std::format("{} is given twice", arg))};
        }
        given.push_back(arg);

        const std::size_t count = values_of(*option);
        if (args.size() - at - 1 < count || !option->take(options, args.subspan(at + 1, count))) {
            return std::unexpected{mistake(std::format("{} takes {}", arg, option->values))};
        }
        at += count;
    }

    // The reference is one machine, whatever else is asked for.
    if (options.reference) {
        options.threaded = false;
        options.jit = false;
        options.gpu_gs = false;
    }

    const bool boot_bios = !options.bios_path.empty();
    if (rest.size() > (boot_bios ? 1u : 2u) || (!boot_bios && rest.empty())) {
        if (args.empty()) {
            print_usage();
            return std::unexpected{2};
        }
        return std::unexpected{
            mistake("it takes a program or --bios <bios.bin>, and then at most the cycles to run")};
    }
    if (!boot_bios) {
        options.program_path = rest.front();
        rest.erase(rest.begin());
    }
    if (!rest.empty() && !number(rest.front(), options.cycles)) {
        return std::unexpected{mistake(std::format("{} isn't a number of cycles", rest.front()))};
    }

    const auto refuse = [](std::string_view why) {
        std::println(stderr, "{}", why);
        return std::unexpected{1};
    };
    if (options.reference &&
        (options.lookahead != 0 || options.unit_costs || options.cut_steps != 0)) {
        return refuse("--reference runs one domain, interpreted, with the measured timing, so it "
                      "takes no --lookahead, --unit-costs or --cut-steps");
    }
    if (options.quanta && !options.realtime) {
        return refuse("--quanta sets the realtime machine's steps, so it needs --realtime");
    }
    if (options.licences && !options.realtime) {
        return refuse("--licences chooses the realtime machine's licences, so it needs --realtime");
    }
    if (options.reference && options.realtime) {
        return refuse("--reference and --realtime are different machines; choose one");
    }
    if (options.target_port != 0 && (!boot_bios || options.target_port > 65535)) {
        return refuse("--target takes a port up to 65535, and needs --bios");
    }
    if (options.unit_costs && !options.jit) {
        return refuse("--unit-costs is the JIT's, so it can't go with --interpreter");
    }
    return options;
}
