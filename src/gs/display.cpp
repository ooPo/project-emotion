#include "gs/display.h"

#include <cstring>

#include "common/bits.h"
#include "gs/coverage.h"
#include "gs/texture.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <optional>
#include <utility>
#include <vector>

namespace {

constexpr u32 reg_pmode = 0x0;
constexpr u32 reg_smode1 = 0x1;
constexpr u32 reg_smode2 = 0x2;
constexpr u32 reg_syncv = 0x6;
constexpr u32 reg_dispfb1 = 0x7;
constexpr u32 reg_display1 = 0x8;
constexpr u32 reg_dispfb2 = 0x9;
constexpr u32 reg_display2 = 0xA;
constexpr u32 reg_bgcolor = 0xE;

constexpr u32 blocks_per_frame_unit = 32;

struct Circuit {
    Psm psm;
    u32 base;
    u32 width_units;
    u32 buffer_x;
    u32 buffer_y;
    u32 screen_x;
    u32 screen_y;
    u32 width;
    u32 height;
    u32 vertical_scale;
};

Circuit read_circuit(u64 dispfb, u64 display) {
    const u32 horizontal_scale = static_cast<u32>(bits(display, 26, 23)) + 1;
    const u32 vertical_scale = static_cast<u32>(bits(display, 28, 27)) + 1;

    return {
        .psm = static_cast<Psm>(bits(dispfb, 19, 15)),
        .base = static_cast<u32>(bits(dispfb, 8, 0)) * blocks_per_frame_unit,
        .width_units = static_cast<u32>(bits(dispfb, 14, 9)),
        .buffer_x = static_cast<u32>(bits(dispfb, 42, 32)),
        .buffer_y = static_cast<u32>(bits(dispfb, 53, 43)),
        .screen_x = static_cast<u32>(bits(display, 11, 0)) / horizontal_scale,
        .screen_y = static_cast<u32>(bits(display, 22, 12)) / vertical_scale,
        .width = (static_cast<u32>(bits(display, 43, 32)) + 1) / horizontal_scale,
        .height = (static_cast<u32>(bits(display, 54, 44)) + 1) / vertical_scale,
        .vertical_scale = vertical_scale,
    };
}

struct Rgba {
    u32 r;
    u32 g;
    u32 b;
    u32 a;
};

// A circuit's picture in local memory.
VramView circuit_view(const Circuit& circuit, const Vram& vram) {
    return vram.view(circuit.psm, circuit.base, circuit.width_units);
}

Rgba read_pixel(const Circuit& circuit, const VramView& view, u32 x, u32 y) {
    const u32 raw = view.read(circuit.buffer_x + x, circuit.buffer_y + y);

    switch (circuit.psm) {
    case Psm::Ct16:
    case Psm::Ct16s:
        return {(raw & 0x1F) << 3, ((raw >> 5) & 0x1F) << 3, ((raw >> 10) & 0x1F) << 3,
                (raw >> 15) * 0x80};
    case Psm::Ct24: return {raw & 0xFF, (raw >> 8) & 0xFF, (raw >> 16) & 0xFF, 0x80};
    default: return {raw & 0xFF, (raw >> 8) & 0xFF, (raw >> 16) & 0xFF, raw >> 24};
    }
}

// n / 255 for n up to 255 * 255, without dividing.
constexpr u32 divide_by_255(u32 n) {
    return (n + 1 + (n >> 8)) >> 8;
}

u32 mix(u32 front, u32 back, u32 alpha) {
    return divide_by_255(front * alpha + back * (255 - alpha));
}

// `count` of a circuit's pixels from (x, y) in its picture, choosing the format once.
template <Psm psm>
void read_run(const Circuit& circuit, const VramView& view, u32 x, u32 y, u32 count, Rgba* out) {
    thread_local std::vector<u32> raws;
    raws.resize(count);
    view.read_row(circuit.buffer_x + x, circuit.buffer_y + y, count, raws.data());
    for (u32 i = 0; i < count; ++i) {
        const u32 raw = raws[i];
        if constexpr (psm == Psm::Ct16 || psm == Psm::Ct16s) {
            out[i] = {(raw & 0x1F) << 3, ((raw >> 5) & 0x1F) << 3, ((raw >> 10) & 0x1F) << 3,
                      (raw >> 15) * 0x80};
        } else if constexpr (psm == Psm::Ct24) {
            out[i] = {raw & 0xFF, (raw >> 8) & 0xFF, (raw >> 16) & 0xFF, 0x80};
        } else {
            out[i] = {raw & 0xFF, (raw >> 8) & 0xFF, (raw >> 16) & 0xFF, raw >> 24};
        }
    }
}

void read_run(const Circuit& circuit, const VramView& view, u32 x, u32 y, u32 count, Rgba* out) {
    switch (circuit.psm) {
    case Psm::Ct32: read_run<Psm::Ct32>(circuit, view, x, y, count, out); break;
    case Psm::Ct24: read_run<Psm::Ct24>(circuit, view, x, y, count, out); break;
    case Psm::Ct16: read_run<Psm::Ct16>(circuit, view, x, y, count, out); break;
    case Psm::Ct16s: read_run<Psm::Ct16s>(circuit, view, x, y, count, out); break;
    default:
        for (u32 i = 0; i < count; ++i) {
            out[i] = read_pixel(circuit, view, x + i, y);
        }
        break;
    }
}

// The frame columns, from `left`, that a circuit covers on screen row `screen_y`, as [first, end).
std::pair<u32, u32> covered(const Circuit& circuit, u32 left, u32 width, u32 screen_y) {
    if (screen_y < circuit.screen_y || screen_y >= circuit.screen_y + circuit.height) {
        return {0, 0};
    }
    const u32 first = std::clamp(circuit.screen_x, left, left + width) - left;
    const u32 end = std::clamp(circuit.screen_x + circuit.width, left, left + width) - left;
    return {first, std::max(first, end)};
}

} // namespace

GsVideoTiming video_timing(const GsPrivilegedRegisters& registers) {
    constexpr u32 ntsc_lines = 525;
    constexpr u32 pal_lines = 625;
    constexpr Tick ntsc_ticks_per_frame = 525 * ntsc_ticks_per_line;
    constexpr Tick pal_ticks_per_frame = pal_lines * 9437 * ticks_per_bus_cycle;
    constexpr u64 standard_definition_divider = 4;

    const u64 smode1 = registers[reg_smode1];
    const u64 syncv = registers[reg_syncv];

    const u32 front_porch = static_cast<u32>(bits(syncv, 9, 0) + bits(syncv, 19, 10));
    const u32 back_porch = static_cast<u32>(bits(syncv, 31, 20) + bits(syncv, 41, 32));
    const u32 active = static_cast<u32>(bits(syncv, 52, 42));
    const u32 sync = static_cast<u32>(bits(syncv, 63, 53));
    const u32 lines = front_porch + back_porch + active + sync;

    if (lines == 0) {
        return {};
    }

    // SYNCV describes a whole frame. Standard definition's line clock is slow enough that it always
    // splits a frame across two fields, which keeps 240p apart from 480p.
    const bool two_fields =
        bit(registers[reg_smode2], 0) || bits(smode1, 24, 21) >= standard_definition_divider;
    const Tick ticks_per_frame = lines == pal_lines ? pal_ticks_per_frame : ntsc_ticks_per_frame;

    if (two_fields) {
        // A line takes what it takes: a display that isn't interlaced has 526 lines to two
        // fields where an interlaced one has 525, and a console's two fields took that one
        // line longer (docs/hardware/gs-hardware.md). PAL's go from 625 to 628, as the BIOS
        // sets them.
        const bool ntsc = lines == ntsc_lines || lines == ntsc_lines + 1;
        const bool pal = lines >= pal_lines && lines <= pal_lines + 3;
        const Tick ticks_per_line = ntsc  ? ntsc_ticks_per_line
                                    : pal ? pal_ticks_per_frame / pal_lines
                                          : ticks_per_frame / lines;
        return {.lines_in_even_field = lines / 2,
                .lines_in_odd_field = lines - lines / 2,
                .display_lines = active / 2,
                .ticks_per_line = ticks_per_line};
    }
    return {.lines_in_even_field = lines,
            .lines_in_odd_field = lines,
            .display_lines = active,
            .ticks_per_line = ticks_per_frame / 2 / lines,
            .two_fields = false};
}

namespace {

// What the two read circuits put on screen, in one place so that a line can be drawn at a time.
struct Picture {
    std::optional<Circuit> circuit1;
    std::optional<Circuit> circuit2;
    u32 left = std::numeric_limits<u32>::max();
    u32 top = std::numeric_limits<u32>::max();
    u32 right = 0;
    u32 bottom = 0;
    u32 lines_per_row = 1;
    u32 vertical_scale = 1;
    bool fixed_alpha = false;
    bool over_background = false;
    u32 alpha_value = 0;
    Rgba back_color{};

    u32 width() const { return right - left; }
    u32 height() const { return bottom - top; }
    bool visible() const { return circuit1 || circuit2; }
};

Picture read_picture(const GsPrivilegedRegisters& registers) {
    const u64 pmode = registers[reg_pmode];
    const u64 background = registers[reg_bgcolor];
    const u64 smode2 = registers[reg_smode2];

    Picture picture;

    // In interlaced FRAME mode, both fields read every line, so each buffer line fills two lines of
    // the woven picture.
    picture.lines_per_row = bit(smode2, 0) && bit(smode2, 1) ? 2 : 1;

    // Games can enable a circuit that they never set up. Its DISPLAY is a single pixel at the
    // origin, which would otherwise stretch the picture out to the corner of the signal.
    const auto usable = [](u64 display) { return bits(display, 54, 32) != 0; };

    if (bit(pmode, 0) && usable(registers[reg_display1])) {
        picture.circuit1 = read_circuit(registers[reg_dispfb1], registers[reg_display1]);
    }
    if (bit(pmode, 1) && usable(registers[reg_display2])) {
        picture.circuit2 = read_circuit(registers[reg_dispfb2], registers[reg_display2]);
    }

    for (const auto& circuit : {picture.circuit1, picture.circuit2}) {
        if (circuit) {
            picture.vertical_scale = circuit->vertical_scale;
            picture.left = std::min(picture.left, circuit->screen_x);
            picture.top = std::min(picture.top, circuit->screen_y);
            picture.right = std::max(picture.right, circuit->screen_x + circuit->width);
            picture.bottom = std::max(picture.bottom, circuit->screen_y + circuit->height);
        }
    }

    picture.fixed_alpha = bit(pmode, 5);
    picture.over_background = bit(pmode, 7);
    picture.alpha_value = static_cast<u32>(bits(pmode, 15, 8));
    picture.back_color = {static_cast<u32>(bits(background, 7, 0)),
                          static_cast<u32>(bits(background, 15, 8)),
                          static_cast<u32>(bits(background, 23, 16)), 0};

    return picture;
}

// A row at a time: each circuit's run of pixels, then the mix across the row.
void compose_row(const Picture& picture, const Vram& vram, u32 y, GsFrame& frame) {
    const auto& circuit1 = picture.circuit1;
    const auto& circuit2 = picture.circuit2;
    const u32 width = frame.width;
    const u32 screen_y = y + picture.top;

    thread_local std::vector<Rgba> under;
    thread_local std::vector<Rgba> over;
    under.assign(width, picture.back_color);
    over.resize(width);

    if (circuit2 && !picture.over_background) {
        const auto [first, end] = covered(*circuit2, picture.left, width, screen_y);
        if (first < end) {
            read_run(*circuit2, circuit_view(*circuit2, vram),
                     first + picture.left - circuit2->screen_x,
                     (screen_y - circuit2->screen_y) / picture.lines_per_row, end - first,
                     under.data() + first);
        }
    }

    u32* out = frame.pixels.data() + std::size_t{y} * width;
    const auto pack = [](const Rgba& c) { return c.r | (c.g << 8) | (c.b << 16) | 0xFF000000; };

    const auto [first, end] =
        circuit1 ? covered(*circuit1, picture.left, width, screen_y) : std::pair<u32, u32>{0, 0};
    if (first < end) {
        read_run(*circuit1, circuit_view(*circuit1, vram),
                 first + picture.left - circuit1->screen_x,
                 (screen_y - circuit1->screen_y) / picture.lines_per_row, end - first,
                 over.data() + first);
    }
    for (u32 x = 0; x < width; ++x) {
        if (x < first || x >= end) {
            out[x] = pack(under[x]);
            continue;
        }
        // Frame alpha treats 0x80 as 1.0, which is an assumption from the rest of the GS.
        const Rgba& front = over[x];
        const u32 alpha = picture.fixed_alpha ? picture.alpha_value : std::min(front.a * 2, 255u);
        if (alpha == 255) {
            out[x] = pack(front);
        } else if (alpha == 0) {
            out[x] = pack(under[x]);
        } else {
            const Rgba& back = under[x];
            out[x] = pack({mix(front.r, back.r, alpha), mix(front.g, back.g, alpha),
                           mix(front.b, back.b, alpha), 0});
        }
    }
}

} // namespace

GsFrame compose_frame(const GsPrivilegedRegisters& registers, const Vram& vram) {
    const Picture picture = read_picture(registers);

    if (!picture.visible()) {
        return {};
    }

    GsFrame frame{.width = picture.width(), .height = picture.height(), .pixels = {}};
    frame.pixels.resize(std::size_t{frame.width} * frame.height);

    for (u32 y = 0; y < frame.height; ++y) {
        compose_row(picture, vram, y, frame);
    }
    return frame;
}

void compose_line(const GsPrivilegedRegisters& registers, const Vram& vram, const GsBeam& beam,
                  GsFrame& frame) {
    const Picture picture = read_picture(registers);

    if (!picture.visible()) {
        frame = {};
        return;
    }

    if (frame.width != picture.width() || frame.height != picture.height()) {
        frame = compose_frame(registers, vram);
        return;
    }

    // Interlaced FIELD mode reads only every other line, so each field leaves the other's alone.
    const u64 smode2 = registers[reg_smode2];
    const bool alternate_rows = bit(smode2, 0) && !bit(smode2, 1);

    // The picture starts where DISPLAY's offset puts it, counted in lines since v-sync. Racing code
    // is tuned against this. A picture too low to fit still has to be shown whole.
    const u32 lines_per_row_shown = picture.vertical_scale;
    const u32 rows_per_line = beam.two_fields ? 2 : 1;
    const u32 height_in_lines =
        (frame.height * lines_per_row_shown + rows_per_line - 1) / rows_per_line;
    const u32 latest_start = beam.lines_in_field - std::min(beam.lines_in_field, height_in_lines);
    const u32 start = std::min(picture.top * lines_per_row_shown / rows_per_line, latest_start);

    if (beam.line < start) {
        return;
    }

    const u32 line = beam.line - start;
    const u32 first = line * rows_per_line / lines_per_row_shown;
    const u32 last = std::min((line + 1) * rows_per_line / lines_per_row_shown, frame.height);

    for (u32 y = first; y < last; ++y) {
        if (!alternate_rows || (y % 2 != 0) == beam.odd_field) {
            compose_row(picture, vram, y, frame);
        }
    }
}

u64 hash_frame(const GsFrame& frame) {
    constexpr u64 fnv_offset = 14695981039346656037ULL;
    constexpr u64 fnv_prime = 1099511628211ULL;

    u64 hash = fnv_offset;
    const auto add = [&](u32 value) { hash = (hash ^ value) * fnv_prime; };

    add(frame.width);
    add(frame.height);
    for (const u32 pixel : frame.pixels) {
        add(pixel);
    }
    return hash;
}

VramPages image_pages(u32 first_block, u32 width_units, u32 lines, Psm psm) {
    constexpr u32 blocks_per_page = 32;

    // Pages are 64x32 pixels in 32-bit formats, 64x64 in 16-bit ones, 128x64 for 8-bit indices
    // and 128x128 for 4-bit ones. Formats that keep indices in the top of a 32-bit pixel use its
    // pages.
    u32 page_width = 64;
    u32 page_height = 32;
    switch (psm) {
    case Psm::Ct16:
    case Psm::Ct16s:
    case Psm::Z16:
    case Psm::Z16s: page_height = 64; break;
    case Psm::T8:
        page_width = 128;
        page_height = 64;
        break;
    case Psm::T4:
    case Psm::Odd3f:
        page_width = 128;
        page_height = 128;
        break;
    default: break;
    }

    const u32 width = std::max(width_units, 1u) * 64;
    const u32 columns = (width + page_width - 1) / page_width;
    const u32 rows = (std::max(lines, 1u) + page_height - 1) / page_height;
    const u32 first = first_block / blocks_per_page;
    const u32 straddles = first_block % blocks_per_page != 0 ? 1 : 0;

    return VramPages::range(first, first + columns * rows + straddles);
}

VramPages displayed_pages(const GsPrivilegedRegisters& registers) {
    const u64 pmode = registers[reg_pmode];
    const u64 smode2 = registers[reg_smode2];
    VramPages pages;

    // The rows the composer reads: DISPLAY's height counts lines shown, which MAGV repeats and,
    // in interlaced FRAME mode, both fields share. Counting the lines instead takes in the buffer
    // below, often the one being drawn, as Tekken Tag Tournament's is.
    const u32 lines_per_row = bit(smode2, 0) && bit(smode2, 1) ? 2 : 1;
    const auto add = [&](u64 dispfb, u64 display) {
        const u32 buffer_y = static_cast<u32>(bits(dispfb, 53, 43));
        const u32 vertical_scale = static_cast<u32>(bits(display, 28, 27)) + 1;
        const u32 shown = static_cast<u32>(bits(display, 54, 44)) + 1;
        const u32 per_row = vertical_scale * lines_per_row;
        const u32 lines = buffer_y + (shown + per_row - 1) / per_row;

        pages.add(image_pages(static_cast<u32>(bits(dispfb, 8, 0)) * 32,
                              static_cast<u32>(bits(dispfb, 14, 9)), lines,
                              static_cast<Psm>(bits(dispfb, 19, 15))));
    };

    if (bit(pmode, 0)) {
        add(registers[reg_dispfb1], registers[reg_display1]);
    }
    if (bit(pmode, 1)) {
        add(registers[reg_dispfb2], registers[reg_display2]);
    }
    return pages;
}

VramPages texture_pages(const GsPrimitive& primitive) {
    const u64 clamp = primitive.clamp;
    const u64 width = u64{1} << std::min<u64>(bits(primitive.tex0, 29, 26), 10);
    const u64 height = u64{1} << std::min<u64>(bits(primitive.tex0, 33, 30), 10);
    // The furthest a region mode reaches, as REGION_CLAMP's maximum or REGION_REPEAT's
    // (coordinate & MIN) | MAX can.
    const auto reach = [&](u64 mode, u64 minimum, u64 maximum) {
        return mode == 2 ? maximum + 1 : mode == 3 ? (minimum | maximum) + 1 : 0;
    };
    if (reach(bits(clamp, 1, 0), bits(clamp, 13, 4), bits(clamp, 23, 14)) > width ||
        reach(bits(clamp, 3, 2), bits(clamp, 33, 24), bits(clamp, 43, 34)) > height) {
        return all_of_vram;
    }
    // Each level the texture can use, from TEX0 and MIPTBP1 and 2, at its own size.
    const GsTextureLevels levels = texture_levels(primitive);
    const auto psm = static_cast<Psm>(bits(primitive.tex0, 25, 20));
    VramPages pages;
    // Only the mipmapping filters, MMIN 2 to 5, read past level 0.
    const u32 last = bits(primitive.tex1, 8, 6) >= 2 ? levels.last : 0;
    for (u32 level = 0; level <= last; ++level) {
        const GsMipLevel& mip = levels.levels[level];
        pages.add(image_pages(mip.base, mip.buffer_width, static_cast<u32>(mip.height), psm));
    }
    return pages;
}

namespace {

// The texels a sprite reads on one axis, as [first, last] at level 0, from two coordinates in
// sixteenths of a texel, wrapped as the renderers wrap them: REPEAT, CLAMP, REGION_CLAMP between
// `minimum` and `maximum`, or REGION_REPEAT's (coordinate & minimum) | maximum, which can reach
// past the texture's size. Nothing if it can't be bounded.
std::optional<std::pair<s64, s64>> sprite_texels(double a, double b, u64 size, u64 mode,
                                                 s64 minimum, s64 maximum) {
    constexpr s64 margin = 2;
    if (!std::isfinite(a) || !std::isfinite(b) ||
        std::max(std::abs(a), std::abs(b)) > double{1 << 24}) {
        return std::nullopt;
    }
    const auto size_texels = static_cast<s64>(size);
    s64 first = static_cast<s64>(std::floor(std::min(a, b) / 16)) - margin;
    s64 last = static_cast<s64>(std::floor(std::max(a, b) / 16)) + margin;
    if (mode == 2) { // REGION_CLAMP
        if (minimum > maximum) {
            return std::nullopt;
        }
        return std::pair{std::clamp(first, minimum, maximum), std::clamp(last, minimum, maximum)};
    }
    if (mode == 3) { // REGION_REPEAT, each coordinate as the renderers wrap it
        constexpr s64 longest = 4096;
        if (last - first >= longest) {
            return std::pair{maximum, minimum | maximum};
        }
        s64 lowest = std::numeric_limits<s64>::max();
        s64 highest = std::numeric_limits<s64>::min();
        for (s64 coordinate = first; coordinate <= last; ++coordinate) {
            const s64 wrapped = (static_cast<s32>(coordinate) & static_cast<s32>(minimum)) |
                                static_cast<s32>(maximum);
            lowest = std::min(lowest, wrapped);
            highest = std::max(highest, wrapped);
        }
        return std::pair{lowest, highest};
    }
    if (mode == 1) { // CLAMP
        first = std::clamp<s64>(first, 0, size_texels - 1);
        last = std::clamp<s64>(last, 0, size_texels - 1);
        return std::pair{first, last};
    }
    // REPEAT: a span that wraps reads both ends, so it reads the whole axis.
    if (last - first + 1 >= size_texels) {
        return std::pair{s64{0}, size_texels - 1};
    }
    const s64 wrapped_first = ((first % size_texels) + size_texels) % size_texels;
    const s64 wrapped_last = ((last % size_texels) + size_texels) % size_texels;
    if (wrapped_first > wrapped_last) {
        return std::pair{s64{0}, size_texels - 1};
    }
    return std::pair{wrapped_first, wrapped_last};
}

// The pages under a rectangle of an image, given where it starts in 256-byte blocks, its width in
// 64-pixel units and its format: pages run left to right, the image's width to a row, as
// image_pages() has them, and one more for an image that doesn't start on a page.
VramPages rectangle_pages(u32 first_block, u32 width_units, Psm psm, s64 left, s64 right, s64 top,
                          s64 bottom) {
    if (left > right || top > bottom || left < 0 || top < 0) {
        return image_pages(first_block, width_units, static_cast<u32>(std::max<s64>(bottom, 0)) + 1,
                           psm);
    }
    u32 page_width = 64;
    u32 page_height = 32;
    switch (psm) {
    case Psm::Ct16:
    case Psm::Ct16s:
    case Psm::Z16:
    case Psm::Z16s: page_height = 64; break;
    case Psm::T8:
        page_width = 128;
        page_height = 64;
        break;
    case Psm::T4:
    case Psm::Odd3f:
        page_width = 128;
        page_height = 128;
        break;
    default: break;
    }
    constexpr u32 blocks_per_page = 32;
    // As Vram counts them: half the width's units for the 128-pixel-wide pages, rounded down.
    const u32 pages_per_row = std::max(1u, page_width == 128 ? width_units / 2 : width_units);
    const u32 first_page = first_block / blocks_per_page;
    const u32 straddles = first_block % blocks_per_page != 0 ? 1 : 0;

    VramPages pages;
    for (auto row = static_cast<u32>(top / page_height);
         row <= static_cast<u32>(bottom / page_height); ++row) {
        const u32 start = first_page + row * pages_per_row;
        pages.add(VramPages::range(start + static_cast<u32>(left / page_width),
                                   start + static_cast<u32>(right / page_width) + 1 + straddles));
    }
    return pages;
}

} // namespace

VramPages texture_reads(const GsPrimitive& primitive) {
    if (!primitive.textured) {
        return {};
    }
    // Mipmapping reads other levels, which this doesn't follow.
    if (bits(primitive.tex1, 8, 6) >= 2) {
        return texture_pages(primitive);
    }
    const u32 width_log2 = static_cast<u32>(std::min<u64>(bits(primitive.tex0, 29, 26), 10));
    const u32 height_log2 = static_cast<u32>(std::min<u64>(bits(primitive.tex0, 33, 30), 10));
    const u64 clamp = primitive.clamp;
    if (primitive.type != GsPrimitiveType::Sprite) {
        // REGION_CLAMP on both axes holds every texel read, filtered or not, to its rectangle,
        // which is often far smaller than the texture's size; otherwise the whole texture.
        const s64 min_u = static_cast<s64>(bits(clamp, 13, 4));
        const s64 max_u = static_cast<s64>(bits(clamp, 23, 14));
        const s64 min_v = static_cast<s64>(bits(clamp, 33, 24));
        const s64 max_v = static_cast<s64>(bits(clamp, 43, 34));
        if (bits(clamp, 1, 0) != 2 || bits(clamp, 3, 2) != 2 || min_u > max_u || min_v > max_v ||
            max_u >= (s64{1} << width_log2) || max_v >= (s64{1} << height_log2)) {
            return texture_pages(primitive);
        }
        return rectangle_pages(static_cast<u32>(bits(primitive.tex0, 13, 0)),
                               static_cast<u32>(bits(primitive.tex0, 19, 14)),
                               static_cast<Psm>(bits(primitive.tex0, 25, 20)), min_u, max_u, min_v,
                               max_v);
    }
    const GsVertex& a = primitive.vertices[0];
    const GsVertex& b = primitive.vertices[1];

    // Coordinates in sixteenths of a texel, as the renderers step them across the sprite: U and V
    // as they are, or S and T over the second vertex's Q.
    double u0 = a.u, u1 = b.u, v0 = a.v, v1 = b.v;
    if (!primitive.use_uv) {
        const double q = std::bit_cast<float>(b.q);
        if (!(q > 0) || !std::isfinite(q)) {
            return texture_pages(primitive);
        }
        const double scale_u = 16.0 * static_cast<double>(1u << width_log2) / q;
        const double scale_v = 16.0 * static_cast<double>(1u << height_log2) / q;
        u0 = std::bit_cast<float>(a.s) * scale_u;
        u1 = std::bit_cast<float>(b.s) * scale_u;
        v0 = std::bit_cast<float>(a.t) * scale_v;
        v1 = std::bit_cast<float>(b.t) * scale_v;
    }
    const auto columns =
        sprite_texels(u0, u1, u64{1} << width_log2, bits(clamp, 1, 0),
                      static_cast<s64>(bits(clamp, 13, 4)), static_cast<s64>(bits(clamp, 23, 14)));
    const auto rows =
        sprite_texels(v0, v1, u64{1} << height_log2, bits(clamp, 3, 2),
                      static_cast<s64>(bits(clamp, 33, 24)), static_cast<s64>(bits(clamp, 43, 34)));
    if (!columns || !rows) {
        return texture_pages(primitive);
    }

    return rectangle_pages(static_cast<u32>(bits(primitive.tex0, 13, 0)),
                           static_cast<u32>(bits(primitive.tex0, 19, 14)),
                           static_cast<Psm>(bits(primitive.tex0, 25, 20)), columns->first,
                           columns->second, rows->first, rows->second);
}

VramPages drawn_frame_pages(const GsPrimitive& primitive) {
    if (primitive.type != GsPrimitiveType::Sprite) {
        return primitive_frame_pages(primitive);
    }
    const GsRectangle rectangle = sprite_rectangle(primitive);
    if (rectangle.columns.empty() || rectangle.rows.empty()) {
        return {};
    }
    return rectangle_pages(static_cast<u32>(bits(primitive.frame, 8, 0)) * 32,
                           static_cast<u32>(bits(primitive.frame, 21, 16)),
                           static_cast<Psm>(bits(primitive.frame, 29, 24)), rectangle.columns.first,
                           rectangle.columns.last, rectangle.rows.first, rectangle.rows.last);
}

VramPages drawn_z_pages(const GsPrimitive& primitive) {
    if (primitive.type != GsPrimitiveType::Sprite || bit(primitive.zbuf, 32)) {
        return primitive_z_pages(primitive);
    }
    const GsRectangle rectangle = sprite_rectangle(primitive);
    if (rectangle.columns.empty() || rectangle.rows.empty()) {
        return {};
    }
    return rectangle_pages(static_cast<u32>(bits(primitive.zbuf, 8, 0)) * 32,
                           static_cast<u32>(bits(primitive.frame, 21, 16)),
                           z_buffer_layout(primitive), rectangle.columns.first,
                           rectangle.columns.last, rectangle.rows.first, rectangle.rows.last);
}

VramPages primitive_frame_pages(const GsPrimitive& primitive) {
    const u32 lines = static_cast<u32>(bits(primitive.scissor, 58, 48)) + 1;
    return image_pages(static_cast<u32>(bits(primitive.frame, 8, 0)) * 32,
                       static_cast<u32>(bits(primitive.frame, 21, 16)), lines,
                       static_cast<Psm>(bits(primitive.frame, 29, 24)));
}

VramPages primitive_z_pages(const GsPrimitive& primitive) {
    if (bit(primitive.zbuf, 32)) {
        return {};
    }
    const u32 lines = static_cast<u32>(bits(primitive.scissor, 58, 48)) + 1;
    return image_pages(static_cast<u32>(bits(primitive.zbuf, 8, 0)) * 32,
                       static_cast<u32>(bits(primitive.frame, 21, 16)), lines,
                       z_buffer_layout(primitive));
}

// Bands keep to their own rows only while every primitive draws to the same place. A different
// target overlapping the pages drawn so far could put one band's row on another band's bytes.
bool same_targets(const GsPrimitive& a, const GsPrimitive& b) {
    return bits(a.frame, 31, 0) == bits(b.frame, 31, 0) &&
           bits(a.zbuf, 31, 0) == bits(b.zbuf, 31, 0);
}

bool targets_alias(const GsPrimitive& primitive) {
    return bits(primitive.frame, 8, 0) != bits(primitive.zbuf, 8, 0) &&
           primitive_frame_pages(primitive).overlaps(primitive_z_pages(primitive));
}

bool samples_own_targets(const GsPrimitive& primitive) {
    if (!primitive.textured) {
        return false;
    }
    // A texture of 8H, 4HL or 4HH reads only the top byte of each word, which drawing to CT24 or
    // Z24, or to CT32 with that byte masked, never writes: games keep such textures there.
    const auto texture_psm = static_cast<Psm>(bits(primitive.tex0, 25, 20));
    const bool top_byte_only =
        texture_psm == Psm::T8h || texture_psm == Psm::T4hl || texture_psm == Psm::T4hh;
    const auto frame_psm = static_cast<Psm>(bits(primitive.frame, 29, 24));
    const bool frame_keeps_top =
        frame_psm == Psm::Ct24 || (frame_psm == Psm::Ct32 && bits(primitive.frame, 63, 56) == 0xFF);
    const bool z_keeps_top = (bits(primitive.zbuf, 27, 24) | 0x30) == static_cast<u8>(Psm::Z24);

    VramPages targets;
    if (!(top_byte_only && frame_keeps_top)) {
        targets.add(drawn_frame_pages(primitive));
    }
    if (!(top_byte_only && z_keeps_top)) {
        targets.add(drawn_z_pages(primitive));
    }
    return texture_reads(primitive).overlaps(targets);
}

void copy_pages(Vram& to, const Vram& from, const VramPages& pages) {
    constexpr std::size_t page_bytes = Vram::size / VramPages::count;
    for (u32 page = 0; page < VramPages::count; ++page) {
        if (pages.pages.test(page)) {
            std::memcpy(to.data() + page * page_bytes, from.bytes().data() + page * page_bytes,
                        page_bytes);
        }
    }
}
