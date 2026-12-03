#pragma once

#include "common/types.h"
#include "gs/gs_renderer.h"

#include <array>
#include <optional>

// Which pixels a primitive covers, inside the scissor. Every renderer draws by these rules, and
// the GS charges guest time by them, so that how long a draw takes never depends on what drawing
// it found: a renderer on the GPU needn't report back.

// A run of pixels on one row, from `first` to `last`, or none when `first > last`.
struct GsSpan {
    s32 first;
    s32 last;

    bool empty() const { return first > last; }
    u32 size() const { return empty() ? 0 : static_cast<u32>(last - first + 1); }
};

// A triangle's edges, set up once. A pixel is covered when its centre is inside all three edges,
// or on a top or left one.
class GsTriangle {
public:
    // The triangle of a primitive's three vertices, or nothing if it has no area.
    static std::optional<GsTriangle> of(const GsPrimitive& primitive);

    // The rows it could cover, inside the scissor, and the first column it could.
    s32 first_row() const { return first_y_; }
    s32 last_row() const { return last_y_; }
    s32 first_column() const { return first_x_; }

    // The pixels it covers on row `y`.
    GsSpan row(s32 y) const;

    // The same, but nothing for a row the triangle doesn't draw: one above or below it, or
    // outside the scissor.
    GsSpan drawn_row(s32 y) const { return y < first_y_ || y > last_y_ ? GsSpan{0, -1} : row(y); }

    // How far inside each edge pixel `x` of row `y` is, falling by `step(edge)` for each pixel to
    // the right. Edges run from vertex a to b, b to c, and c to a.
    s64 inside(u32 edge, s32 x, s32 y) const;
    s64 step(u32 edge) const { return edges_[edge].step; }

    // a and b are swapped from the primitive's first two when it winds the other way, which
    // `flipped` tells, so that the edges always wind alike. `area` is twice the area, in square
    // sixteenths.
    const GsVertex& a() const { return *edges_[0].from; }
    const GsVertex& b() const { return *edges_[1].from; }
    const GsVertex& c() const { return *edges_[2].from; }
    bool flipped() const { return flipped_; }
    s64 area() const { return area_; }

private:
    struct Edge {
        const GsVertex* from;
        const GsVertex* to;
        s64 step;  // How much the edge function falls for each pixel to the right
        s64 least; // Inside where the function is at least this: 0 on top or left edges, else 1
    };

    std::array<Edge, 3> edges_{};
    s32 first_x_ = 0;
    s32 last_x_ = -1;
    s32 first_y_ = 0;
    s32 last_y_ = -1;
    bool flipped_ = false;
    s64 area_ = 0;
};

// The rectangle of pixels a sprite covers, inside the scissor. Pixels sit at integer positions,
// and the right and bottom edges aren't drawn.
struct GsRectangle {
    GsSpan columns;
    GsSpan rows;
};
GsRectangle sprite_rectangle(const GsPrimitive& primitive);

// The pixels a line covers, as a PS2 draws them, measured with gs-probe's `lines` suites and
// written up in docs/hardware/gs-hardware.md ("Lines"). It draws one pixel at each whole position
// along its longer axis (y when the two are equal), the one nearest the line there, rounding halves
// up. That pixel is drawn if the line reaches that position, or starts inside the pixel's diamond,
// the points within half a pixel of its sample point by |dx| + |dy|; but not if the line ends
// inside it. Of the diamond's edges, those on the far side across the line's longer axis are
// outside it: the lower two for a line longer across than down, the right-hand two otherwise
// (experiments/2026-12-03/line-ends/edges.py: all nine ends the kept suites have on an edge).
struct GsLine {
    bool x_major;
    s32 x0, y0, x1, y1; // The ends, in sixteenths
    s32 first, last;    // The positions along the longer axis worth trying, in pixels

    static GsLine of(const GsVertex& a, const GsVertex& b) {
        GsLine line{};
        line.x0 = a.x, line.y0 = a.y, line.x1 = b.x, line.y1 = b.y;
        const s32 dx = b.x - a.x;
        const s32 dy = b.y - a.y;
        line.x_major = (dx < 0 ? -dx : dx) > (dy < 0 ? -dy : dy);
        const s32 m0 = line.x_major ? a.x : a.y;
        const s32 m1 = line.x_major ? b.x : b.y;
        line.first = (m0 < m1 ? m0 : m1) / 16 - 1;
        line.last = (m0 < m1 ? m1 : m0) / 16 + 1;
        if (m0 == m1) {
            line.last = line.first - 1;
        }
        return line;
    }

    // Whether a vertex, in sixteenths, is inside the diamond of pixel (px, py).
    bool in_diamond(s32 x, s32 y, s32 px, s32 py) const {
        const s32 ax = x - px * 16;
        const s32 ay = y - py * 16;
        const s32 distance = (ax < 0 ? -ax : ax) + (ay < 0 ? -ay : ay);
        return distance < 8 || (distance == 8 && (x_major ? ay : ax) <= 0);
    }

    // The pixel the line draws at position `c` along its longer axis, if it draws one there.
    std::optional<std::array<s32, 2>> pixel(s32 c) const {
        const s64 m0 = x_major ? x0 : y0;
        const s64 n0 = x_major ? y0 : x0;
        const s64 m1 = x_major ? x1 : y1;
        const s64 n1 = x_major ? y1 : x1;
        s64 numerator = n0 * (m1 - m0) + (s64{c} * 16 - m0) * (n1 - n0) + 8 * (m1 - m0);
        s64 denominator = 16 * (m1 - m0);
        if (denominator < 0) {
            numerator = -numerator;
            denominator = -denominator;
        }
        const s64 q = numerator >= 0 ? numerator / denominator
                                     : -((-numerator + denominator - 1) / denominator);
        const s32 px = x_major ? c : static_cast<s32>(q);
        const s32 py = x_major ? static_cast<s32>(q) : c;
        const s64 at = s64{c} * 16;
        const bool reaches = (m0 < m1 ? m0 : m1) <= at && at <= (m0 < m1 ? m1 : m0);
        if ((reaches || in_diamond(x0, y0, px, py)) && !in_diamond(x1, y1, px, py)) {
            return std::array<s32, 2>{px, py};
        }
        return std::nullopt;
    }

    // Sixteenths along the longer axis, for values that run from one end to the other.
    s32 major_start() const { return x_major ? x0 : y0; }
    s32 major_end() const { return x_major ? x1 : y1; }
};

// How many pixels a primitive covers.
u64 covered_pixels(const GsPrimitive& primitive);
