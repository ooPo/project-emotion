#include "gs/interpolation.h"

#include <algorithm>

namespace {

__extension__ typedef __int128 s128;

// Rounds a quotient down, for a positive divisor.
s128 floor_divide(s128 dividend, s128 divisor) {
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

    // In sixteenths of a pixel: value(X, Y) = a + (nx (X - xa) + ny (Y - ya)) / det.
    s128 det =
        s128{s64{vb.x} - va.x} * (s64{vc.y} - va.y) - s128{s64{vc.x} - va.x} * (s64{vb.y} - va.y);
    s128 nx = s128{b - a} * (s64{vc.y} - va.y) - s128{c - a} * (s64{vb.y} - va.y);
    s128 ny = s128{c - a} * (s64{vb.x} - va.x) - s128{b - a} * (s64{vc.x} - va.x);
    if (det < 0) {
        det = -det;
        nx = -nx;
        ny = -ny;
    }

    GsPlane plane{};
    plane.origin_x = x;
    plane.origin_y = y;
    plane.lowest = std::min({a, b, c});
    plane.highest = std::max({a, b, c});
    if (det == 0) {
        plane.origin = a << GsPlane::fraction_bits;
        return plane;
    }

    constexpr s128 one = s128{1} << GsPlane::fraction_bits;
    const s128 at_origin = s128{a} * det + nx * (s128{x} * 16 - va.x) + ny * (s128{y} * 16 - va.y);
    plane.origin = held_to(floor_divide(at_origin * one, det), s128{1} << 50);
    plane.step_x = held_to(floor_divide(nx * 16 * one, det), GsPlane::steepest);
    plane.step_y = held_to(floor_divide(ny * 16 * one, det), GsPlane::steepest);
    return plane;
}
