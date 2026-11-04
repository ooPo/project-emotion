#include "gs/coverage.h"

#include "common/bits.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <utility>

namespace {

constexpr s32 subpixels = 16;

struct Scissor {
    s32 x0;
    s32 x1;
    s32 y0;
    s32 y1;
};

Scissor scissor_of(const GsPrimitive& primitive) {
    return {static_cast<s32>(bits(primitive.scissor, 10, 0)),
            static_cast<s32>(bits(primitive.scissor, 26, 16)),
            static_cast<s32>(bits(primitive.scissor, 42, 32)),
            static_cast<s32>(bits(primitive.scissor, 58, 48))};
}

s64 cross(const GsVertex& from, const GsVertex& to, s64 x, s64 y) {
    return (s64{to.x} - from.x) * (y - from.y) - (s64{to.y} - from.y) * (x - from.x);
}

// Rounds a quotient down, for a positive divisor.
s64 floor_divide(s64 dividend, s64 divisor) {
    return dividend >= 0 ? dividend / divisor : -((-dividend + divisor - 1) / divisor);
}

bool inside_scissor(const Scissor& scissor, s32 x, s32 y) {
    return x >= scissor.x0 && x <= scissor.x1 && y >= scissor.y0 && y <= scissor.y1;
}

} // namespace

std::optional<GsTriangle> GsTriangle::of(const GsPrimitive& primitive) {
    const GsVertex* a = &primitive.vertices[0];
    const GsVertex* b = &primitive.vertices[1];
    const GsVertex* c = &primitive.vertices[2];

    const s64 area = cross(*a, *b, c->x, c->y);
    if (area == 0) {
        return std::nullopt;
    }

    GsTriangle triangle;
    // Keeps a consistent winding, while the weights still follow the original vertices.
    triangle.flipped_ = area < 0;
    if (triangle.flipped_) {
        std::swap(a, b);
    }
    triangle.area_ = std::abs(area);

    const auto edge = [](const GsVertex* from, const GsVertex* to) {
        const s32 dy = to->y - from->y;
        const bool top_or_left = dy < 0 || (dy == 0 && to->x > from->x);
        return Edge{from, to, s64{dy} * subpixels, top_or_left ? 0 : 1};
    };
    triangle.edges_ = {edge(a, b), edge(b, c), edge(c, a)};

    const Scissor scissor = scissor_of(primitive);
    const s32 left = std::min({a->x, b->x, c->x});
    const s32 right = std::max({a->x, b->x, c->x});
    const s32 top = std::min({a->y, b->y, c->y});
    const s32 bottom = std::max({a->y, b->y, c->y});

    triangle.first_x_ = std::max((left + subpixels - 1) >> 4, scissor.x0);
    triangle.last_x_ = std::min(right >> 4, scissor.x1);
    triangle.first_y_ = std::max((top + subpixels - 1) >> 4, scissor.y0);
    triangle.last_y_ = std::min(bottom >> 4, scissor.y1);
    if (triangle.first_x_ > triangle.last_x_) {
        triangle.last_y_ = triangle.first_y_ - 1;
    }
    return triangle;
}

// Each edge's function is a straight line along the row, so where it's inside follows from where
// it crosses the least it needs.
GsSpan GsTriangle::row(s32 y) const {
    const s64 py = s64{y} * subpixels;
    s64 first = first_x_;
    s64 last = last_x_;
    for (const Edge& e : edges_) {
        const s64 at_zero = cross(*e.from, *e.to, 0, py);
        if (e.step == 0) {
            if (at_zero < e.least) {
                return {0, -1};
            }
        } else if (e.step > 0) {
            last = std::min(last, floor_divide(at_zero - e.least, e.step));
        } else {
            first = std::max(first, -floor_divide(at_zero - e.least, -e.step));
        }
    }
    if (first > last) {
        return {0, -1};
    }
    return {static_cast<s32>(first), static_cast<s32>(last)};
}

s64 GsTriangle::inside(u32 edge, s32 x, s32 y) const {
    return cross(*edges_[edge].from, *edges_[edge].to, s64{x} * subpixels, s64{y} * subpixels);
}

GsRectangle sprite_rectangle(const GsPrimitive& primitive) {
    const GsVertex& a = primitive.vertices[0];
    const GsVertex& b = primitive.vertices[1];

    const s32 left = std::min(a.x, b.x);
    const s32 right = std::max(a.x, b.x);
    const s32 top = std::min(a.y, b.y);
    const s32 bottom = std::max(a.y, b.y);

    if (left == right || top == bottom) {
        return {{0, -1}, {0, -1}};
    }

    const Scissor scissor = scissor_of(primitive);
    return {{std::max((left + subpixels - 1) >> 4, scissor.x0),
             std::min(((right + subpixels - 1) >> 4) - 1, scissor.x1)},
            {std::max((top + subpixels - 1) >> 4, scissor.y0),
             std::min(((bottom + subpixels - 1) >> 4) - 1, scissor.y1)}};
}

u64 covered_pixels(const GsPrimitive& primitive) {
    const Scissor scissor = scissor_of(primitive);

    switch (primitive.type) {
    case GsPrimitiveType::Point: {
        const GsVertex& v = primitive.vertices[0];
        return inside_scissor(scissor, (v.x + subpixels / 2) >> 4, (v.y + subpixels / 2) >> 4) ? 1
                                                                                               : 0;
    }
    case GsPrimitiveType::Line:
    case GsPrimitiveType::LineStrip: {
        // Lines are rare and short, so this walks them as the renderer does.
        const GsVertex& a = primitive.vertices[0];
        const GsVertex& b = primitive.vertices[1];
        const s32 x0 = (a.x + subpixels / 2) >> 4;
        const s32 y0 = (a.y + subpixels / 2) >> 4;
        const s32 x1 = (b.x + subpixels / 2) >> 4;
        const s32 y1 = (b.y + subpixels / 2) >> 4;
        const s32 steps = std::max(std::abs(x1 - x0), std::abs(y1 - y0));
        u64 count = 0;
        for (s32 step = 0; step < steps; ++step) {
            const double t = static_cast<double>(step) / steps;
            const s32 x = x0 + static_cast<s32>(std::lround((x1 - x0) * t));
            const s32 y = y0 + static_cast<s32>(std::lround((y1 - y0) * t));
            count += inside_scissor(scissor, x, y) ? 1 : 0;
        }
        return count;
    }
    case GsPrimitiveType::Sprite: {
        const GsRectangle rectangle = sprite_rectangle(primitive);
        return u64{rectangle.columns.size()} * rectangle.rows.size();
    }
    default: {
        const std::optional<GsTriangle> triangle = GsTriangle::of(primitive);
        if (!triangle) {
            return 0;
        }
        u64 count = 0;
        for (s32 y = triangle->first_row(); y <= triangle->last_row(); ++y) {
            count += triangle->row(y).size();
        }
        return count;
    }
    }
}
