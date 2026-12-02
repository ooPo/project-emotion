#pragma once

#include "common/types.h"
#include "gs/coverage.h"
#include "gs/gs_renderer.h"

#include <algorithm>

// How a triangle's values vary across it, in integers, so that every renderer gives the same
// result on any host: the CPU's and the GPU's shaders evaluate these same numbers.
//
// A small triangle, whose doubled area is at most 2^29 square sixteenths, gives each pixel the
// exact value of the plane through its vertices, rounded down: A + (w1 (B - A) + w2 (C - A)) /
// area, where w1 and w2 are how far inside the pixel is from the edges facing the second and
// third vertices. Those weights are at most the area, so this fits in 64 bits.
//
// A larger one keeps its plane in 64-bit fixed point with `fraction_bits` below the point: its
// value at an origin pixel, and how much it changes from one pixel to the next across and down.
// A pixel's value is that, rounded down. Within 2048 pixels of the origin, the error is less
// than 1/32, and the area keeps each step below 2^40, so nothing overflows.
//
// A small triangle's value that lands exactly on a whole number, away from its first vertex,
// falls just short of it, as gs-probe's st-ramps show S doing on a PS2, where the gradient comes
// through a truncated reciprocal: every pixel of them matches so.
//
// Either way, a value is kept within the range of the vertices' values, which rounding could
// otherwise step just past. The GS itself works values out differently, in blocks of 8 by 2
// pixels: for Gouraud colour, fog and Z, GsShading below does as it does; texture coordinates
// still use these planes until they're measured too.
struct GsPlane {
    static constexpr unsigned fraction_bits = 16;
    static constexpr s64 largest_exact_area = s64{1} << 29;

    bool exact;
    // For a large triangle:
    s64 origin; // At pixel (origin_x, origin_y), with fraction_bits below the point
    s64 step_x; // From one pixel to the next on a row
    s64 step_y; // From one row to the next
    s32 origin_x;
    s32 origin_y;
    // For a small one: the first vertex's value, the others' differences from it, the doubled
    // area, and the edges facing the second and third vertices, as from x, from y, to x, to y.
    s64 first;
    s64 second_difference;
    s64 third_difference;
    s64 area;
    s32 second_edge[4];
    s32 third_edge[4];

    s64 lowest; // The vertices' smallest value and largest
    s64 highest;

    s64 at(s32 x, s32 y) const {
        s64 value = 0;
        if (exact) {
            const s64 w2 = edge_at(second_edge, x, y);
            const s64 w3 = edge_at(third_edge, x, y);
            const s64 offset = w2 * second_difference + w3 * third_difference;
            value = first + (offset > 0 ? (offset - 1) / area : -((-offset + area - 1) / area));
        } else {
            value = (origin + step_x * (s64{x} - origin_x) + step_y * (s64{y} - origin_y)) >>
                    fraction_bits;
        }
        return std::clamp<s64>(value, lowest, highest);
    }

    static s64 edge_at(const s32 (&edge)[4], s32 x, s32 y) {
        return (s64{edge[2]} - edge[0]) * (s64{y} * 16 - edge[1]) -
               (s64{edge[3]} - edge[1]) * (s64{x} * 16 - edge[0]);
    }

    // at() for one pixel of a row after another, from (x, y) rightward, with one division for
    // the row rather than one a pixel.
    class Row {
    public:
        Row(const GsPlane& plane, s32 x, s32 y) : plane_{&plane} {
            if (plane.exact) {
                const s64 offset =
                    GsPlane::edge_at(plane.second_edge, x, y) * plane.second_difference +
                    GsPlane::edge_at(plane.third_edge, x, y) * plane.third_difference;
                // Each step right, an edge's function falls by its rise, in sixteenths.
                const s64 step =
                    -(s64{plane.second_edge[3]} - plane.second_edge[1]) * 16 *
                        plane.second_difference -
                    (s64{plane.third_edge[3]} - plane.third_edge[1]) * 16 * plane.third_difference;
                quotient_ = floor_quotient(offset, plane.area);
                remainder_ = offset - quotient_ * plane.area;
                whole_step_ = floor_quotient(step, plane.area);
                part_step_ = step - whole_step_ * plane.area;
            } else {
                accumulator_ = plane.origin + plane.step_x * (s64{x} - plane.origin_x) +
                               plane.step_y * (s64{y} - plane.origin_y);
            }
        }

        s64 value() const {
            const s64 value = plane_->exact ? plane_->first + quotient_ -
                                                  (remainder_ == 0 && quotient_ > 0 ? 1 : 0)
                                            : accumulator_ >> fraction_bits;
            return std::clamp<s64>(value, plane_->lowest, plane_->highest);
        }

        void step() {
            if (plane_->exact) {
                quotient_ += whole_step_;
                remainder_ += part_step_;
                if (remainder_ >= plane_->area) {
                    remainder_ -= plane_->area;
                    ++quotient_;
                }
            } else {
                accumulator_ += plane_->step_x;
            }
        }

    private:
        static s64 floor_quotient(s64 dividend, s64 divisor) {
            return dividend >= 0 ? dividend / divisor : -((-dividend + divisor - 1) / divisor);
        }

        const GsPlane* plane_;
        s64 quotient_ = 0;
        s64 remainder_ = 0;
        s64 whole_step_ = 0;
        s64 part_step_ = 0;
        s64 accumulator_ = 0;
    };
};

// The plane through the primitive's three vertices, taking `a`, `b` and `c` as their values in the
// order they were sent, with its origin at pixel (x, y).
GsPlane plane_of(const GsPrimitive& primitive, s64 a, s64 b, s64 c, s32 x, s32 y);

// How a Gouraud triangle's colour and fog vary across it, as a PS2 does it, measured with the
// suites in scripts/gs-probe and written up in docs/hardware/gs-hardware.md ("Gouraud colour"):
// exact for colour ramps of every shape measured, 95% of random triangles' colour where the exact
// plane gets 81%, and fog likewise (94% of the fog suite's values, against 92%).
//
// The GS works across a triangle from its long edge, the one from its top vertex to its bottom
// one. When the middle vertex is left of that edge, everything below is worked out on the
// triangle's mirror image, pixel x as 1 - x. Pixels go in blocks 8 wide and 2 tall: rows in
// pairs from an even row, and along every pair from `start`, the top vertex's x up to a whole
// pixel (mirrored, the next whole pixel above, even from a whole one) and then down to an even
// one. Gradients come through a reciprocal of the doubled area
// with 8 significant bits, truncated, so they fall a little short of the exact ones. Each
// block's value is anchored at its third pixel, worked out from the leftmost vertex with the
// gradients cut to 10 bits below the point, on the pair's top row when that vertex is the top
// one and on its bottom row otherwise; blocks along a pair step by 8 of those. Inside a block,
// pixels step from the anchor by the gradients cut to 4 bits. A value is rounded down and kept
// within the vertices' range. On a textured or fogged triangle the blocks are 4 wide, anchored
// at their third pixel all the same (experiments/models/fog-blocks.py): the GS draws 8 such
// pixels a cycle where it draws 16 plain ones.
//
// Everything is an integer with `fraction_bits` below the point, so every renderer gives the
// same values: the GPU's shader evaluates these same numbers.
struct GsShading {
    static constexpr unsigned fraction_bits = 14;

    struct Channel {
        s64 base;    // The anchor of the pair at row 0, before the row's part
        s64 above;   // Added for an anchor row above the leftmost vertex: see `left_y`
        s64 block_x; // Per pixel between blocks: the gradient cut to 10 bits
        s64 block_y; // Per row between anchors
        s64 pixel_x; // Per pixel inside a block: the gradient cut to 4 bits
        s64 pixel_y; // Per row inside a block
        s64 lowest;  // What the value is held to: a byte, and not the vertices' own values
        s64 highest;
    };

    // Depth, measured with gs-probe's depth suites (scripts/gs-depth) and on the console ramp by
    // ramp (docs/hardware/gs-hardware.md, "Depth"): the same geometry, but pixels in groups of 4
    // from `start`, each anchored at its third on a chain. The chain's step is the gradient cut
    // toward zero to 10 bits: of Z differences taken from the third vertex, in one
    // product through the reciprocal U and V use when both are under 2^16, and otherwise in two,
    // the differences' upper halves and their lower, each through a reciprocal of 32
    // significant bits and each cut. From the anchor, the gradient cut toward zero to 6 bits is
    // what steps: the fourth pixel on by it cut down to 4 bits, the second back by it cut up, and
    // the first back by twice it cut up (so 1/64 to 3/64 over a sixteenth don't round up). The
    // other row of a pair steps by the vertical gradient cut toward zero to 4 bits. In 2^-14 too.
    struct Depth {
        s64 base;     // The chain at pixel `start` of row 0
        s64 chain_x;  // Per pixel along the chain
        s64 chain_y;  // Per row
        s64 steps[4]; // From the anchor, by position in the group
        s64 row;      // To the other row of a pair
        s64 lowest;
        s64 highest;
    };

    // U and V on a triangle, measured with gs-probe's uv-ramps: through the reciprocal of the
    // doubled area that sprites take of their width (sprite_along() below), the gradients cut
    // toward zero to 11 bits below the point, in sixteenths of a texel, and a plain plane from the
    // leftmost vertex of the possibly mirrored triangle, without blocks. In 2^-15 sixteenths of a
    // texel.
    struct Coordinate {
        static constexpr unsigned fraction_bits = 15;
        s64 base;   // At column 0, row 0
        s64 step_x; // Per column of the possibly mirrored pixels
        s64 step_y; // Per row
        s64 lowest;
        s64 highest;
    };

    s32 start;       // Where blocks start along a pair, in the possibly mirrored pixels
    s32 mirrored;    // The middle vertex is left of the long edge
    s32 bottom_row;  // Anchors are on a pair's bottom row
    s32 block_shift; // Blocks are 8 pixels wide (3), or 4 (2) on a textured or fogged triangle
    // The leftmost vertex's y in sixteenths. The anchor's two products, the 10-bit gradients
    // times the distances from that vertex, are each cut to 10 bits: across, toward zero; down,
    // away from zero when the vertex is on an even row of pixels and toward zero on an odd one
    // (experiments/2026-12-02/gouraud). Which way that is turns over at the vertex's row,
    // so a channel's `base` is for anchor rows below it and `above` puts right the rest.
    s32 left_y;
    s32 unused;
    Channel channels[5]; // Red, green, blue, alpha and fog
    Depth depth;
    Coordinate coordinates[5]; // U and V, then S, T and Q as scaled_coordinate() has them

    s64 at(u32 channel, s32 x, s32 y) const {
        const Channel& c = channels[channel];
        const s32 column = mirrored != 0 ? 1 - x : x;
        const s32 row = (y & ~1) + bottom_row;
        const s32 from_start = column - start;
        // Rounding down, for pixels left of `start` too
        const s64 block = from_start >> block_shift;
        const s64 inside = from_start & ((1 << block_shift) - 1);
        const s64 value = c.base + (row * 16 < left_y ? c.above : 0) + c.block_y * row +
                          (block << block_shift) * c.block_x + (inside - 2) * c.pixel_x +
                          s64{y - row} * c.pixel_y;
        return std::clamp<s64>(value >> fraction_bits, c.lowest, c.highest);
    }

    // Z, as at() gives colour: 98.3% of gs-probe's random triangles where the exact plane gets
    // 96.7%, every pixel of most of its depth ramps, and half the exact plane's misses across
    // Z32's whole range.
    s64 depth_at(s32 x, s32 y) const {
        const s32 column = mirrored != 0 ? 1 - x : x;
        const s32 row = (y & ~1) + bottom_row;
        const s32 from_start = column - start;
        const s32 position = from_start & 3;
        const s64 anchor = s64{from_start - position + 2};
        const s64 value = depth.base + depth.chain_x * anchor + depth.chain_y * row +
                          depth.steps[position] + s64{y - row} * depth.row;
        return std::clamp<s64>(value >> fraction_bits, depth.lowest, depth.highest);
    }

    // The Q a pixel's level of detail comes from: a PS2 works the level out once for each 4
    // pixels by 2 rows, the blocks colour and depth go in, from Q at one pixel of the block that
    // the triangle draws. That's the block's second pixel on its upper row where it's drawn.
    // Where it isn't, the column is the nearest to the second that the triangle draws in either
    // row, and the row is the lower one if the upper isn't drawn there
    // (experiments/models/lod_ramps.py, lod_edges.py). `upper` and `lower` are what the triangle
    // draws of the pixel's pair of rows.
    s64 level_of_detail_q_at(s32 x, s32 y, GsSpan upper, GsSpan lower) const {
        const Coordinate& c = coordinates[4];
        const s32 column = mirrored != 0 ? 1 - x : x;
        const s32 first = start + ((column - start) & ~3);
        // The block's four pixels run from `low`; mirrored, its second column is its third pixel.
        const s32 low = mirrored != 0 ? 1 - (first + 3) : first;
        s32 at = mirrored != 0 ? low + 2 : low + 1;
        s32 leftmost = low + 4;
        s32 rightmost = low - 1;
        for (const GsSpan& span : {upper, lower}) {
            if (!span.empty() && span.first <= low + 3 && span.last >= low) {
                leftmost = std::min(leftmost, std::max(span.first, low));
                rightmost = std::max(rightmost, std::min(span.last, low + 3));
            }
        }
        s32 row = y & ~1;
        if (leftmost <= rightmost) {
            at = std::clamp(at, leftmost, rightmost);
            if (upper.empty() || at < upper.first || at > upper.last) {
                row += 1;
            }
        }
        const s64 value = c.base + c.step_x * (mirrored != 0 ? 1 - at : at) + c.step_y * row;
        return std::clamp<s64>(value >> Coordinate::fraction_bits, c.lowest, c.highest);
    }

    // U or V, in sixteenths of a texel: every pixel of uv-ramps and texture-uv. Or S or T.
    s64 coordinate_at(u32 which, s32 x, s32 y) const {
        const Coordinate& c = coordinates[which];
        const s32 column = mirrored != 0 ? 1 - x : x;
        const s64 value = c.base + c.step_x * column + c.step_y * y;
        return std::clamp<s64>(value >> Coordinate::fraction_bits, c.lowest, c.highest);
    }
};

GsShading shading_of(const GsPrimitive& primitive);

// The same for a line, measured with gs-probe's Gouraud line suites: the triangles' rule along
// the line's longer axis, from its first vertex, with the gradient through a reciprocal of its
// length. Along a row, blocks of 8 pixels anchored at their third, from the first vertex's x up
// to a whole pixel and down to an even one; a line drawn leftward is worked out as its mirror
// image. Down a column, pairs of rows anchored at the first in the line's direction.
GsShading line_shading_of(const GsPrimitive& primitive);

// S, T and Q are floats, of any size, so each primitive gives each of them one exponent, the
// largest among its vertices, and holds each vertex's value as an integer of up to 31 bits at
// that scale, `value * 2^(exponent - 30)`. Those integers then vary by planes like any other
// value. PS2 floats have no infinities or denormals: exponent 0 reads as zero.
s32 common_exponent(u32 a, u32 b, u32 c);

// The one exponent a primitive's S, T and Q are all held at: the largest any of them has. A
// sprite takes its Q from its second vertex alone. Measured with a frame of 16,384 small sprites,
// each with its own S and Q (experiments/models/stq_grid.py): a Q of 1.7 keeps 12 of its bits
// beside an S of 8 or more, and 13 beside one of 4.
s32 stq_exponent(const GsVertex& a);
s32 stq_exponent(const GsVertex& a, const GsVertex& b);
s32 stq_exponent(const GsVertex& a, const GsVertex& b, const GsVertex& c);
s32 sprite_stq_exponent(const GsVertex& a, const GsVertex& b);
s64 scaled(u32 float_bits, s32 exponent);

// S, T or Q as the GS holds it at a vertex: scaled(), cut to 15 bits from the first bit of the
// largest of the values it's held with (stq_exponent()). Sprites whose S values were any floats
// came back so (experiments/models/sprite-st-floats.py): 255 of 256, where the whole float fits 3.
// `q_bits` is the vertex's Q, or a sprite's second vertex's: where that's negative the value is
// negated, which leaves Q positive; and the cut is toward minus infinity, as it is in two's
// complement (experiments/models/stq-negative.py: all 16,384 pairs of a grid with every mix of
// signs).
s64 scaled_coordinate(u32 float_bits, s32 exponent, u32 q_bits);

// A texel coordinate, in sixteenths of a texel, from S or T over Q, both between vertices and
// scaled as above, for a texture 2^size_log2 texels across: S times a reciprocal of Q from the
// GS's table, in integers, so it comes out the same on any GPU. A PS2
// holds the coordinate to 16 bits: one of 2,048 texels or more comes back as
// coordinate_past_range, and one of -2,048 or less as -coordinate_past_range, which
// nearest_coordinate() and filter_coordinate() below read as the GS does. So does any S but
// zero over a Q of zero (experiments/models/far-coordinates.py, zero-q.py).
constexpr s32 coordinate_past_range = 1 << 15;
s32 texel_coordinate(s64 s, s64 q, u32 size_log2);

// The coordinate a level's nearest texel is read at, and the one bilinear filtering starts from,
// half a texel back, both in sixteenths of the level's texels. Past the range the first is the
// last texel in it; the second is the range's very end, with no half taken off. Past level 0
// that's a guess: only level 0 is measured.
constexpr s32 nearest_coordinate(s32 coordinate, u32 level) {
    return (coordinate >= coordinate_past_range ? coordinate_past_range - 1 : coordinate) >> level;
}
constexpr s32 filter_coordinate(s32 coordinate, u32 level) {
    if (coordinate >= coordinate_past_range) {
        return (coordinate_past_range - 1) >> level;
    }
    if (coordinate <= -coordinate_past_range) {
        return -(coordinate_past_range >> level);
    }
    return (coordinate >> level) - 8;
}

// The level of detail, in sixteenths of a level, as TEX1 gives it: K, less 2^L levels for each
// doubling of |Q|, less a step the GS has for each 1/128 of Q's mantissa, which is near
// 2^L log2 of it (lod_steps in interpolation.cpp, read off a PS2). K is TEX1's 12-bit field,
// sixteenths already. With LCM set, it's K alone. A triangle passes
// GsShading::level_of_detail_q_at()'s Q (docs/hardware/gs-hardware.md, "Mipmaps").
s32 level_of_detail(s64 q, s32 q_exponent, u32 l, s32 k, bool fixed);

// The value at `position` along a line from `from` at `start` to `to` at `end`, rounded down,
// as sprites and lines use. `position` is between `start` and `end`.
s64 along(s64 from, s64 to, s64 start, s64 end, s64 position);

// U across a sprite and V down it, as a PS2 steps them (docs/hardware/gs-hardware.md, "Texture
// coordinates on sprites"): a gradient for each sixteenth of a pixel, the change times a
// reciprocal of the span, cut toward zero to 15 bits below the point (11 for a pixel), then from
// the first vertex by that gradient, rounded down. The reciprocal is interpolated in a straight
// line from the centre of the span's bucket, the span with everything below its top 9 bits
// replaced by a half: 1/c - (w - c)/c^2, which falls short of 1/w by (w - c)^2/c^3, nothing at
// the centre and most at a bucket's ends. A power of two's is exact. Measured on the console
// with bilinear sprites hundreds of pixels wide (experiments/models/sprite_steps.py); every
// pixel of gs-probe's sprites matches, small and large, nearest and bilinear.
s64 sprite_gradient(s64 from, s64 to, s64 start, s64 end); // Times 2^15
s64 sprite_along(s64 from, s64 to, s64 start, s64 end, s64 position);

// S across a sprite and T down it, as scaled() has them: by the same gradient through the same
// reciprocal, cut toward zero where the larger of the two values' float has half its last bit
// for a whole pixel, which is 4 of scaled()'s units for a sixteenth. Every one of 512 sprites
// asked of the console for it (experiments/models/sprite-st.py), where dividing exactly, as
// this did until 2026-11-28, fitted one in five.
s64 sprite_st_gradient(s64 from, s64 to, s64 start, s64 end);
s64 sprite_st_along(s64 from, s64 to, s64 start, s64 end, s64 position);

// along() from one pixel to the next, by a quotient and a remainder rather than a division
// each time: the same values, rounded down, for `position` at `first` sixteenths and then 16
// further each step.
class GsStepper {
public:
    GsStepper(s64 from, s64 to, s64 start, s64 end, s64 first);

    s64 value() const { return from_ + quotient_; }
    void step() {
        quotient_ += whole_step_;
        remainder_ += part_step_;
        if (remainder_ >= span_) {
            remainder_ -= span_;
            ++quotient_;
        }
    }

private:
    s64 from_;
    s64 span_ = 1;
    s64 quotient_ = 0;
    s64 remainder_ = 0;
    s64 whole_step_ = 0;
    s64 part_step_ = 0;
};
