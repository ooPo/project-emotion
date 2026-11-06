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
    const s32 top = highest_bit(magnitude);
    const u64 fraction = top >= 4 ? (magnitude >> (top - 4)) & 15 : (magnitude << (4 - top)) & 15;
    const s64 log2_q = s64{top + q_exponent - 30} * 16 + static_cast<s64>(fraction);
    return static_cast<s32>(std::clamp<s64>(k - (log2_q << l), -(1 << 20), 1 << 20));
}

s64 along(s64 from, s64 to, s64 start, s64 end, s64 position) {
    if (end == start) {
        return from;
    }
    return from + floor_divide_64((to - from) * (position - start), end - start);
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
