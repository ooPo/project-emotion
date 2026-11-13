#pragma once

#include "common/state_archive.h"
#include "common/types.h"
#include "gs/gs_renderer.h"
#include "gs/vram.h"

#include <algorithm>
#include <array>
#include <bitset>
#include <vector>

// A finished picture. Pixels are 8-bit R, G, B and an unused byte, in memory order.
struct GsFrame {
    u32 width = 0;
    u32 height = 0;
    std::vector<u32> pixels;

    void serialize(StateArchive& archive) { archive(width, height, pixels); }
};

// A set of VRAM's 8 KB pages. A set, rather than a span from lowest to highest, keeps a frame
// buffer, a Z buffer and a texture far apart from covering everything between them.
struct VramPages {
    static constexpr u32 count = 512;

    // From `first` up to but not including `end`, wrapping around the end of VRAM as addresses do.
    static constexpr VramPages range(u32 first, u32 end) {
        VramPages result;
        if (end >= first + count) {
            result.pages.set();
            return result;
        }
        // Shifts move whole words, where setting each page in turn took most of the GS's time.
        const auto run = [](u32 from, u32 to) {
            std::bitset<count> ones;
            ones.set();
            return to <= from ? std::bitset<count>{} : (ones >> (count - (to - from))) << from;
        };
        const u32 length = end - first;
        first %= count;
        end = first + length;
        result.pages = end <= count ? run(first, end) : run(first, count) | run(0, end - count);
        return result;
    }

    bool empty() const { return pages.none(); }
    bool overlaps(const VramPages& other) const { return (pages & other.pages).any(); }
    void add(const VramPages& other) { pages |= other.pages; }

    std::bitset<count> pages;
};

// The pages an image could cover, given where it starts in 256-byte blocks, its width in 64-pixel
// units, and its height in lines. It errs on the side of too many.
VramPages image_pages(u32 first_block, u32 width_units, u32 lines, Psm psm);

inline constexpr VramPages all_of_vram = VramPages::range(0, VramPages::count);

// What a primitive's texture could read: every level up to MXL, each where TEX0 or MIPTBP1 or 2
// puts it. A region clamp or repeat can reach past the texture's size, so that could read
// anything.
VramPages texture_pages(const GsPrimitive& primitive);

// What a primitive's frame and Z buffer could cover, as far down as the scissor reaches.
VramPages primitive_frame_pages(const GsPrimitive& primitive);
VramPages primitive_z_pages(const GsPrimitive& primitive);

// What a primitive draws over, given its vertices: for a sprite, the pages under its rectangle in
// the frame and the Z buffer, and otherwise primitive_frame_pages() and primitive_z_pages().
VramPages drawn_frame_pages(const GsPrimitive& primitive);
VramPages drawn_z_pages(const GsPrimitive& primitive);

// Whether two primitives draw to the same frame and Z buffer.
bool same_targets(const GsPrimitive& a, const GsPrimitive& b);

// Whether a primitive's frame and Z buffer share pages at different addresses, so that one
// primitive's pixels could write over each other's in either.
bool targets_alias(const GsPrimitive& primitive);

// Copies `pages` of one VRAM into another.
void copy_pages(Vram& to, const Vram& from, const VramPages& pages);

// What a primitive's texture can read, given its vertices: for a sprite, the pages under the
// texels between its two vertices' coordinates, with two texels' margin for rounding and the
// filter's neighbours, wrapped or clamped as CLAMP says, region modes included. Anything it can't
// bound so, such as mipmapping, is texture_pages().
VramPages texture_reads(const GsPrimitive& primitive);

// Whether a primitive's texture could read pages it draws to. Such a primitive reads its texture
// as VRAM was before it began, which every renderer gives it from a copy of those pages.
bool samples_own_targets(const GsPrimitive& primitive);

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

// Every page the display could read, from both read circuits.
VramPages displayed_pages(const GsPrivilegedRegisters& registers);

// Draws what the beam shows on one line of a field into an existing frame. Software can redraw VRAM
// while it is being shown, so a picture only exists line by line. A frame of the wrong size is
// replaced by a whole new one.
void compose_line(const GsPrivilegedRegisters& registers, const Vram& vram, const GsBeam& beam,
                  GsFrame& frame);

// FNV-1a of a frame's size and pixels, for comparing frames across runs.
u64 hash_frame(const GsFrame& frame);
