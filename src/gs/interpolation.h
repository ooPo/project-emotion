#pragma once

#include "common/types.h"
#include "gs/gs_renderer.h"

#include <algorithm>

// How a triangle's values vary across it, in integers, so that every renderer gives the same
// result on any host: the CPU's and the GPU's shaders evaluate these same numbers.
//
// A value's plane through the three vertices is worked out exactly once, then kept in 64-bit
// fixed point with `fraction_bits` below the point: its value at an origin pixel, and how much it
// changes from one pixel to the next across and down. A pixel's value is that, rounded down, and
// kept within the range of the vertices' values, which rounding could otherwise step just past.
// Within 2048 pixels of the origin, the error is less than 1/32. A gradient is held to 2^46, which
// only touches slivers thinner than a pixel, so that nothing overflows.
//
// The GS itself works this out differently, in blocks of 8 pixels, in a way not yet known; see
// docs/gs-hardware.md. This agrees with it as closely as the exact plane does.
struct GsPlane {
    static constexpr unsigned fraction_bits = 16;
    static constexpr s64 steepest = s64{1} << 46;

    s64 origin; // At pixel (origin_x, origin_y), with fraction_bits below the point
    s64 step_x; // From one pixel to the next on a row
    s64 step_y; // From one row to the next
    s64 lowest; // The vertices' smallest value and largest
    s64 highest;
    s32 origin_x;
    s32 origin_y;

    s64 at(s32 x, s32 y) const {
        const s64 value = origin + step_x * (s64{x} - origin_x) + step_y * (s64{y} - origin_y);
        return std::clamp<s64>(value >> fraction_bits, lowest, highest);
    }
};

// The plane through the primitive's three vertices, taking `a`, `b` and `c` as their values in the
// order they were sent, with its origin at pixel (x, y).
GsPlane plane_of(const GsPrimitive& primitive, s64 a, s64 b, s64 c, s32 x, s32 y);
