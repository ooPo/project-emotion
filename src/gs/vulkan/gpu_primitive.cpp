#include "gs/vulkan/gpu_primitive.h"

#include "common/bits.h"
#include "gs/coverage.h"
#include "gs/interpolation.h"
#include "gs/texture.h"

#include <algorithm>
#include <cstdlib>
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
    const auto frame_psm = static_cast<u32>(bits(p.frame, 29, 24));
    const bool no_alpha = frame_psm == 0x01;

    GpuPrimitive g{};
    g.flags = (p.gouraud ? GpuPrimitive::gouraud : 0) |
              (bit(p.test, 16) ? GpuPrimitive::depth_test : 0) |
              // With ZTE 0 nothing writes Z, as measured.
              (!bit(p.zbuf, 32) && bit(p.test, 16) ? GpuPrimitive::depth_write : 0) |
              (bit(p.fba, 0) ? GpuPrimitive::force_alpha : 0) |
              (p.fogged ? GpuPrimitive::fogged : 0) | (p.blended ? GpuPrimitive::blended : 0) |
              (bit(p.pabe, 0) ? GpuPrimitive::per_pixel_blend : 0) |
              (bit(p.colclamp, 0) ? GpuPrimitive::clamp_colors : 0) |
              (bit(p.dthe, 0) && is_16_bit(frame_psm) ? GpuPrimitive::dither : 0) |
              (bit(p.test, 0) ? GpuPrimitive::alpha_test : 0) |
              (bit(p.test, 14) && !no_alpha ? GpuPrimitive::destination_alpha_test : 0) |
              (bit(p.test, 15) ? GpuPrimitive::destination_alpha_wanted : 0) |
              (antialiased(p) ? GpuPrimitive::antialiased : 0);
    g.scan_mask = static_cast<s32>(bits(p.scanmsk, 1, 0));
    g.frame_base = static_cast<u32>(bits(p.frame, 8, 0)) * blocks_per_frame_unit;
    g.frame_width = static_cast<u32>(bits(p.frame, 21, 16));
    g.frame_psm = frame_psm;
    g.frame_mask = static_cast<u32>(p.frame >> 32);
    g.z_base = static_cast<u32>(bits(p.zbuf, 8, 0)) * blocks_per_frame_unit;
    g.z_psm = static_cast<u32>(z_buffer_psm(p));
    g.z_method = static_cast<u32>(bits(p.test, 18, 17));
    g.z_limit = g.z_psm == 0x30 ? 0xFFFFFFFF : g.z_psm == 0x31 ? 0xFFFFFF : 0xFFFF;
    g.z_psm = static_cast<u32>(z_buffer_layout(p)); // Its layout, which addresses it
    g.z_folded = z_folded(p) ? 1 : 0;
    g.alpha_method = static_cast<u32>(bits(p.test, 3, 1));
    g.alpha_reference = static_cast<s32>(bits(p.test, 11, 4));
    g.alpha_fail = static_cast<u32>(bits(p.test, 13, 12));
    g.blend_a = static_cast<u32>(bits(p.alpha, 1, 0));
    g.blend_b = static_cast<u32>(bits(p.alpha, 3, 2));
    g.blend_c = static_cast<u32>(bits(p.alpha, 5, 4));
    g.blend_d = static_cast<u32>(bits(p.alpha, 7, 6));
    g.blend_fix = static_cast<s32>(bits(p.alpha, 39, 32));
    g.fog_color[0] = static_cast<s32>(bits(p.fogcol, 7, 0));
    g.fog_color[1] = static_cast<s32>(bits(p.fogcol, 15, 8));
    g.fog_color[2] = static_cast<s32>(bits(p.fogcol, 23, 16));
    g.dimx_low = static_cast<u32>(p.dimx);
    g.dimx_high = static_cast<u32>(p.dimx >> 32);

    const s32 scissor_x0 = static_cast<s32>(bits(p.scissor, 10, 0));
    const s32 scissor_x1 = static_cast<s32>(bits(p.scissor, 26, 16));
    const s32 scissor_y0 = static_cast<s32>(bits(p.scissor, 42, 32));
    const s32 scissor_y1 = static_cast<s32>(bits(p.scissor, 58, 48));

    set_texture(g, p, clut_index);
    const auto color_of = [](const GsVertex& v) {
        return u32{v.r} | (u32{v.g} << 8) | (u32{v.b} << 16) | (u32{v.a} << 24);
    };
    const auto ends = [](s64 from, s64 to) { return GpuPlane{from, to, 0, 0, 0}; };

    switch (p.type) {
    case GsPrimitiveType::Point:
    case GsPrimitiveType::Line:
    case GsPrimitiveType::LineStrip: {
        // A point is a line from its vertex to itself, one pixel long.
        const bool point = p.type == GsPrimitiveType::Point;
        const GsVertex& a = p.vertices[0];
        const GsVertex& b = point ? a : p.vertices[1];
        g.kind = point ? GpuPrimitive::point : GpuPrimitive::line;
        if (point) {
            g.line_x0 = (a.x + 8) >> 4;
            g.line_y0 = (a.y + 8) >> 4;
            g.first_x = std::max(g.line_x0, scissor_x0);
            g.last_x = std::min(g.line_x0, scissor_x1);
            g.first_y = std::max(g.line_y0, scissor_y0);
            g.last_y = std::min(g.line_y0, scissor_y1);
        } else {
            const GsLine line = GsLine::of(a, b);
            g.line_x0 = a.x;
            g.line_y0 = a.y;
            g.line_x1 = b.x;
            g.line_y1 = b.y;
            g.line_x_major = line.x_major ? 1 : 0;
            // Every pixel it can draw is within a pixel of its ends; with AA1, two, as a column
            // the diamond rule draws past an end spreads to the pixel beyond (antialiased-2).
            const s32 margin = antialiased(p) ? 2 : 1;
            g.first_x = std::max(std::min(a.x, b.x) / 16 - margin, scissor_x0);
            g.last_x = std::min(std::max(a.x, b.x) / 16 + margin, scissor_x1);
            g.first_y = std::max(std::min(a.y, b.y) / 16 - margin, scissor_y0);
            g.last_y = std::min(std::max(a.y, b.y) / 16 + margin, scissor_y1);
            if (p.gouraud || p.fogged) {
                g.shading = line_shading_of(p);
            }
        }
        g.color = color_of(b);
        g.z = b.z;
        g.exponent_s = common_exponent(a.s, b.s, b.s);
        g.exponent_t = common_exponent(a.t, b.t, b.t);
        g.exponent_q = common_exponent(a.q, b.q, b.q);
        g.planes[0] = ends(a.z, b.z);
        g.planes[1] = ends(a.r, b.r);
        g.planes[2] = ends(a.g, b.g);
        g.planes[3] = ends(a.b, b.b);
        g.planes[4] = ends(a.a, b.a);
        g.planes[5] = ends(scaled(a.s, g.exponent_s), scaled(b.s, g.exponent_s));
        g.planes[6] = ends(scaled(a.t, g.exponent_t), scaled(b.t, g.exponent_t));
        g.planes[7] = ends(scaled(a.q, g.exponent_q), scaled(b.q, g.exponent_q));
        g.planes[8] = ends(a.u, b.u);
        g.planes[9] = ends(a.v, b.v);
        g.planes[10] = ends(a.fog, b.fog);
        return g;
    }
    case GsPrimitiveType::Sprite: {
        const GsVertex& a = p.vertices[0];
        const GsVertex& b = p.vertices[1];
        const GsRectangle rectangle = sprite_rectangle(p);
        g.kind = GpuPrimitive::sprite;
        g.first_x = rectangle.columns.first;
        g.last_x = rectangle.columns.last;
        g.first_y = rectangle.rows.first;
        g.last_y = rectangle.rows.last;
        g.color = color_of(b);
        g.z = b.z;
        g.planes[10] = ends(b.fog, b.fog);
        g.flags &= ~GpuPrimitive::gouraud;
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
    default: break;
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
    if (antialiased(p)) {
        // AA1's fringe reaches a pixel past the triangle's edges.
        const auto& v = p.vertices;
        g.first_x = std::max(std::min({v[0].x, v[1].x, v[2].x}) / 16 - 1, scissor_x0);
        g.last_x = std::min(std::max({v[0].x, v[1].x, v[2].x}) / 16 + 1, scissor_x1);
        g.first_y = std::max(std::min({v[0].y, v[1].y, v[2].y}) / 16 - 1, scissor_y0);
        g.last_y = std::min(std::max({v[0].y, v[1].y, v[2].y}) / 16 + 1, scissor_y1);
    }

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

    const GsVertex& v0 = p.vertices[0];
    const GsVertex& v1 = p.vertices[1];
    const GsVertex& c = p.vertices[2];
    g.color = color_of(c);
    const auto plane = [&](auto field) {
        const GsPlane made = plane_of(p, field(v0), field(v1), field(c), g.origin_x, g.origin_y);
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
    g.planes[1] = plane([](const GsVertex& v) { return s64{v.r}; });
    g.planes[2] = plane([](const GsVertex& v) { return s64{v.g}; });
    g.planes[3] = plane([](const GsVertex& v) { return s64{v.b}; });
    g.planes[4] = plane([](const GsVertex& v) { return s64{v.a}; });
    g.exponent_s = common_exponent(v0.s, v1.s, c.s);
    g.exponent_t = common_exponent(v0.t, v1.t, c.t);
    g.exponent_q = common_exponent(v0.q, v1.q, c.q);
    g.planes[5] = plane([&](const GsVertex& v) { return scaled(v.s, g.exponent_s); });
    g.planes[6] = plane([&](const GsVertex& v) { return scaled(v.t, g.exponent_t); });
    g.planes[7] = plane([&](const GsVertex& v) { return scaled(v.q, g.exponent_q); });
    g.planes[10] = plane([](const GsVertex& v) { return s64{v.fog}; });
    g.shading = shading_of(p); // Depth too, which every triangle has
    return g;
}
