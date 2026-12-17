#pragma once

#include "app/input_script.h"
#include "common/types.h"
#include "iop/pad.h"
#include "machine/ps2.h"

#include <expected>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

// A button pressed at a cycle, for about a second, from --press.
struct ScriptedPress {
    Pad::Button button;
    u64 cycle;
};

// A stick held at a position from a cycle, for so many, from --stick.
struct ScriptedStick {
    Pad::Stick stick;
    u8 x;
    u8 y;
    u64 cycle;
    u64 duration;
};

// What the command line asked for. Its texts are views of the arguments it was read from, which
// must outlive it.
struct Options {
    static constexpr u64 default_cycles = 1'000'000;

    std::string_view bios_path;    // With --bios: the machine boots it
    std::string_view program_path; // Without: an ELF, started on a bare machine
    u64 cycles = default_cycles;   // How many EE cycles to run, in all

    bool window = false;
    bool progress = false;
    bool trace = false;
    bool trace_io = false;
    bool reference = false;  // One domain, the interpreters and every measured timing
    bool realtime = false;   // The realtime machine: the playable one with its licences
    bool threaded = true;    // The playable emulator's: off with --one-thread
    bool jit = true;         // The playable emulator's: off with --interpreter
    bool unit_costs = false; // The JIT charging one cycle an instruction, to check its work
    bool gpu_gs = true;      // Where there's a Vulkan device
    bool exact_floats = false;
    bool stats = false;
    u64 lookahead = 0;                 // In EE cycles, or none for the default
    u64 cut_steps = 0;                 // A seed for cutting the domains' steps at random, or none
    std::optional<Granularity> quanta; // Realtime's steps, from --quanta
    std::optional<RealtimeLicences> licences; // Realtime's licences, from --licences, or all
    std::vector<ScriptedPress> presses;
    std::vector<ScriptedStick> sticks;
    std::vector<ScriptStep> steps;
    bool watch_picture = false; // Print when the picture settles, moves and changes
    bool watch_disc = false;    // Print each run of sectors read from one of the disc's files
    std::string_view dump_path;
    std::string_view ram_dump_path;
    std::string_view usage_path;
    std::string_view audio_dump_path;
    std::string_view save_state_path;
    u64 save_state_cycle = 0;
    std::string_view load_state_path;
    std::string_view screenshot_subject;
    u64 screenshot_interval = 0;
    std::string_view frames_folder; // A PPM every frames_interval cycles, named by its cycle
    u64 frames_interval = 0;
    std::string_view record_gs_path;
    u64 record_gs_frames = 0;
    std::string_view config_path;
    std::string_view memory_card_path;
    std::string_view second_memory_card_path;
    std::string_view disc_path;
    std::string_view elf_path;
    std::string_view host_path;
    u64 target_port = 0;               // Answer ps2mcp's protocol on this port, or none
    std::string_view stop_on;          // Stop once a console line holds this
    bool console_takes_writes = false; // The IOP's console answers a write as taken whole
    bool iop_console_port = false;     // A byte written to 0x1F802023 on the IOP is printed
    bool watch_sif = false;            // Log what crosses between the processors by DMA
    // A picture taken a while after the first console line holding some text, so that runs
    // whose timing differs can be compared at the same point in what the guest did.
    std::string_view milestone;
    u64 milestone_after = 0;
    std::string_view milestone_path;
};

// Reads the command line, without the program's name. Options may come in any order, before or
// after the program and the cycles. On a mistake, or --help, it prints what's wrong or the usage
// and gives the status to exit with.
std::expected<Options, int> parse_options(std::span<const std::string_view> args);

// Every option with what it does, made from the same table the command line is read by.
void print_usage();
