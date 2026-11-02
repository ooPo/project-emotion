#pragma once

#include "common/state_archive.h"
#include "common/types.h"
#include "gs/vram.h"

#include <array>
#include <vector>

// A finished picture. Pixels are 8-bit R, G, B and an unused byte, in memory order.
struct GsFrame {
    u32 width = 0;
    u32 height = 0;
    std::vector<u32> pixels;

    void serialize(StateArchive& archive) { archive(width, height, pixels); }
};

// The privileged registers, indexed by their address / 0x10.
using GsPrivilegedRegisters = std::array<u64, 16>;

inline constexpr Tick ntsc_ticks_per_line = 9372 * ticks_per_bus_cycle; // About 15.734 kHz

// The shape of the video signal. Software racing the beam counts these lines, so a 1080i program
// waits for lines that a fixed NTSC timing would never reach.
struct GsVideoTiming {
    u32 lines_in_even_field = 262;
    u32 lines_in_odd_field = 263;
    u32 display_lines = 240;
    Tick ticks_per_line = ntsc_ticks_per_line;
    bool two_fields = true;
};

// Where the beam is, in lines since v-sync.
struct GsBeam {
    u32 line = 0;
    u32 lines_in_field = 0;
    bool two_fields = true;
    bool odd_field = false;
};

// The timing that the sync registers ask for, or NTSC until they have been programmed.
GsVideoTiming video_timing(const GsPrivilegedRegisters& registers);

// Builds what the PCRTC would send to the screen, from its two read circuits and merge circuit.
// Each circuit's image is scaled back down by its magnification, so a frame is in framebuffer
// pixels rather than video clocks. Interlaced field reading isn't modelled.
GsFrame compose_frame(const GsPrivilegedRegisters& registers, const Vram& vram);

// Draws what the beam shows on one line of a field into an existing frame. Software can redraw VRAM
// while it is being shown, so a picture only exists line by line. A frame of the wrong size is
// replaced by a whole new one.
void compose_line(const GsPrivilegedRegisters& registers, const Vram& vram, const GsBeam& beam,
                  GsFrame& frame);

// FNV-1a of a frame's size and pixels, for comparing frames across runs.
u64 hash_frame(const GsFrame& frame);
