#include "gs/interpolation.h"

#include "gs/coverage.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstdlib>
#include <optional>
#include <utility>

namespace {

__extension__ typedef __int128 s128;
__extension__ typedef unsigned __int128 u128;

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

// The reciprocal the GS multiplies a texture coordinate's change, or a small difference in Z, by,
// as numerator / denominator: interpolated in a straight line from the centre of the value's
// bucket, the value with everything below its top 9 bits replaced by a half, 1/c - (w - c)/c^2.
// It falls short of 1/w by (w - c)^2/c^3: nothing at the centre, most at a bucket's ends. A
// power of two's is exact. Measured on sprites' widths (experiments/models/sprite_steps.py).
struct Reciprocal {
    s128 numerator;
    s128 denominator;
    u64 centre; // When it's a whole number of 10 bits or more, and otherwise 0
};

Reciprocal interpolated_reciprocal(u64 value) {
    const int low = static_cast<int>(std::bit_width(value)) - 9;
    unsigned halving = 0; // The centre is centre / 2^halving: a fraction above a short value
    s128 centre = value;
    u64 whole_centre = 0;
    if (!std::has_single_bit(value)) {
        if (low > 0) {
            whole_centre = ((value >> low) << low) + (u64{1} << (low - 1));
            centre = whole_centre;
        } else {
            halving = static_cast<unsigned>(1 - low);
            centre = (value << halving) + 1;
        }
    }
    return {(2 * centre - (s128{value} << halving)) << halving, centre * centre, whole_centre};
}

// Whether the table's entry for a centre is just under its reciprocal, by the centre's 10
// significant bits: the entry is 1/c to 32 significant bits, and 99 of the 256 came out under,
// the others at or over. Asked of a PS2 one centre at a time, with triangles whose Z rises by
// exactly 16 a pixel, which step by one less across the whole triangle if the reciprocal is
// under (experiments/models/depth-ten-bit.py). Bit i of word j is the centre whose top 10 bits
// are 513 + 2 * (32 * j + i).
constexpr std::array<u32, 8> entries_under = {0x11312D8B, 0x401812BA, 0xD80175A1, 0x6CA50A50,
                                              0x9B136498, 0xC410A8DB, 0x45191802, 0xE15D0FA0};

// The reciprocal of 32 significant bits that depth's larger differences go through. A PS2's is
// the one just under 1/area or the one just over, and which isn't rounding: within a bucket, the
// area's top 9 bits, its reciprocal follows a line whose slope is a whole number of last places
// a bucket, with the curve of 1/area added, exact but for its fourth power. So the point where
// it turns from under to over, as 1/area's fraction in the 32nd bit, moves across a bucket by
// that whole slope less the true one. Each bucket has its own whole number, the one above the
// true slope or the one below, and its own offset; both were read off a console, 80 areas or
// more a bucket (docs/hardware/tables/gs-depth-reciprocal.csv), and the rule gets 97% of the
// 46,000 areas asked, where rounding gets 89%. What the rest goes by isn't known. At a bucket's
// centre itself the reciprocal is the setup table's entry, under or over, for all 256.
// Bit i of word j is the bucket 256 + 32 * j + i: whether its slope is the whole number above.
constexpr std::array<u32, 8> slopes_up = {0x2BB85F22, 0xDE57DB61, 0x712FFFE6, 0xEFAEDFFE,
                                          0xDFFFDEBB, 0xFA7E7B7D, 0xFDDBEFF9, 0x7BF96FEF};
// Each bucket's offset, in thousandths of the last place.
constexpr std::array<u16, 256> bucket_offsets = {
    398, 516, 420, 384, 464, 532, 450, 360, 540, 598, 502, 514, 570, 480, 578, 386, 398, 424, 432,
    490, 494, 522, 460, 586, 476, 572, 482, 450, 466, 474, 420, 370, 516, 396, 378, 462, 416, 580,
    482, 460, 522, 508, 416, 564, 528, 420, 570, 484, 486, 578, 558, 382, 520, 436, 582, 388, 348,
    522, 520, 536, 514, 372, 530, 504, 414, 520, 556, 468, 414, 486, 496, 516, 520, 588, 528, 526,
    490, 578, 572, 510, 600, 540, 518, 522, 466, 460, 396, 406, 490, 380, 436, 416, 484, 498, 542,
    374, 350, 498, 530, 528, 480, 470, 552, 564, 532, 510, 484, 582, 544, 384, 504, 466, 448, 516,
    504, 532, 448, 542, 368, 506, 554, 472, 552, 512, 386, 518, 566, 588, 500, 500, 358, 462, 486,
    476, 448, 580, 336, 480, 562, 472, 496, 440, 498, 586, 556, 548, 478, 558, 476, 536, 546, 594,
    472, 512, 540, 540, 462, 418, 492, 508, 528, 434, 488, 500, 546, 530, 478, 448, 486, 604, 392,
    490, 574, 486, 540, 436, 400, 536, 500, 484, 502, 494, 534, 412, 366, 488, 396, 568, 452, 492,
    498, 524, 480, 404, 422, 474, 462, 532, 568, 576, 532, 498, 464, 470, 404, 558, 530, 510, 538,
    590, 434, 460, 560, 410, 542, 462, 490, 412, 488, 486, 582, 492, 568, 492, 480, 472, 528, 538,
    438, 494, 570, 568, 574, 520, 486, 470, 400, 516, 460, 330, 524, 364, 402, 482, 572, 504, 550,
    474, 566, 448, 352, 494, 548, 568, 486, 332,
};

u64 reciprocal_for_depth(u64 area) {
    const unsigned length = static_cast<unsigned>(std::bit_width(area));
    const u128 whole = u128{1} << (31 + length);
    const u64 under = static_cast<u64>(whole / area);
    const u128 left = whole % area;
    if (left == 0) {
        return under;
    }
    const u128 wide = u128{area} << (length < 10 ? 10 - length : 0);
    const unsigned bits = (length < 10 ? 10 : length) - 9; // Below the bucket's nine
    const u32 bucket = static_cast<u32>(wide >> bits);
    const u128 low = wide & ((u128{1} << bits) - 1);
    const u32 entry = bucket - 256;
    if (low == u128{1} << (bits - 1)) {
        return under + ((entries_under[entry / 32] >> (entry % 32) & 1) != 0 ? 0 : 1);
    }
    const s128 centre = 2 * s128{bucket} + 1;
    // The area's place from the bucket's centre, in 2^-32 of a bucket; the whole slope less the
    // true one, 2^42 / centre^2, in 2^-32 of a last place; and the fourth power's part.
    const s128 place = static_cast<s128>((low << 32) >> bits) - (s128{1} << 31);
    const s128 true_fraction =
        static_cast<s128>(((u128{1} << 74) / static_cast<u128>(centre * centre)) & 0xFFFFFFFFu);
    const s128 up = (slopes_up[entry / 32] >> (entry % 32) & 1) != 0 ? s128{1} << 32 : 0;
    const s128 slope = up - true_fraction;
    const s128 square = (place * place) >> 32;
    const s128 fourth = (square * square) >> 32;
    const s128 fifth = centre * centre * centre * centre * centre;
    const s128 threshold = (s128{bucket_offsets[entry]} << 32) / 1000 +
                           floor_divide(slope * place, s128{1} << 32) + (fourth << 45) / fifth;
    const s128 fraction = static_cast<s128>((left << 32) / area);
    return under + (fraction >= threshold ? 1 : 0);
}

// A number times the interpolated reciprocal of `value`, cut toward zero. Where the table's
// entry for the centre is under, the product is less by the number times what the entry lost,
// which takes a product that would be whole, or nearly, one lower.
s128 through_reciprocal(s128 number, u64 value) {
    const Reciprocal reciprocal = interpolated_reciprocal(value);
    const s128 product = number * reciprocal.numerator;
    const s128 cut = toward_zero(product, reciprocal.denominator);
    const u64 centre = reciprocal.centre;
    if (centre == 0 || cut == 0 || std::bit_width(centre) > 32) {
        return cut;
    }
    const u32 entry = (static_cast<u32>(centre >> (std::bit_width(centre) - 10)) - 513) / 2;
    if ((entries_under[entry / 32] >> (entry % 32) & 1) == 0) {
        return cut;
    }
    // The entry is floor(2^places / c) / 2^places, less than 1/c by lost / (c * 2^places). The
    // product is less by |number| * that, which is under one; it drops a whole step if the
    // part cut off, remainder / c^2, is smaller.
    const unsigned places = 31 + static_cast<unsigned>(std::bit_width(centre));
    const u128 lost = (u128{1} << places) % centre;
    const u128 magnitude = static_cast<u128>(product < 0 ? -product : product);
    const u128 remainder = magnitude % static_cast<u128>(reciprocal.denominator);
    const u128 size = static_cast<u128>(number < 0 ? -number : number);
    if ((remainder << places) < size * lost * centre) {
        return cut > 0 ? cut - 1 : cut + 1;
    }
    return cut;
}

s32 floor_div(s32 value, s32 divisor) {
    return value >= 0 ? value / divisor : -((-value + divisor - 1) / divisor);
}

} // namespace

u64 depth_reciprocal(u64 area) {
    return reciprocal_for_depth(area);
}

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
    // reciprocal of |det| with 8 significant bits, truncated, for colour and fog; depth and U
    // and V have their own below.
    const s128 area = det < 0 ? -det : det;
    const s128 sign = det < 0 ? -1 : 1;
    const u32 area_bits = det != 0 ? bit_length(area) : 0;
    const u32 colour_shift = 7 + area_bits;
    const s128 colour_reciprocal = det != 0 ? (s128{1} << colour_shift) / area : 0;
    for (u32 channel = 0; channel < 5; ++channel) {
        GsShading::Channel& c = shading.channels[channel];
        const s64 a = v0.values[channel];
        const s64 b = v1.values[channel];
        const s64 d = v2.values[channel];
        // Held to a byte and no closer: where the stepping runs a little past the vertices'
        // own values a PS2 gives what it comes to, one below the smallest or above the largest
        // (experiments/2026-12-02/gouraud/clamp.py: all 885 such pixels of the ramp suites).
        c.lowest = 0;
        c.highest = 255;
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
        // The anchor's two products, each cut toward zero to a 1/1024th, 16 of these: across,
        // from the vertex to the anchor's column; down, from the vertex to the anchor row that
        // is its own row of pixels or the next. Rows beyond that add whole steps.
        const s128 across =
            toward_zero(gx_block * (s128{shading.start + 2} * 16 - left.x), 16) * 16;
        const s32 own_row = floor_div(left.y, 16);
        const s32 near_row = own_row + (((own_row & 1) != 0) != (shading.bottom_row != 0) ? 1 : 0);
        const s128 down = toward_zero(gy_block * (s128{near_row} * 16 - left.y), 16) * 16;
        c.base = static_cast<s64>((s128{left.values[channel]} << GsShading::fraction_bits) +
                                  across + down - gy_block * 16 * near_row);
    }

    // Depth, by its own rule (GsShading::Depth), from the possibly mirrored vertices.
    GsShading::Depth& depth = shading.depth;
    const s64 z0 = primitive.vertices[0].z;
    const s64 z1 = primitive.vertices[1].z;
    const s64 z2 = primitive.vertices[2].z;
    const s64 z_left = primitive.vertices[left_index].z;
    // Held to 32 bits and no closer, as colour is to a byte: the z- ramp suites.
    depth.lowest = 0;
    depth.highest = 0xFFFFFFFFll;
    depth.base = z_left << GsShading::fraction_bits;
    if (det != 0) {
        // Differences in Z are taken from the third vertex, the one that sets the triangle
        // drawing. With both under 2^16 in size, their combination with the edges goes through
        // the reciprocal U and V use, in one product. Otherwise the halves of the differences'
        // sizes, upper and lower, each combine with the edges, and each combination goes through
        // a reciprocal of 32 significant bits (depth_reciprocal). Every product is cut toward zero
        // to 10 bits: the chain's step (experiments/models/depth-products.py, and gs-probe's
        // z-step-ramps and z-two-edge-ramps).
        const s64 zs[3] = {z0, z1, z2};
        constexpr u32 o = 2;
        constexpr u32 p = 0;
        constexpr u32 q = 1;
        const s64 across_p = s64{corners[p].x} - corners[o].x;
        const s64 across_q = s64{corners[q].x} - corners[o].x;
        const s64 down_p = s64{corners[p].y} - corners[o].y;
        const s64 down_q = s64{corners[q].y} - corners[o].y;
        const s128 turn = s128{across_p} * down_q - s128{across_q} * down_p; // det, or minus it
        const s128 way = turn < 0 ? -1 : 1;
        const s64 dp = zs[p] - zs[o];
        const s64 dq = zs[q] - zs[o];
        const s64 size_p = dp < 0 ? -dp : dp;
        const s64 size_q = dq < 0 ? -dq : dq;
        s128 gx_chain = 0; // In 1/1024ths a pixel
        s128 gy_chain = 0;
        if (size_p < 0x10000 && size_q < 0x10000) {
            const s128 scale = 16384 * way;
            const u64 size = static_cast<u64>(area);
            gx_chain = through_reciprocal((s128{dp} * down_q - s128{dq} * down_p) * scale, size);
            gy_chain =
                through_reciprocal((s128{dq} * across_p - s128{dp} * across_q) * scale, size);
        } else {
            const u32 shift = 31 + area_bits;
            const s128 whole = s128{1} << shift;
            const s128 scale =
                s128{reciprocal_for_depth(static_cast<u64>(area))} * 16384 * way; // (above)
            // Halves of the differences' sizes, with their signs put back.
            const s64 hp = (size_p & ~s64{0xFFFF}) * (dp < 0 ? -1 : 1);
            const s64 hq = (size_q & ~s64{0xFFFF}) * (dq < 0 ? -1 : 1);
            const s64 lp = (size_p & 0xFFFF) * (dp < 0 ? -1 : 1);
            const s64 lq = (size_q & 0xFFFF) * (dq < 0 ? -1 : 1);
            gx_chain = toward_zero((s128{hp} * down_q - s128{hq} * down_p) * scale, whole) +
                       toward_zero((s128{lp} * down_q - s128{lq} * down_p) * scale, whole);
            gy_chain = toward_zero((s128{hq} * across_p - s128{hp} * across_q) * scale, whole) +
                       toward_zero((s128{lq} * across_p - s128{lp} * across_q) * scale, whole);
        }
        // The steps inside a group come from the chain's step cut toward zero to 6 bits.
        const s128 fine = toward_zero(gx_chain, 16); // In 1/64ths
        const s128 down = floor_divide(fine, 4);     // In 1/16ths
        const s128 up = -floor_divide(-fine, 4);
        const s128 twice_up = -floor_divide(-2 * fine, 4);
        const s128 row = toward_zero(gy_chain, 64);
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

    // U and V, by their own rule (GsShading::Coordinate), through the same reciprocal; then S
    // and T, which step the same way with their gradients cut elsewhere.
    const s32 exponent =
        stq_exponent(primitive.vertices[0], primitive.vertices[1], primitive.vertices[2]);
    for (u32 which = 0; which < 5; ++which) {
        GsShading::Coordinate& coordinate = shading.coordinates[which];
        const auto value_of = [which, exponent](const GsVertex& vertex) {
            switch (which) {
            case 0: return s64{vertex.u};
            case 1: return s64{vertex.v};
            case 2: return scaled_coordinate(vertex.s, exponent, vertex.q);
            case 3: return scaled_coordinate(vertex.t, exponent, vertex.q);
            default: return scaled_coordinate(vertex.q, exponent, vertex.q);
            }
        };
        const s64 a = value_of(primitive.vertices[0]);
        const s64 b = value_of(primitive.vertices[1]);
        const s64 e = value_of(primitive.vertices[2]);
        const s64 from = value_of(primitive.vertices[left_index]);
        constexpr unsigned bits = GsShading::Coordinate::fraction_bits;
        // U, V, S, T and Q aren't held to the vertices' own, as colour isn't: a PS2 gives
        // what the stepping comes to (bilinear-uv, bilinear-random-texels-2, and 149 pixels of
        // game-primitives, 61 of them by Q alone).
        constexpr s64 unheld = s64{1} << 40;
        coordinate.lowest = -unheld;
        coordinate.highest = unheld;
        coordinate.base = from << bits;
        coordinate.step_x = 0;
        coordinate.step_y = 0;
        if (det == 0) {
            continue;
        }
        const s128 nx = s128{b - a} * (s64{v2.y} - v0.y) - s128{e - a} * (s64{v1.y} - v0.y);
        const s128 ny = s128{e - a} * (s64{v1.x} - v0.x) - s128{b - a} * (s64{v2.x} - v0.x);
        if (which < 2) {
            // Per pixel, cut toward zero to 11 bits below the point, in 2^-11 sixteenths.
            const s128 gx = through_reciprocal(nx * sign * (16 * 2048), static_cast<u64>(area));
            const s128 gy = through_reciprocal(ny * sign * (16 * 2048), static_cast<u64>(area));
            // In 2^-15: a 2^-11 per pixel is 16 per pixel, and the vertex is in sixteenths.
            coordinate.step_x = static_cast<s64>(gx * 16);
            coordinate.step_y = static_cast<s64>(gy * 16);
            coordinate.base = static_cast<s64>((s128{from} << bits) - gx * left.x - gy * left.y);
        } else {
            // For a sixteenth of a pixel, cut toward zero to 4 of scaled()'s units: half the
            // last bit of the largest value's float for a whole pixel (st_ramps.py, and
            // sprite_st_gradient() below, where it was measured).
            const s128 gx = through_reciprocal(nx * sign, static_cast<u64>(area)) / 4 * 4;
            const s128 gy = through_reciprocal(ny * sign, static_cast<u64>(area)) / 4 * 4;
            coordinate.step_x = static_cast<s64>((gx * 16) << bits);
            coordinate.step_y = static_cast<s64>((gy * 16) << bits);
            coordinate.base = static_cast<s64>((s128{from} - gx * left.x - gy * left.y) << bits);
        }
    }
    return shading;
}

GsShading line_shading_of(const GsPrimitive& primitive) {
    GsShading shading{};
    const GsVertex& a = primitive.vertices[0];
    const GsVertex& b = primitive.vertices[1];
    const s64 dx = s64{b.x} - a.x;
    const s64 dy = s64{b.y} - a.y;
    // A line as long across as down is coloured along its row, though it draws a pixel a row.
    const bool x_major = (dx < 0 ? -dx : dx) >= (dy < 0 ? -dy : dy);
    const s64 along_major = x_major ? dx : dy;
    const s64 length = along_major < 0 ? -along_major : along_major;
    const s64 from[5] = {a.r, a.g, a.b, a.a, a.fog};
    const s64 to[5] = {b.r, b.g, b.b, b.a, b.fog};

    // Along a row, a line drawn leftward is worked out as its mirror image.
    shading.mirrored = x_major && along_major < 0 ? 1 : 0;
    const s32 start_x = shading.mirrored != 0 ? 16 - a.x : a.x;
    shading.start = floor_div(-floor_div(-start_x, 16), 2) * 2;
    // The blocks start from the first pixel the line draws: where it starts inside a pixel's
    // diamond, that pixel, though the line doesn't reach its sample point.
    const s32 near_x = floor_div(a.x + 8, 16);
    if (x_major && GsLine::of(a, b).in_diamond(a.x, a.y, near_x, floor_div(a.y + 8, 16))) {
        shading.start = floor_div(shading.mirrored != 0 ? 1 - near_x : near_x, 2) * 2;
    }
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
        c.lowest = 0; // As a triangle's: a line's colour isn't held to its ends' either
        c.highest = 255;
        // Per pixel in the direction of travel, times 2^shift.
        const s128 scaled = 16 * s128{to[channel] - from[channel]} * reciprocal;
        const s128 block = toward_zero(scaled * 1024, s128{1} << shift); // In 1/1024ths
        const s128 pixel = toward_zero(scaled * 16, s128{1} << shift);   // In 1/16ths
        const s128 value = s128{from[channel]} << GsShading::fraction_bits;
        if (x_major) {
            c.block_x = static_cast<s64>(block * 16);
            c.pixel_x = static_cast<s64>(pixel * 1024);
            c.base = static_cast<s64>(
                value + toward_zero(block * (s128{shading.start + 2} * 16 - start_x), 16) * 16);
        } else {
            // Per row downward: the direction of travel's, negated for a line drawn upward.
            const s128 sign = along_major < 0 ? -1 : 1;
            c.block_y = static_cast<s64>(sign * block * 16);
            c.pixel_y = static_cast<s64>(sign * pixel * 1024);
            // As a triangle's anchor: to the anchor row that is the vertex's own or the next.
            const s32 near_y = floor_div(a.y + 8, 16);
            const bool starts_inside = GsLine::of(a, b).in_diamond(a.x, a.y, near_x, near_y);
            const s32 own_row = starts_inside ? near_y : floor_div(a.y, 16);
            const s32 near_row =
                own_row + (((own_row & 1) != 0) != (shading.bottom_row != 0) ? 1 : 0);
            c.base = static_cast<s64>(
                value + toward_zero(sign * block * (s128{near_row} * 16 - a.y), 16) * 16 -
                sign * block * 16 * near_row);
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

s32 stq_exponent(const GsVertex& a) {
    return common_exponent(a.s, a.t, a.q);
}

s32 stq_exponent(const GsVertex& a, const GsVertex& b) {
    return std::max(stq_exponent(a), stq_exponent(b));
}

s32 stq_exponent(const GsVertex& a, const GsVertex& b, const GsVertex& c) {
    return std::max({stq_exponent(a), stq_exponent(b), stq_exponent(c)});
}

s32 sprite_stq_exponent(const GsVertex& a, const GsVertex& b) {
    // The first vertex's Q counts toward the exponent, though nothing is divided by it.
    return std::max(common_exponent(a.s, a.t, a.q), common_exponent(b.s, b.t, b.q));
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

s64 scaled_coordinate(u32 float_bits, s32 exponent, u32 q_bits) {
    const s64 value = scaled(float_bits, exponent);
    constexpr s64 kept = ~s64{0xFFFF}; // The first bit is bit 30, so 15 bits end at bit 16
    return ((q_bits >> 31) != 0 ? -value : value) & kept;
}

// The GS's table behind 1/Q, read off a PS2 (experiments/models/q-lines.py): for each 1/128 of
// Q's mantissa from 1 to 2, a line that 2^16 over the mantissa is taken from. Each entry is the
// line's start in 17 bits, in halves, above its fall over the entry's width in 8 bits, also in
// halves. Neither is quite the exact reciprocal's: the starts sit up to 2 halves above it, and
// the last entry's fall of 64 takes its line to 32768 exactly.
constexpr std::array<u32, 128> reciprocal_lines = {
    0x20001FE, 0x1FC08FA, 0x1F81FF6, 0x1F448F3, 0x1F07CEF, 0x1ECC0EB, 0x1E914E8, 0x1E573E4,
    0x1E1E2E1, 0x1DE5EDE, 0x1DAE7DB, 0x1D77DD8, 0x1D41DD4, 0x1D0CBD1, 0x1CD87CF, 0x1CA4CCC,
    0x1C71DC9, 0x1C3F9C6, 0x1C0E2C4, 0x1BDD3C1, 0x1BACFBE, 0x1B7D8BC, 0x1B4E8B9, 0x1B204B7,
    0x1AF28B4, 0x1AC57B2, 0x1A990B0, 0x1A6D0AD, 0x1A41AAB, 0x1A16EA9, 0x19EC9A7, 0x19C2EA5,
    0x1999BA3, 0x1970FA1, 0x1948C9F, 0x192109D, 0x18F9D9B, 0x18D3199, 0x18ACC97, 0x1887096,
    0x1861A94, 0x183CA92, 0x1818290, 0x17F428F, 0x17D078D, 0x17AD28B, 0x178A68A, 0x1767E88,
    0x1745F87, 0x1724385, 0x1703084, 0x16E2082, 0x16C1881, 0x16A147F, 0x168177E, 0x166217D,
    0x1642D7B, 0x162417A, 0x1605A79, 0x15E7677, 0x15C9976, 0x15AC275, 0x158EF74, 0x1571F72,
    0x1555671, 0x1539170, 0x151D26F, 0x150166E, 0x14E606D, 0x14CAD6C, 0x14AFD6A, 0x1495469,
    0x147AE68, 0x1460D67, 0x1447066, 0x142D765, 0x1414264, 0x13FB063, 0x13E2362, 0x13C9A61,
    0x13B1460, 0x1399460, 0x138155F, 0x1369A5E, 0x135235D, 0x133AF5C, 0x1323F5B, 0x130D25A,
    0x12F6A5A, 0x12E0459, 0x12CA158, 0x12B4157, 0x129E556, 0x1288B55, 0x1273755, 0x125E354,
    0x1249353, 0x1234552, 0x121FD52, 0x120B551, 0x11F7150, 0x11E3150, 0x11CF14F, 0x11BB54E,
    0x11A7D4E, 0x119464D, 0x118124C, 0x116E24C, 0x115B34B, 0x114864A, 0x1135E4A, 0x1123649,
    0x1111349, 0x10FF048, 0x10ED047, 0x10DB347, 0x10C9846, 0x10B8046, 0x10A6945, 0x1095645,
    0x1084344, 0x1073343, 0x1062643, 0x1051A42, 0x1041242, 0x1030A41, 0x1020541, 0x1010140};

// 2^16 over the mantissa of `value`, a positive number under 2^31, and how far its first bit is
// below bit 30: its top 16 bits choose a line by 7 of them and a place along it by the last 8.
// A value at a vertex has 15 bits, so there the last is clear.
struct MantissaReciprocal {
    s64 value;
    s32 shift;
};

MantissaReciprocal reciprocal_of(s64 value) {
    const s32 top = static_cast<s32>(std::bit_width(static_cast<u64>(value)));
    const s64 mantissa = top >= 16 ? value >> (top - 16) : value << (16 - top);
    const u32 line = reciprocal_lines[static_cast<std::size_t>((mantissa >> 8) & 127)];
    const s64 start = line >> 8;
    const s64 fall = line & 0xFF;
    return {(start * 64 - fall * (mantissa & 255) - 1) >> 7, 31 - top};
}

// floor(s / q * 2^(size_log2 + 4)) as the GS works it out, for S and Q held at one exponent:
// S times the reciprocal of Q, rounded down. Between vertices each is held to 17 bits from the
// exponent's first, two more than at a vertex; the product takes the top 15 of S's own, and the
// reciprocal the top 16 of Q's own (stq_grid.py, q-lines.py, q-gradient.py).
s32 texel_coordinate(s64 s, s64 q, u32 size_log2) {
    const bool negative = (s < 0) != (q < 0);
    constexpr s32 held = 14; // The last of the 17 bits each is held to
    const s64 divisor = (q < 0 ? -q : q) >> held << held;
    if (divisor == 0) {
        // Nothing is left of Q, or it was zero: S's sign alone says which end of the range
        // (experiments/models/zero-q.py).
        return s == 0 ? 0 : negative ? -coordinate_past_range : coordinate_past_range;
    }
    // A negative S is cut down to its 17 bits, as two's complement is; its size's 15 toward zero.
    s64 size = s < 0 ? -(s >> held) : s >> held;
    const s32 width = static_cast<s32>(std::bit_width(static_cast<u64>(size)));
    if (width > 15) {
        size = size >> (width - 15) << (width - 15);
    }
    const MantissaReciprocal reciprocal = reciprocal_of(divisor);
    const s64 product = size * reciprocal.value; // Under 2^34
    const s32 down = 32 - reciprocal.shift - static_cast<s32>(size_log2) - 4;
    s64 result = 0;
    if (down >= 0) {
        result = negative ? -(product >> down) : product >> down;
    } else if (down > -24) {
        result = negative ? -(product << -down) : product << -down;
    } else {
        result = product == 0 ? 0 : (negative ? -coordinate_past_range : coordinate_past_range);
    }
    return static_cast<s32>(std::clamp<s64>(result, -coordinate_past_range, coordinate_past_range));
}

// What the level of detail falls by across an octave of Q, in sixteenths of a level, for each
// 1/128 of Q's mantissa: one byte for each L, L of 0 lowest. Read off a PS2, each at 64 values
// of K and four exponents of Q (experiments/models/lod_grid.py, lod_k.py). L of 3's is
// 128 log2 of the mantissa, to the nearest; L of 2's is half that, rounded up; L of 1's and 0's
// are near a quarter and an eighth, by no rule found, and both dip at entry 115.
constexpr std::array<u32, 128> lod_steps = {
    0x00000000, 0x01010000, 0x03020100, 0x04020100, 0x06030201, 0x07040201, 0x08040201, 0x0A050201,
    0x0B060301, 0x0D070302, 0x0E070402, 0x0F080402, 0x11090402, 0x12090402, 0x130A0502, 0x140A0502,
    0x160B0603, 0x170C0603, 0x180C0603, 0x1A0D0603, 0x1B0E0703, 0x1C0E0703, 0x1D0F0703, 0x1F100804,
    0x20100804, 0x21110804, 0x22110904, 0x23120904, 0x25130905, 0x26130905, 0x27140A05, 0x28140A05,
    0x29150A05, 0x2A150A05, 0x2C160B05, 0x2D170B05, 0x2E170C06, 0x2F180C06, 0x30180C06, 0x31190C06,
    0x32190D06, 0x331A0D06, 0x341A0D06, 0x351B0D06, 0x371C0E07, 0x381C0E07, 0x391D0E07, 0x3A1D0E07,
    0x3B1E0F07, 0x3C1E0F07, 0x3D1F0F07, 0x3E1F0F07, 0x3F201008, 0x40201008, 0x41211008, 0x42211008,
    0x43221108, 0x44221108, 0x45231108, 0x46231108, 0x47241209, 0x48241209, 0x49251209, 0x4A251209,
    0x4B261309, 0x4C261309, 0x4D271309, 0x4E271309, 0x4F28140A, 0x5028140A, 0x5129140A, 0x5129140A,
    0x5229150A, 0x532A150A, 0x542A150A, 0x552B150A, 0x562B160B, 0x572C160B, 0x582C160B, 0x592D160B,
    0x5A2D170B, 0x5B2E170B, 0x5B2E170B, 0x5C2E170B, 0x5D2F170C, 0x5E2F170C, 0x5F30180C, 0x6030180C,
    0x6131180C, 0x6131180C, 0x6231190C, 0x6332190C, 0x6432190D, 0x6533190D, 0x66331A0D, 0x67341A0D,
    0x67341A0D, 0x68341A0D, 0x69351A0D, 0x6A351A0D, 0x6B361B0D, 0x6B361B0D, 0x6C361B0D, 0x6D371B0D,
    0x6E371C0E, 0x6F381C0E, 0x6F381C0E, 0x70381C0E, 0x71391C0E, 0x72391C0E, 0x733A1D0E, 0x733A1D0E,
    0x743A1D0F, 0x753B1D0F, 0x763B1E0F, 0x763B1D0E, 0x773C1E0F, 0x783C1E0F, 0x793D1E0F, 0x793D1E0F,
    0x7A3D1F0F, 0x7B3E1F0F, 0x7C3E1F0F, 0x7C3E1F0F, 0x7D3F1F10, 0x7E3F1F10, 0x7F402010, 0x7F402010};

s32 level_of_detail(s64 q, s32 q_exponent, u32 l, s32 k, bool fixed) {
    if (fixed) {
        return k;
    }
    const u64 magnitude = static_cast<u64>(q < 0 ? -q : q);
    if (magnitude == 0) {
        return 1 << 20; // As small as Q gets: the smallest level there is
    }
    // K less 2^L levels for each doubling of Q, less the step for the top 7 bits of its mantissa.
    const s32 top = highest_bit(magnitude);
    const u64 mantissa = top >= 7 ? magnitude >> (top - 7) : magnitude << (7 - top);
    const s64 step = (lod_steps[mantissa & 127] >> (8 * l)) & 0xFF;
    const s64 octaves = s64{top} + q_exponent - 30;
    const s64 sixteenths = s64{k} - octaves * (s64{16} << l) - step;
    return static_cast<s32>(std::clamp<s64>(sixteenths, -(1 << 20), 1 << 20));
}

s64 along(s64 from, s64 to, s64 start, s64 end, s64 position) {
    if (end == start) {
        return from;
    }
    return from + floor_divide_64((to - from) * (position - start), end - start);
}

s64 sprite_gradient(s64 from, s64 to, s64 start, s64 end) {
    if (end == start) {
        return 0;
    }
    const s64 span = end - start;
    return static_cast<s64>(through_reciprocal(s128{to - from} * (span < 0 ? -32768 : 32768),
                                               static_cast<u64>(span < 0 ? -span : span)));
}

s64 sprite_along(s64 from, s64 to, s64 start, s64 end, s64 position) {
    const s128 gradient = sprite_gradient(from, to, start, end);
    return from + static_cast<s64>(floor_divide(gradient * (position - start), s128{1} << 15));
}

s64 sprite_st_gradient(s64 from, s64 to, s64 start, s64 end) {
    if (end == start) {
        return 0;
    }
    const s64 span = end - start;
    const s128 gradient = through_reciprocal(s128{to - from} * (span < 0 ? -1 : 1),
                                             static_cast<u64>(span < 0 ? -span : span));
    return static_cast<s64>(gradient / 4 * 4); // Toward zero
}

s64 sprite_st_along(s64 from, s64 to, s64 start, s64 end, s64 position) {
    return from + sprite_st_gradient(from, to, start, end) * (position - start);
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
