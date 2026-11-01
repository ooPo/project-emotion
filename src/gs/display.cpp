#include "gs/display.h"

#include "common/bits.h"

#include <algorithm>
#include <limits>
#include <optional>

namespace {

constexpr u32 reg_pmode = 0x0;
constexpr u32 reg_smode2 = 0x2;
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
    };
}

struct Rgba {
    u32 r;
    u32 g;
    u32 b;
    u32 a;
};

Rgba read_pixel(const Circuit& circuit, const Vram& vram, u32 x, u32 y) {
    const u32 raw = vram.read_pixel(circuit.psm, circuit.base, circuit.width_units,
                                    circuit.buffer_x + x, circuit.buffer_y + y);

    switch (circuit.psm) {
    case Psm::Ct16:
    case Psm::Ct16s:
        return {(raw & 0x1F) << 3, ((raw >> 5) & 0x1F) << 3, ((raw >> 10) & 0x1F) << 3,
                (raw >> 15) * 0x80};
    case Psm::Ct24: return {raw & 0xFF, (raw >> 8) & 0xFF, (raw >> 16) & 0xFF, 0x80};
    default: return {raw & 0xFF, (raw >> 8) & 0xFF, (raw >> 16) & 0xFF, raw >> 24};
    }
}

bool inside(const Circuit& circuit, u32 x, u32 y) {
    return x >= circuit.screen_x && x < circuit.screen_x + circuit.width && y >= circuit.screen_y &&
           y < circuit.screen_y + circuit.height;
}

u32 mix(u32 front, u32 back, u32 alpha) {
    return (front * alpha + back * (255 - alpha)) / 255;
}

} // namespace

GsFrame compose_frame(const GsPrivilegedRegisters& registers, const Vram& vram) {
    const u64 pmode = registers[reg_pmode];
    const u64 background = registers[reg_bgcolor];

    // In interlaced FRAME mode, both fields read every line, so each buffer line fills two lines of
    // the woven picture.
    const u64 smode2 = registers[reg_smode2];
    const u32 lines_per_row = bit(smode2, 0) && bit(smode2, 1) ? 2 : 1;

    std::optional<Circuit> circuit1;
    std::optional<Circuit> circuit2;

    if (bit(pmode, 0)) {
        circuit1 = read_circuit(registers[reg_dispfb1], registers[reg_display1]);
    }
    if (bit(pmode, 1)) {
        circuit2 = read_circuit(registers[reg_dispfb2], registers[reg_display2]);
    }
    if (!circuit1 && !circuit2) {
        return {};
    }

    u32 left = std::numeric_limits<u32>::max();
    u32 top = std::numeric_limits<u32>::max();
    u32 right = 0;
    u32 bottom = 0;

    for (const auto& circuit : {circuit1, circuit2}) {
        if (circuit) {
            left = std::min(left, circuit->screen_x);
            top = std::min(top, circuit->screen_y);
            right = std::max(right, circuit->screen_x + circuit->width);
            bottom = std::max(bottom, circuit->screen_y + circuit->height);
        }
    }

    GsFrame frame{.width = right - left, .height = bottom - top, .pixels = {}};
    frame.pixels.resize(std::size_t{frame.width} * frame.height);

    const bool fixed_alpha = bit(pmode, 5);
    const bool over_background = bit(pmode, 7);
    const auto alpha_value = static_cast<u32>(bits(pmode, 15, 8));

    const Rgba back_color{static_cast<u32>(bits(background, 7, 0)),
                          static_cast<u32>(bits(background, 15, 8)),
                          static_cast<u32>(bits(background, 23, 16)), 0};

    for (u32 y = 0; y < frame.height; ++y) {
        for (u32 x = 0; x < frame.width; ++x) {
            const u32 screen_x = x + left;
            const u32 screen_y = y + top;

            Rgba under = back_color;
            if (circuit2 && !over_background && inside(*circuit2, screen_x, screen_y)) {
                under = read_pixel(*circuit2, vram, screen_x - circuit2->screen_x,
                                   (screen_y - circuit2->screen_y) / lines_per_row);
            }

            Rgba out = under;
            if (circuit1 && inside(*circuit1, screen_x, screen_y)) {
                const Rgba over = read_pixel(*circuit1, vram, screen_x - circuit1->screen_x,
                                             (screen_y - circuit1->screen_y) / lines_per_row);

                // Frame alpha treats 0x80 as 1.0, which is an assumption from the rest of the GS.
                const u32 alpha = fixed_alpha ? alpha_value : std::min(over.a * 2, 255u);

                out = {mix(over.r, under.r, alpha), mix(over.g, under.g, alpha),
                       mix(over.b, under.b, alpha), 0};
            }

            frame.pixels[std::size_t{y} * frame.width + x] =
                out.r | (out.g << 8) | (out.b << 16) | 0xFF000000;
        }
    }

    return frame;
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
