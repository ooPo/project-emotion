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

// How far along a line's minor axis step `step` of `steps` is, for a line `distance` pixels long
// on that axis: distance * step / steps, rounded to nearest with halves away from zero.
inline s32 line_offset(s32 distance, s32 step, s32 steps) {
    const s64 product = s64{distance} * step;
    const s64 magnitude = (2 * (product < 0 ? -product : product) + steps) / (2 * s64{steps});
    return static_cast<s32>(product < 0 ? -magnitude : magnitude);
}

// How many pixels a primitive covers.
u64 covered_pixels(const GsPrimitive& primitive);
