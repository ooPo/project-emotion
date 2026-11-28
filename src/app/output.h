#pragma once

#include "common/types.h"
#include "ee/ee_state.h"
#include "gs/display.h"

#include <expected>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

struct Ps2;

// The files a run reads and writes, and what it prints of the machine at its end.

inline constexpr double ee_cycles_per_second = 294'912'000.0;

std::expected<std::vector<u8>, std::string> read_file(const std::filesystem::path& path);

// Writes a frame as a binary PPM, which needs no libraries to produce or read.
void write_ppm(const GsFrame& frame, std::string_view path);

// Writes a frame as an uncompressed PNG, which any image viewer can open.
void write_png(const GsFrame& frame, const std::filesystem::path& path);

// Writes interleaved stereo samples, at the SPU2's rate, as a WAV file.
void write_wav(std::span<const s16> samples, std::string_view path);

// A TV shows every picture at 4:3, however many lines it has. A field-sized frame needs each line
// doubled to look right, so this repeats lines by whole numbers only.
GsFrame as_shown_on_tv(const GsFrame& frame);

// Saves a frame in screenshots/, named by its subject and the guest time it was taken, in
// seconds, so that a run's pictures sort in order and never share a name.
void take_screenshot(const GsFrame& frame, std::string_view subject, Tick time);

// EE RAM and IOP RAM, as they stand at the end of a run, for disassembling where a program
// stopped, and the IOP's registers, which the end of a run doesn't otherwise print.
void write_ram(Ps2& ps2, std::string_view path);

// The EE's PC and every register that isn't zero.
void print_state(const EeState& state);
