#include "gs/vulkan/gpu_primitive.h"

#include "common/bits.h"
#include "gs/coverage.h"
#include "gs/interpolation.h"
#include "gs/texture.h"

#include <algorithm>
#include <iterator>

namespace {

constexpr u32 blocks_per_frame_unit = 32;

bool is_16_bit(u32 psm) {
    return psm == 0x02 || psm == 0x0A || psm == 0x32 || psm == 0x3A;
}

// TEX0, TEX1, CLAMP and TEXA, decoded as the software renderer decodes them.
void set_texture(GpuPrimitive& g, const GsPrimitive& p, u32 clut_index) {
    if (!p.textured) {
        return;
    }
    g.textured = 1;
    g.use_uv = p.use_uv ? 1 : 0;
    g.tex_psm = static_cast<u32>(bits(p.tex0, 25, 20));
    g.tex_w_log2 = std::min<u32>(static_cast<u32>(bits(p.tex0, 29, 26)), 10);
    g.tex_h_log2 = std::min<u32>(static_cast<u32>(bits(p.tex0, 33, 30)), 10);
    g.texture_alpha = bit(p.tex0, 34) ? 1 : 0;
    g.texture_function = static_cast<u32>(bits(p.tex0, 36, 35));
    g.clut_psm = static_cast<u32>(bits(p.tex0, 54, 51));
    g.clut_offset = static_cast<u32>(bits(p.tex0, 60, 56)) * 16;
    g.clut_index = clut_index;
    g.clamp_u = static_cast<u32>(bits(p.clamp, 1, 0));
    g.clamp_v = static_cast<u32>(bits(p.clamp, 3, 2));
    g.texa_alpha0 = static_cast<s32>(bits(p.texa, 7, 0));
    g.texa_alpha1 = static_cast<s32>(bits(p.texa, 39, 32));
    g.black_is_clear = bit(p.texa, 15) ? 1 : 0;
    g.magnify_linear = bit(p.tex1, 5) ? 1 : 0;
    g.minify_mode = static_cast<u32>(bits(p.tex1, 8, 6));
    g.lod_fixed = bit(p.tex1, 0) ? 1 : 0;
    g.lod_k = sign_extend<12>(static_cast<u32>(bits(p.tex1, 43, 32)));
    g.lod_shift = static_cast<u32>(bits(p.tex1, 20, 19));

    const GsTextureLevels levels = texture_levels(p);
    g.last_level = levels.last;
    g.lod_matters = levels.lod_matters ? 1 : 0;
    for (u32 level = 0; level <= levels.last; ++level) {
        const GsMipLevel& from = levels.levels[level];
        g.mips[level] = {from.base,      from.buffer_width, from.width,     from.height,
                         from.u_minimum, from.u_maximum,    from.v_minimum, from.v_maximum};
    }
}

} // namespace

std::optional<GpuPrimitive> gpu_primitive_of(const GsPrimitive& p, u32 clut_index) {
    const bool alpha_test = bit(p.test, 0);
    const bool destination_alpha_test = bit(p.test, 14);
    const auto frame_psm = static_cast<u32>(bits(p.frame, 29, 24));
    const bool dither = bit(p.dthe, 0) && is_16_bit(frame_psm);
    if (p.fogged || p.blended || alpha_test || destination_alpha_test || dither) {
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

    set_texture(g, p, clut_index);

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
        const GsVertex& a = p.vertices[0];
        g.sprite_x0 = a.x;
        g.sprite_x1 = b.x;
        g.sprite_y0 = a.y;
        g.sprite_y1 = b.y;
        g.exponent_s = common_exponent(a.s, b.s, b.s);
        g.exponent_t = common_exponent(a.t, b.t, b.t);
        g.exponent_q = common_exponent(b.q, b.q, b.q);
        g.sprite_s[0] = scaled(a.s, g.exponent_s);
        g.sprite_s[1] = scaled(b.s, g.exponent_s);
        g.sprite_t[0] = scaled(a.t, g.exponent_t);
        g.sprite_t[1] = scaled(b.t, g.exponent_t);
        g.sprite_u[0] = a.u;
        g.sprite_u[1] = b.u;
        g.sprite_v[0] = a.v;
        g.sprite_v[1] = b.v;
        g.sprite_q = scaled(b.q, g.exponent_q);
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
        g.exact = made.exact ? 1 : 0;
        if (made.exact) {
            g.area = made.area;
            std::copy(std::begin(made.second_edge), std::end(made.second_edge), g.second_edge);
            std::copy(std::begin(made.third_edge), std::end(made.third_edge), g.third_edge);
            return GpuPlane{made.first, made.second_difference, made.third_difference, made.lowest,
                            made.highest};
        }
        return GpuPlane{made.origin, made.step_x, made.step_y, made.lowest, made.highest};
    };
    g.planes[0] = plane([](const GsVertex& v) { return s64{v.z}; });
    g.planes[1] = plane([](const GsVertex& v) { return s64{v.r}; });
    g.planes[2] = plane([](const GsVertex& v) { return s64{v.g}; });
    g.planes[3] = plane([](const GsVertex& v) { return s64{v.b}; });
    g.planes[4] = plane([](const GsVertex& v) { return s64{v.a}; });
    const GsVertex& v0 = p.vertices[0];
    const GsVertex& v1 = p.vertices[1];
    g.exponent_s = common_exponent(v0.s, v1.s, c.s);
    g.exponent_t = common_exponent(v0.t, v1.t, c.t);
    g.exponent_q = common_exponent(v0.q, v1.q, c.q);
    g.planes[5] = plane([&](const GsVertex& v) { return scaled(v.s, g.exponent_s); });
    g.planes[6] = plane([&](const GsVertex& v) { return scaled(v.t, g.exponent_t); });
    g.planes[7] = plane([&](const GsVertex& v) { return scaled(v.q, g.exponent_q); });
    g.planes[8] = plane([](const GsVertex& v) { return s64{v.u}; });
    g.planes[9] = plane([](const GsVertex& v) { return s64{v.v}; });
    return g;
}
