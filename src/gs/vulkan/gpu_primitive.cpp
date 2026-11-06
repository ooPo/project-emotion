#include "gs/vulkan/gpu_primitive.h"

#include "common/bits.h"
#include "gs/coverage.h"
#include "gs/interpolation.h"

namespace {

constexpr u32 blocks_per_frame_unit = 32;

bool is_16_bit(u32 psm) {
    return psm == 0x02 || psm == 0x0A || psm == 0x32 || psm == 0x3A;
}

} // namespace

std::optional<GpuPrimitive> gpu_primitive_of(const GsPrimitive& p) {
    const bool alpha_test = bit(p.test, 0);
    const bool destination_alpha_test = bit(p.test, 14);
    const auto frame_psm = static_cast<u32>(bits(p.frame, 29, 24));
    const bool dither = bit(p.dthe, 0) && is_16_bit(frame_psm);
    if (p.textured || p.fogged || p.blended || alpha_test || destination_alpha_test || dither) {
        return std::nullopt;
    }

    GpuPrimitive g{};
    g.flags = (p.gouraud ? GpuPrimitive::gouraud : 0) |
              (bit(p.test, 16) ? GpuPrimitive::depth_test : 0) |
              (!bit(p.zbuf, 32) ? GpuPrimitive::depth_write : 0) |
              (bit(p.fba, 0) ? GpuPrimitive::force_alpha : 0);
    g.scan_mask = static_cast<s32>(bits(p.scanmsk, 1, 0));
    g.frame_base = static_cast<u32>(bits(p.frame, 8, 0)) * blocks_per_frame_unit;
    g.frame_width = static_cast<u32>(bits(p.frame, 21, 16));
    g.frame_psm = frame_psm;
    g.frame_mask = static_cast<u32>(p.frame >> 32);
    g.z_base = static_cast<u32>(bits(p.zbuf, 8, 0)) * blocks_per_frame_unit;
    g.z_psm = static_cast<u32>(bits(p.zbuf, 27, 24)) | 0x30;
    g.z_method = static_cast<u32>(bits(p.test, 18, 17));
    g.z_limit = g.z_psm == 0x30 ? 0xFFFFFFFF : g.z_psm == 0x31 ? 0xFFFFFF : 0xFFFF;

    switch (p.type) {
    case GsPrimitiveType::Sprite: {
        const GsVertex& b = p.vertices[1];
        const GsRectangle rectangle = sprite_rectangle(p);
        g.kind = GpuPrimitive::sprite;
        g.first_x = rectangle.columns.first;
        g.last_x = rectangle.columns.last;
        g.first_y = rectangle.rows.first;
        g.last_y = rectangle.rows.last;
        g.color = u32{b.r} | (u32{b.g} << 8) | (u32{b.b} << 16) | (u32{b.a} << 24);
        g.z = b.z;
        g.flags &= ~GpuPrimitive::gouraud;
        return g;
    }
    case GsPrimitiveType::Triangle:
    case GsPrimitiveType::TriangleStrip:
    case GsPrimitiveType::TriangleFan: break;
    default: return std::nullopt;
    }

    const std::optional<GsTriangle> triangle = GsTriangle::of(p);
    g.kind = GpuPrimitive::triangle;
    if (!triangle) {
        g.first_x = 0;
        g.last_x = -1;
        g.first_y = 0;
        g.last_y = -1;
        return g;
    }
    g.first_y = triangle->first_row();
    g.last_y = triangle->last_row();
    g.first_x = triangle->first_column();
    g.last_x = g.first_x - 1;
    for (s32 y = g.first_y; y <= g.last_y; ++y) {
        const GsSpan span = triangle->row(y);
        if (!span.empty()) {
            g.last_x = std::max(g.last_x, span.last);
        }
    }
    g.origin_x = g.first_x;
    g.origin_y = g.first_y;

    const GsVertex* corners[3] = {&triangle->a(), &triangle->b(), &triangle->c()};
    for (u32 edge = 0; edge < 3; ++edge) {
        const GsVertex& from = *corners[edge];
        const GsVertex& to = *corners[(edge + 1) % 3];
        g.edges[edge][0] = from.x;
        g.edges[edge][1] = from.y;
        g.edges[edge][2] = to.x;
        g.edges[edge][3] = to.y;
        const s32 dy = to.y - from.y;
        g.least[edge] = (dy < 0 || (dy == 0 && to.x > from.x)) ? 0 : 1;
    }

    const GsVertex& c = p.vertices[2];
    g.color = u32{c.r} | (u32{c.g} << 8) | (u32{c.b} << 16) | (u32{c.a} << 24);
    const auto plane = [&](auto field) {
        const GsPlane made = plane_of(p, field(p.vertices[0]), field(p.vertices[1]),
                                      field(p.vertices[2]), g.origin_x, g.origin_y);
        return GpuPlane{made.origin, made.step_x, made.step_y, made.lowest, made.highest};
    };
    g.planes[0] = plane([](const GsVertex& v) { return s64{v.z}; });
    g.planes[1] = plane([](const GsVertex& v) { return s64{v.r}; });
    g.planes[2] = plane([](const GsVertex& v) { return s64{v.g}; });
    g.planes[3] = plane([](const GsVertex& v) { return s64{v.b}; });
    g.planes[4] = plane([](const GsVertex& v) { return s64{v.a}; });
    return g;
}
