#include "gs/interpolation.h"

#include "gs/coverage.h"

#include <algorithm>
#include <array>
#include <bit>
#include <optional>
#include <utility>

namespace {

__extension__ typedef __int128 s128;

// The bits a positive value needs: the least n with 2^n above it.
u32 bit_length(s128 value) {
    const auto high = static_cast<u64>(value >> 64);
    return high != 0 ? 64 + static_cast<u32>(std::bit_width(high))
                     : static_cast<u32>(std::bit_width(static_cast<u64>(value)));
}

// A positive divisor's power of two, if it is one. Most here are, and a shift is far quicker
// than dividing 128 bits.
std::optional<u32> power_of_two(s128 divisor) {
    if ((divisor & (divisor - 1)) != 0) {
        return std::nullopt;
    }
    return bit_length(divisor) - 1;
}

// Rounds a quotient down, for a positive divisor.
s128 floor_divide(s128 dividend, s128 divisor) {
    if (const std::optional<u32> shift = power_of_two(divisor)) {
        return dividend >> *shift;
    }
    const s128 quotient = dividend / divisor;
    return (dividend % divisor != 0 && dividend < 0) ? quotient - 1 : quotient;
}

// The reciprocal the GS multiplies a texture coordinate's change by, as numerator / denominator:
// interpolated in a straight line from the centre of the value's bucket, the value with
// everything below its top 9 bits replaced by a half, 1/c - (w - c)/c^2. It falls short of 1/w
// by (w - c)^2/c^3: nothing at the centre, most at a bucket's ends. A power of two's is exact.
// Measured on sprites' widths (experiments/models/sprite_steps.py).
struct Reciprocal {
    s128 numerator;
    s128 denominator;
};

Reciprocal interpolated_reciprocal(u64 value) {
    const int low = static_cast<int>(std::bit_width(value)) - 9;
    unsigned halving = 0; // The centre is centre / 2^halving: a fraction above a short value
    s128 centre = value;
    if (!std::has_single_bit(value)) {
        if (low > 0) {
            centre = ((value >> low) << low) + (u64{1} << (low - 1));
        } else {
            halving = static_cast<unsigned>(1 - low);
            centre = (value << halving) + 1;
        }
    }
    return {(2 * centre - (s128{value} << halving)) << halving, centre * centre};
}

s64 held_to(s128 value, s128 limit) {
    return static_cast<s64>(std::clamp(value, -limit, limit));
}

} // namespace

GsPlane plane_of(const GsPrimitive& primitive, s64 a, s64 b, s64 c, s32 x, s32 y) {
    const GsVertex& va = primitive.vertices[0];
    const GsVertex& vb = primitive.vertices[1];
    const GsVertex& vc = primitive.vertices[2];

    GsPlane plane{};
    plane.origin_x = x;
    plane.origin_y = y;
    plane.lowest = std::min({a, b, c});
    plane.highest = std::max({a, b, c});

    // In sixteenths of a pixel: value(X, Y) = a + (nx (X - xa) + ny (Y - ya)) / det.
    s128 det =
        s128{s64{vb.x} - va.x} * (s64{vc.y} - va.y) - s128{s64{vc.x} - va.x} * (s64{vb.y} - va.y);
    if (det == 0) {
        plane.exact = false;
        plane.origin = a << GsPlane::fraction_bits;
        return plane;
    }

    const s128 area = det < 0 ? -det : det;
    if (area <= GsPlane::largest_exact_area) {
        // The edge facing a vertex runs between the other two, wound so that inside is positive,
        // as GsTriangle winds them.
        const auto edge = [&](const GsVertex& from, const GsVertex& to, s32(&out)[4]) {
            if (det > 0) {
                out[0] = from.x, out[1] = from.y, out[2] = to.x, out[3] = to.y;
            } else {
                out[0] = to.x, out[1] = to.y, out[2] = from.x, out[3] = from.y;
            }
        };
        plane.exact = true;
        plane.first = a;
        plane.second_difference = b - a;
        plane.third_difference = c - a;
        plane.area = static_cast<s64>(area);
        edge(vc, va, plane.second_edge);
        edge(va, vb, plane.third_edge);
        return plane;
    }

    s128 nx = s128{b - a} * (s64{vc.y} - va.y) - s128{c - a} * (s64{vb.y} - va.y);
    s128 ny = s128{c - a} * (s64{vb.x} - va.x) - s128{b - a} * (s64{vc.x} - va.x);
    if (det < 0) {
        det = -det;
        nx = -nx;
        ny = -ny;
    }

    constexpr s128 one = s128{1} << GsPlane::fraction_bits;
    const s128 at_origin = s128{a} * det + nx * (s128{x} * 16 - va.x) + ny * (s128{y} * 16 - va.y);
    plane.exact = false;
    plane.origin = held_to(floor_divide(at_origin * one, det), s128{1} << 60);
    plane.step_x = held_to(floor_divide(nx * 16 * one, det), s128{1} << 46);
    plane.step_y = held_to(floor_divide(ny * 16 * one, det), s128{1} << 46);
    return plane;
}

namespace {

// Rounds a quotient toward zero, which C++ division of integers already does, for a positive
// divisor.
s128 toward_zero(s128 dividend, s128 divisor) {
    if (const std::optional<u32> shift = power_of_two(divisor)) {
        return dividend >= 0 ? dividend >> *shift : -((-dividend) >> *shift);
    }
    return dividend / divisor;
}

s32 floor_div(s32 value, s32 divisor) {
    return value >= 0 ? value / divisor : -((-value + divisor - 1) / divisor);
}

} // namespace

namespace {

// Whether a triangle covers any pixel of the column its leftmost vertex is on, whatever the
// scissor: only where that vertex's row or an upright edge down from it can.
bool covers_column(const GsPrimitive& primitive, s32 column) {
    constexpr u64 everywhere = u64{2047} << 16 | u64{2047} << 48;
    GsPrimitive whole = primitive;
    whole.scissor = everywhere;
    const std::optional<GsTriangle> triangle = GsTriangle::of(whole);
    if (!triangle) {
        return false;
    }
    s32 top = primitive.vertices[0].y;
    s32 bottom = top;
    for (const GsVertex& v : primitive.vertices) {
        if (v.x == column * 16) {
            top = std::min(top, v.y);
            bottom = std::max(bottom, v.y);
        }
    }
    for (const GsVertex& v : primitive.vertices) {
        if (v.x != column * 16) {
            continue;
        }
        // The rows at the ends of what's on the column, and one inside it: a left edge covers
        // every row between its ends, so one tells for all.
        for (const s32 y : {-floor_div(-top, 16), -floor_div(-top, 16) + 1, floor_div(bottom, 16),
                            floor_div(v.y, 16)}) {
            if (y * 16 < top || y * 16 > bottom) {
                continue;
            }
            const GsSpan span = triangle->row(y);
            if (!span.empty() && span.first == column) {
                return true;
            }
        }
    }
    return false;
}

} // namespace

GsShading shading_of(const GsPrimitive& primitive) {
    GsShading shading{};
    struct Corner {
        s32 x;
        s32 y;
        s64 values[5];
    };
    std::array<Corner, 3> corners{};
    for (u32 i = 0; i < 3; ++i) {
        const GsVertex& v = primitive.vertices[i];
        corners[i] = {v.x, v.y, {v.r, v.g, v.b, v.a, v.fog}};
    }

    // Which side of the long edge the middle vertex is on, by height, then x.
    std::array<u32, 3> order{0, 1, 2};
    std::ranges::sort(order, [&](u32 a, u32 b) {
        return std::pair{corners[a].y, corners[a].x} < std::pair{corners[b].y, corners[b].x};
    });
    const Corner& top = corners[order[0]];
    const Corner& middle = corners[order[1]];
    const Corner& bottom = corners[order[2]];
    const s64 side = (s64{bottom.x} - top.x) * (s64{middle.y} - top.y) -
                     (s64{bottom.y} - top.y) * (s64{middle.x} - top.x);
    // A flat-bottomed triangle isn't mirrored, though its middle vertex, the left one of the
    // bottom two, is left of the long edge (gs-probe's bottom-left-ramps-down); a flat-topped
    // one isn't either, as the sort has it.
    shading.mirrored = side > 0 && middle.y != bottom.y ? 1 : 0;
    if (shading.mirrored != 0) {
        for (Corner& corner : corners) {
            corner.x = 16 - corner.x; // Pixel x becomes 1 - x
        }
    }

    // The top and leftmost vertices of the possibly mirrored triangle.
    u32 top_index = 0;
    u32 left_index = 0;
    for (u32 i = 1; i < 3; ++i) {
        if (std::pair{corners[i].y, corners[i].x} <
            std::pair{corners[top_index].y, corners[top_index].x}) {
            top_index = i;
        }
        if (std::pair{corners[i].x, corners[i].y} <
            std::pair{corners[left_index].x, corners[left_index].y}) {
            left_index = i;
        }
    }
    // Blocks start at the first column of pixels right of the leftmost vertex, down to an even
    // one, or at that vertex's own column when it's on one and the triangle covers a pixel of it,
    // as with an upright left edge or a flat top that starts there. Mirrored, it's always the
    // next: the column's edge is a right edge there, which covers nothing. It had been taken
    // from the top vertex, which every ramp suite agreed with, their edges all moving by
    // multiples of 8 pixels; triangles whose left edge leans gently left showed otherwise
    // (experiments/models/gouraud-grid.py).
    const Corner& leftmost = corners[left_index];
    s32 first_column = floor_div(leftmost.x, 16) + 1;
    if (shading.mirrored == 0 && leftmost.x % 16 == 0 &&
        covers_column(primitive, leftmost.x / 16)) {
        first_column = leftmost.x / 16;
    }
    shading.start = floor_div(first_column, 2) * 2;
    shading.bottom_row = left_index == top_index ? 0 : 1;
    shading.block_shift = primitive.textured || primitive.fogged ? 2 : 3;

    const Corner& v0 = corners[0];
    const Corner& v1 = corners[1];
    const Corner& v2 = corners[2];
    const s128 det =
        s128{s64{v1.x} - v0.x} * (s64{v2.y} - v0.y) - s128{s64{v2.x} - v0.x} * (s64{v1.y} - v0.y);
    const Corner& left = corners[left_index];
    // The gradients, per pixel, are 16 nx / det and 16 ny / det. The GS divides through a
    // reciprocal of |det| with 8 significant bits, truncated, for colour and fog, and with 40
    // for depth and U and V.
    const s128 area = det < 0 ? -det : det;
    const s128 sign = det < 0 ? -1 : 1;
    const u32 area_bits = det != 0 ? bit_length(area) : 0;
    const u32 colour_shift = 7 + area_bits;
    const s128 colour_reciprocal = det != 0 ? (s128{1} << colour_shift) / area : 0;
    const u32 fine_shift = 39 + area_bits; // The product stays below 2^110
    const s128 fine_whole = s128{1} << fine_shift;
    const s128 fine_reciprocal = det != 0 ? fine_whole / area : 0;
    for (u32 channel = 0; channel < 5; ++channel) {
        GsShading::Channel& c = shading.channels[channel];
        const s64 a = v0.values[channel];
        const s64 b = v1.values[channel];
        const s64 d = v2.values[channel];
        c.lowest = std::min({a, b, d});
        c.highest = std::max({a, b, d});
        if (det == 0) {
            c.base = left.values[channel] << GsShading::fraction_bits;
            continue;
        }
        const s128 nx = 16 * (s128{b - a} * (s64{v2.y} - v0.y) - s128{d - a} * (s64{v1.y} - v0.y));
        const s128 ny = 16 * (s128{d - a} * (s64{v1.x} - v0.x) - s128{b - a} * (s64{v2.x} - v0.x));
        const s128 gx_scaled = nx * colour_reciprocal * sign; // The gradient times 2^shift
        const s128 gy_scaled = ny * colour_reciprocal * sign;
        const s128 gx_block =
            toward_zero(gx_scaled * 1024, s128{1} << colour_shift); // In 1/1024ths
        const s128 gy_block = toward_zero(gy_scaled * 1024, s128{1} << colour_shift);
        const s128 gx_pixel = toward_zero(gx_scaled * 16, s128{1} << colour_shift); // In 1/16ths
        const s128 gy_pixel = toward_zero(gy_scaled * 16, s128{1} << colour_shift);
        // In 2^-14: a 1/1024th is 16 of them, and a sixteenth of a pixel times a 1/1024th one.
        c.block_x = static_cast<s64>(gx_block * 16);
        c.block_y = static_cast<s64>(gy_block * 16);
        c.pixel_x = static_cast<s64>(gx_pixel * 1024);
        c.pixel_y = static_cast<s64>(gy_pixel * 1024);
        c.base = static_cast<s64>((s128{left.values[channel]} << GsShading::fraction_bits) +
                                  gx_block * (s128{shading.start + 2} * 16 - left.x) -
                                  gy_block * left.y);
    }

    // Depth, by its own rule (GsShading::Depth), from the possibly mirrored vertices.
    GsShading::Depth& depth = shading.depth;
    const s64 z0 = primitive.vertices[0].z;
    const s64 z1 = primitive.vertices[1].z;
    const s64 z2 = primitive.vertices[2].z;
    const s64 z_left = primitive.vertices[left_index].z;
    depth.lowest = std::min({z0, z1, z2});
    depth.highest = std::max({z0, z1, z2});
    depth.base = z_left << GsShading::fraction_bits;
    if (det != 0) {
        const s128 whole = fine_whole;
        const s128 reciprocal = fine_reciprocal;
        const s128 nx =
            16 * (s128{z1 - z0} * (s64{v2.y} - v0.y) - s128{z2 - z0} * (s64{v1.y} - v0.y));
        const s128 ny =
            16 * (s128{z2 - z0} * (s64{v1.x} - v0.x) - s128{z1 - z0} * (s64{v2.x} - v0.x));
        const s128 gx_scaled = nx * reciprocal * sign; // The gradient times 2^shift
        const s128 gy_scaled = ny * reciprocal * sign;
        const s128 gx_chain = toward_zero(gx_scaled * 1024, whole); // In 1/1024ths
        const s128 gy_chain = toward_zero(gy_scaled * 1024, whole);
        // The steps inside a group come from the gradient cut toward zero to 6 bits first.
        const s128 fine = toward_zero(gx_scaled * 64, whole); // In 1/64ths
        const s128 down = floor_divide(fine, 4);              // In 1/16ths
        const s128 up = -floor_divide(-fine, 4);
        const s128 twice_up = -floor_divide(-2 * fine, 4);
        const s128 row = toward_zero(gy_scaled * 16, whole);
        depth.chain_x = static_cast<s64>(gx_chain * 16);
        depth.chain_y = static_cast<s64>(gy_chain * 16);
        depth.base =
            static_cast<s64>((s128{z_left} << GsShading::fraction_bits) +
                             gx_chain * (s128{shading.start} * 16 - left.x) - gy_chain * left.y);
        depth.steps[0] = static_cast<s64>(-twice_up * 1024);
        depth.steps[1] = static_cast<s64>(-up * 1024);
        depth.steps[2] = 0;
        depth.steps[3] = static_cast<s64>(down * 1024);
        depth.row = static_cast<s64>(row * 1024);
    }

    // U and V, by their own rule (GsShading::Coordinate), through the same reciprocal.
    for (u32 which = 0; which < 2; ++which) {
        GsShading::Coordinate& coordinate = shading.coordinates[which];
        const auto value_of = [which](const GsVertex& vertex) {
            return s64{which == 0 ? vertex.u : vertex.v};
        };
        const s64 a = value_of(primitive.vertices[0]);
        const s64 b = value_of(primitive.vertices[1]);
        const s64 e = value_of(primitive.vertices[2]);
        const s64 from = value_of(primitive.vertices[left_index]);
        constexpr unsigned bits = GsShading::Coordinate::fraction_bits;
        coordinate.lowest = std::min({a, b, e});
        coordinate.highest = std::max({a, b, e});
        coordinate.base = from << bits;
        if (det == 0) {
            continue;
        }
        const Reciprocal reciprocal = interpolated_reciprocal(static_cast<u64>(area));
        const s128 nx = 16 * (s128{b - a} * (s64{v2.y} - v0.y) - s128{e - a} * (s64{v1.y} - v0.y));
        const s128 ny = 16 * (s128{e - a} * (s64{v1.x} - v0.x) - s128{b - a} * (s64{v2.x} - v0.x));
        // Per pixel, cut toward zero to 11 bits below the point, in 2^-11 sixteenths.
        const s128 gx =
            toward_zero(nx * reciprocal.numerator * sign * 2048, reciprocal.denominator);
        const s128 gy =
            toward_zero(ny * reciprocal.numerator * sign * 2048, reciprocal.denominator);
        // In 2^-15: a 2^-11 per pixel is 16 per pixel, and the vertex is in sixteenths of one.
        coordinate.step_x = static_cast<s64>(gx * 16);
        coordinate.step_y = static_cast<s64>(gy * 16);
        coordinate.base = static_cast<s64>((s128{from} << bits) - gx * left.x - gy * left.y);
    }
    return shading;
}

GsShading line_shading_of(const GsPrimitive& primitive) {
    GsShading shading{};
    const GsVertex& a = primitive.vertices[0];
    const GsVertex& b = primitive.vertices[1];
    const s64 dx = s64{b.x} - a.x;
    const s64 dy = s64{b.y} - a.y;
    const bool x_major = (dx < 0 ? -dx : dx) > (dy < 0 ? -dy : dy);
    const s64 along_major = x_major ? dx : dy;
    const s64 length = along_major < 0 ? -along_major : along_major;
    const s64 from[5] = {a.r, a.g, a.b, a.a, a.fog};
    const s64 to[5] = {b.r, b.g, b.b, b.a, b.fog};

    // Along a row, a line drawn leftward is worked out as its mirror image.
    shading.mirrored = x_major && along_major < 0 ? 1 : 0;
    const s32 start_x = shading.mirrored != 0 ? 16 - a.x : a.x;
    shading.start = floor_div(-floor_div(-start_x, 16), 2) * 2;
    // Down a column, pairs of rows are anchored at their first in the line's direction.
    shading.bottom_row = !x_major && along_major < 0 ? 1 : 0;
    shading.block_shift = 3; // Not measured on textured or fogged lines

    u32 bits = 0;
    while (length != 0 && (s64{1} << bits) <= length) {
        ++bits;
    }
    const u32 shift = 7 + bits;
    const s128 reciprocal = length != 0 ? (s128{1} << shift) / length : 0;
    for (u32 channel = 0; channel < 5; ++channel) {
        GsShading::Channel& c = shading.channels[channel];
        c.lowest = std::min(from[channel], to[channel]);
        c.highest = std::max(from[channel], to[channel]);
        // Per pixel in the direction of travel, times 2^shift.
        const s128 scaled = 16 * s128{to[channel] - from[channel]} * reciprocal;
        const s128 block = toward_zero(scaled * 1024, s128{1} << shift); // In 1/1024ths
        const s128 pixel = toward_zero(scaled * 16, s128{1} << shift);   // In 1/16ths
        const s128 value = s128{from[channel]} << GsShading::fraction_bits;
        if (x_major) {
            c.block_x = static_cast<s64>(block * 16);
            c.pixel_x = static_cast<s64>(pixel * 1024);
            c.base = static_cast<s64>(value + block * (s128{shading.start + 2} * 16 - start_x));
        } else {
            // Per row downward: the direction of travel's, negated for a line drawn upward.
            const s128 sign = along_major < 0 ? -1 : 1;
            c.block_y = static_cast<s64>(sign * block * 16);
            c.pixel_y = static_cast<s64>(sign * pixel * 1024);
            c.base = static_cast<s64>(value - sign * block * a.y);
        }
    }
    return shading;
}

namespace {

s64 floor_divide_64(s64 dividend, s64 divisor) {
    if (divisor < 0) {
        dividend = -dividend;
        divisor = -divisor;
    }
    const s64 quotient = dividend / divisor;
    return (dividend % divisor != 0 && dividend < 0) ? quotient - 1 : quotient;
}

s32 exponent_of(u32 bits) {
    return static_cast<s32>((bits >> 23) & 0xFF) - 127;
}

bool is_zero(u32 bits) {
    return ((bits >> 23) & 0xFF) == 0;
}

// The position of the highest set bit.
s32 highest_bit(u64 value) {
    s32 position = -1;
    while (value != 0) {
        value >>= 1;
        ++position;
    }
    return position;
}

constexpr s32 farthest_coordinate = 1 << 24;

} // namespace

s32 common_exponent(u32 a, u32 b, u32 c) {
    s32 exponent = -127;
    bool any = false;
    for (const u32 bits : {a, b, c}) {
        if (!is_zero(bits)) {
            exponent = std::max(exponent, exponent_of(bits));
            any = true;
        }
    }
    return any ? exponent : 0;
}

s64 scaled(u32 float_bits, s32 exponent) {
    if (is_zero(float_bits)) {
        return 0;
    }
    const s64 mantissa = s64{(float_bits & 0x7FFFFF) | 0x800000};
    // The value is mantissa * 2^(e - 23); scaled by 2^(30 - exponent).
    const s32 shift = exponent_of(float_bits) - 23 + 30 - exponent;
    const s64 magnitude = shift >= 0 ? (shift > 7 ? s64{1} << 30 : mantissa << shift)
                                     : (shift < -40 ? 0 : mantissa >> -shift);
    return (float_bits >> 31) != 0 ? -magnitude : magnitude;
}

s32 texel_coordinate(s64 s, s32 s_exponent, s64 q, s32 q_exponent, u32 size_log2) {
    if (q == 0) {
        q = s64{1} << 30;
        q_exponent = 0;
    }
    // floor(s * 2^(s_exponent - 30) / (q * 2^(q_exponent - 30)) * 2^(size_log2 + 4))
    const s32 shift = s_exponent - q_exponent + static_cast<s32>(size_log2) + 4;
    const bool negative = (s < 0) != (q < 0);
    s64 result = 0;
    if (s == 0) {
        result = 0;
    } else if (shift > 31) {
        result = negative ? -farthest_coordinate : farthest_coordinate;
    } else if (shift >= 0) {
        result = floor_divide_64(s << shift, q);
    } else if (shift <= -31) {
        // Both are under 2^31, so the quotient is less than one either way.
        result = negative ? -1 : 0;
    } else {
        result = floor_divide_64(s, q * (s64{1} << -shift));
    }
    return static_cast<s32>(std::clamp<s64>(result, -farthest_coordinate, farthest_coordinate));
}

s32 level_of_detail(s64 q, s32 q_exponent, u32 l, s32 k, bool fixed) {
    if (fixed) {
        return k;
    }
    const u64 magnitude = static_cast<u64>(q < 0 ? -q : q);
    if (magnitude == 0) {
        return 1 << 20; // As small as Q gets: the smallest level there is
    }
    // log2|Q| to 10 bits below the point, bit by bit: squaring the mantissa, held in [1, 2) with
    // 30 fraction bits, doubles its logarithm, and a square of 2 or more gives the next bit.
    const s32 top = highest_bit(magnitude);
    u64 mantissa = top >= 30 ? magnitude >> (top - 30) : magnitude << (30 - top);
    s64 log2_q = s64{top + q_exponent - 30} << 10;
    for (s32 bit = 9; bit >= 0; --bit) {
        mantissa = (mantissa * mantissa) >> 30;
        if (mantissa >= (u64{2} << 30)) {
            mantissa >>= 1;
            log2_q |= s64{1} << bit;
        }
    }
    // K - log2|Q| * 2^L, with log2|Q| cut down to 8 bits below the point and the level raised
    // by 9/256: gs-probe's q-ramps cross levels later than the exact value, by about 0.6 of a
    // sixteenth, more where L is 3. In 1/256ths of a level, rounded down to sixteenths, which
    // rounds to a level as the exact value would.
    const s64 lod = 16 * s64{k} - ((log2_q >> 2) << l) + 9;
    const s64 sixteenths = lod >= 0 ? lod / 16 : -((-lod + 15) / 16);
    return static_cast<s32>(std::clamp<s64>(sixteenths, -(1 << 20), 1 << 20));
}

s64 along(s64 from, s64 to, s64 start, s64 end, s64 position) {
    if (end == start) {
        return from;
    }
    return from + floor_divide_64((to - from) * (position - start), end - start);
}

s64 sprite_along(s64 from, s64 to, s64 start, s64 end, s64 position) {
    if (end == start) {
        return from;
    }
    const s64 span = end - start;
    const Reciprocal reciprocal =
        interpolated_reciprocal(static_cast<u64>(span < 0 ? -span : span));
    const s128 scaled = s128{to - from} * (span < 0 ? -1 : 1) * reciprocal.numerator * 32768;
    const s128 gradient = toward_zero(scaled, reciprocal.denominator);
    return from + static_cast<s64>(floor_divide(gradient * (position - start), s128{1} << 15));
}

GsStepper::GsStepper(s64 from, s64 to, s64 start, s64 end, s64 first) : from_{from} {
    if (end == start) {
        return;
    }
    s64 difference = to - from;
    span_ = end - start;
    if (span_ < 0) {
        span_ = -span_;
        difference = -difference;
    }
    const s64 offset = difference * (first - start);
    quotient_ = floor_divide_64(offset, span_);
    remainder_ = offset - quotient_ * span_;
    whole_step_ = floor_divide_64(difference * 16, span_);
    part_step_ = difference * 16 - whole_step_ * span_;
}
