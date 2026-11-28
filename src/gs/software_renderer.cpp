#include "gs/software_renderer.h"

#include "common/bits.h"
#include "gs/coverage.h"
#include "gs/display.h"
#include "gs/interpolation.h"
#include "gs/texture.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <limits>
#include <optional>

namespace {

constexpr u32 blocks_per_frame_unit = 32;
constexpr s32 subpixels = 16;

constexpr u32 opaque_alpha = 0x80;

struct Rgba {
    s32 r;
    s32 g;
    s32 b;
    s32 a;
};

// Where one mip level lives, its size in texels, and its region clamp, shifted to the level.
struct Mip {
    VramView view;
    s32 width = 1;
    s32 height = 1;
    s32 u_minimum = 0;
    s32 u_maximum = 0;
    s32 v_minimum = 0;
    s32 v_maximum = 0;
};

// Interpolated values for one pixel.
struct Fragment {
    s32 x;
    s32 y;
    u32 z;
    Rgba color;
    s32 fog;
    s32 u; // Texel coordinates in sixteenths of a texel, after any division by Q
    s32 v;
    s32 lod;             // Level of detail, in sixteenths of a level
    s32 coverage = 128;  // With AA1, how much of the pixel the primitive covers, of 128
    bool fringe = false; // AA1's coverage of an edge, which doesn't write Z: a triangle's
                         // fringe, or any of a line's pixels
};

// Division rounding down, for AA1's coverage.
constexpr s64 floor_div(s64 value, s64 divisor) {
    const s64 quotient = value / divisor;
    return (value % divisor != 0 && (value < 0) != (divisor < 0)) ? quotient - 1 : quotient;
}

constexpr u32 pack_ct32(const Rgba& c) {
    return static_cast<u32>(c.r & 0xFF) | (static_cast<u32>(c.g & 0xFF) << 8) |
           (static_cast<u32>(c.b & 0xFF) << 16) | (static_cast<u32>(c.a & 0xFF) << 24);
}

constexpr Rgba unpack_ct32(u32 value) {
    return {static_cast<s32>(value & 0xFF), static_cast<s32>((value >> 8) & 0xFF),
            static_cast<s32>((value >> 16) & 0xFF), static_cast<s32>(value >> 24)};
}

constexpr Rgba unpack_ct16(u32 value) {
    return {static_cast<s32>((value & 0x1F) << 3), static_cast<s32>(((value >> 5) & 0x1F) << 3),
            static_cast<s32>(((value >> 10) & 0x1F) << 3), static_cast<s32>((value >> 15) * 0x80)};
}

constexpr u32 pack_ct16(u32 value) {
    return ((value >> 3) & 0x1F) | (((value >> 11) & 0x1F) << 5) | (((value >> 19) & 0x1F) << 10) |
           ((value >> 31) << 15);
}

constexpr bool is_16_bit(Psm psm) {
    return psm == Psm::Ct16 || psm == Psm::Ct16s || psm == Psm::Z16 || psm == Psm::Z16s;
}

constexpr bool has_no_alpha(Psm psm) {
    return psm == Psm::Ct24 || psm == Psm::Z24;
}

// Applies a wrap mode to a texel coordinate.
s32 wrap(s32 coordinate, s32 size, u32 mode, s32 minimum, s32 maximum) {
    switch (mode) {
    case 0: return coordinate & (size - 1);
    case 1: return std::clamp(coordinate, 0, size - 1);
    case 2: return std::clamp(coordinate, minimum, maximum);
    default: return (coordinate & minimum) | maximum;
    }
}

// Draws one primitive. Every register field it depends on is decoded once, when it's made, and
// each pixel reads them from here.
class Draw {
public:
    // Textures come from `textures`: VRAM itself, or a copy from before the primitive began.
    Draw(const GsPrimitive& primitive, Vram& vram, const Vram& textures, const GsClut& clut,
         GsBand band = {})
        : p_{primitive}, vram_{vram}, textures_{textures}, clut_{clut}, band_{band},
          frame_surface_{
              vram.surface(static_cast<Psm>(bits(p_.frame, 29, 24)),
                           static_cast<u32>(bits(p_.frame, 8, 0)) * blocks_per_frame_unit,
                           static_cast<u32>(bits(p_.frame, 21, 16)))},
          z_surface_{vram.surface(z_buffer_layout(p_),
                                  static_cast<u32>(bits(p_.zbuf, 8, 0)) * blocks_per_frame_unit,
                                  static_cast<u32>(bits(p_.frame, 21, 16)))} {
        frame_psm_ = static_cast<Psm>(bits(p_.frame, 29, 24));
        frame_mask_ = static_cast<u32>(p_.frame >> 32);
        frame_16_bit_ = is_16_bit(frame_psm_);
        frame_no_alpha_ = has_no_alpha(frame_psm_);

        z_psm_ = z_buffer_psm(p_);
        // With the depth test off (ZTE 0), every pixel passes and none writes Z, as measured.
        z_write_ = !bit(p_.zbuf, 32) && bit(p_.test, 16);
        z_folded_ = z_folded(p_);
        antialiased_ = antialiased(p_);
        z_limit_ = z_psm_ == Psm::Z32 ? 0xFFFFFFFF : z_psm_ == Psm::Z24 ? 0xFFFFFF : 0xFFFF;

        scissor_x0_ = static_cast<s32>(bits(p_.scissor, 10, 0));
        scissor_x1_ = static_cast<s32>(bits(p_.scissor, 26, 16));
        scissor_y0_ = static_cast<s32>(bits(p_.scissor, 42, 32));
        scissor_y1_ = static_cast<s32>(bits(p_.scissor, 58, 48));
        scan_mask_ = static_cast<u32>(bits(p_.scanmsk, 1, 0));

        alpha_test_ = bit(p_.test, 0);
        alpha_method_ = static_cast<u32>(bits(p_.test, 3, 1));
        alpha_reference_ = static_cast<s32>(bits(p_.test, 11, 4));
        alpha_fail_ = static_cast<u32>(bits(p_.test, 13, 12));
        destination_alpha_test_ = bit(p_.test, 14) && !frame_no_alpha_;
        destination_alpha_wanted_ = bit(p_.test, 15);
        depth_test_ = bit(p_.test, 16);
        depth_method_ = static_cast<u32>(bits(p_.test, 18, 17));

        blend_a_ = static_cast<u32>(bits(p_.alpha, 1, 0));
        blend_b_ = static_cast<u32>(bits(p_.alpha, 3, 2));
        blend_c_ = static_cast<u32>(bits(p_.alpha, 5, 4));
        blend_d_ = static_cast<u32>(bits(p_.alpha, 7, 6));
        blend_fix_ = static_cast<s32>(bits(p_.alpha, 39, 32));
        per_pixel_blend_ = bit(p_.pabe, 0);
        clamp_colors_ = bit(p_.colclamp, 0);
        force_alpha_ = bit(p_.fba, 0);
        dither_ = bit(p_.dthe, 0) && frame_16_bit_;

        fog_r_ = static_cast<s32>(bits(p_.fogcol, 7, 0));
        fog_g_ = static_cast<s32>(bits(p_.fogcol, 15, 8));
        fog_b_ = static_cast<s32>(bits(p_.fogcol, 23, 16));

        tex_psm_ = static_cast<Psm>(bits(p_.tex0, 25, 20));
        tex_base_ = static_cast<u32>(bits(p_.tex0, 13, 0));
        tex_width_ = static_cast<u32>(bits(p_.tex0, 19, 14));
        tex_w_ = 1 << std::min<u32>(static_cast<u32>(bits(p_.tex0, 29, 26)), 10);
        tex_h_ = 1 << std::min<u32>(static_cast<u32>(bits(p_.tex0, 33, 30)), 10);
        texture_alpha_ = bit(p_.tex0, 34);
        texture_function_ = static_cast<u32>(bits(p_.tex0, 36, 35));
        clut_format_ = static_cast<Psm>(bits(p_.tex0, 54, 51));
        clut_offset_ = static_cast<u32>(bits(p_.tex0, 60, 56)) * 16;

        clamp_mode_u_ = static_cast<u32>(bits(p_.clamp, 1, 0));
        clamp_mode_v_ = static_cast<u32>(bits(p_.clamp, 3, 2));

        texa_alpha0_ = static_cast<s32>(bits(p_.texa, 7, 0));
        texa_alpha1_ = static_cast<s32>(bits(p_.texa, 39, 32));
        black_is_clear_ = bit(p_.texa, 15);

        magnify_linear_ = bit(p_.tex1, 5);
        minify_mode_ = static_cast<u32>(bits(p_.tex1, 8, 6));
        last_level_ = static_cast<u32>(bits(p_.tex1, 4, 2));
        lod_fixed_ = bit(p_.tex1, 0);
        lod_k_ = sign_extend<12>(static_cast<u32>(bits(p_.tex1, 43, 32)));
        lod_shift_ = static_cast<u32>(bits(p_.tex1, 20, 19));
        tex_w_log2_ = std::min<u32>(static_cast<u32>(bits(p_.tex0, 29, 26)), 10);
        tex_h_log2_ = std::min<u32>(static_cast<u32>(bits(p_.tex0, 33, 30)), 10);

        if (p_.textured) {
            const GsTextureLevels levels = texture_levels(p_);
            for (u32 level = 0; level <= last_level_; ++level) {
                const GsMipLevel& from = levels.levels[level];
                Mip& mip = mips_[level];
                mip.view = textures_.view(tex_psm_, from.base, from.buffer_width);
                mip.width = from.width;
                mip.height = from.height;
                mip.u_minimum = from.u_minimum;
                mip.u_maximum = from.u_maximum;
                mip.v_minimum = from.v_minimum;
                mip.v_maximum = from.v_maximum;
            }
            lod_matters_ = levels.lod_matters;
        }
    }

    void run() {
        switch (p_.type) {
        case GsPrimitiveType::Point: draw_point(); break;
        case GsPrimitiveType::Line:
        case GsPrimitiveType::LineStrip: draw_line(); break;
        case GsPrimitiveType::Sprite: draw_sprite(); break;
        default: draw_triangle(); break;
        }
    }

private:
    // A vertex's own values, its texel position from its own S, T and Q or its U and V.
    Fragment fragment_from(const GsVertex& v, s32 x, s32 y) const {
        Fragment f{x, y, v.z, Rgba{v.r, v.g, v.b, v.a}, v.fog, 0, 0, 0};
        if (p_.textured) {
            const s32 exponent_s = common_exponent(v.s, v.s, v.s);
            const s32 exponent_t = common_exponent(v.t, v.t, v.t);
            const s32 exponent_q = common_exponent(v.q, v.q, v.q);
            place(f, scaled(v.s, exponent_s), exponent_s, scaled(v.t, exponent_t), exponent_t,
                  scaled(v.q, exponent_q), exponent_q, s64{v.u}, s64{v.v});
        }
        return f;
    }

    // Sets a fragment's texel position and level of detail from S, T and Q, scaled, or from U and
    // V, in sixteenths; the level from lod_q, which a triangle takes once per 2x2 block.
    void place(Fragment& f, s64 s, s32 exponent_s, s64 t, s32 exponent_t, s64 q, s32 exponent_q,
               s64 u, s64 v) const {
        place(f, s, exponent_s, t, exponent_t, q, q, exponent_q, u, v);
    }
    void place(Fragment& f, s64 s, s32 exponent_s, s64 t, s32 exponent_t, s64 q, s64 lod_q,
               s32 exponent_q, s64 u, s64 v) const {
        if (p_.use_uv) {
            f.u = static_cast<s32>(u);
            f.v = static_cast<s32>(v);
        } else {
            f.u = texel_coordinate(s, exponent_s, q, exponent_q, tex_w_log2_);
            f.v = texel_coordinate(t, exponent_t, q, exponent_q, tex_h_log2_);
        }
        f.lod =
            lod_matters_ ? level_of_detail(lod_q, exponent_q, lod_shift_, lod_k_, lod_fixed_) : 0;
    }

    void draw_point() {
        const GsVertex& v = p_.vertices[0];
        shade(fragment_from(v, (v.x + subpixels / 2) >> 4, (v.y + subpixels / 2) >> 4));
    }

    // A line covers the pixels GsLine says, and its colour and fog vary as the GS's own shading
    // does. Its other values run from the first vertex to the second along its longer axis,
    // rounded down.
    void draw_line() {
        const GsVertex& a = p_.vertices[0];
        const GsVertex& b = p_.vertices[1];
        const GsLine line = GsLine::of(a, b);
        const GsShading shading = line_shading_of(p_);
        const s32 start = line.major_start();
        const s32 end = line.major_end();

        const s32 exponent_s = common_exponent(a.s, b.s, b.s);
        const s32 exponent_t = common_exponent(a.t, b.t, b.t);
        const s32 exponent_q = common_exponent(a.q, b.q, b.q);

        for (s32 c = line.first; c <= line.last; ++c) {
            const auto pixel = line.pixel(c);
            if (!pixel) {
                continue;
            }
            const s32 x = (*pixel)[0];
            const s32 y = (*pixel)[1];
            const auto mix = [&](s64 from, s64 to) {
                return along(from, to, start, end, s64{c} * 16);
            };

            Fragment f = fragment_from(b, x, y);
            f.z = static_cast<u32>(mix(a.z, b.z));
            f.fog = static_cast<s32>(shading.at(4, x, y));
            if (p_.gouraud) {
                f.color = Rgba{
                    static_cast<s32>(shading.at(0, x, y)), static_cast<s32>(shading.at(1, x, y)),
                    static_cast<s32>(shading.at(2, x, y)), static_cast<s32>(shading.at(3, x, y))};
            }
            if (p_.textured) {
                place(f, mix(scaled(a.s, exponent_s), scaled(b.s, exponent_s)), exponent_s,
                      mix(scaled(a.t, exponent_t), scaled(b.t, exponent_t)), exponent_t,
                      mix(scaled(a.q, exponent_q), scaled(b.q, exponent_q)), exponent_q,
                      mix(a.u, b.u), mix(a.v, b.v));
            }
            if (!antialiased(p_)) {
                shade(f);
                continue;
            }
            // With AA1, each pixel within one of the line across its minor axis, measured from
            // its centre, covers 128 less 128 times that distance, rounded down (gs-probe's
            // antialiased).
            const bool x_major = line.x_major;
            const s64 major_a = x_major ? a.x : a.y;
            const s64 minor_a = x_major ? a.y : a.x;
            s64 e_major = x_major ? s64{b.x} - a.x : s64{b.y} - a.y;
            s64 e_minor = x_major ? s64{b.y} - a.y : s64{b.x} - a.x;
            if (e_major < 0) {
                e_major = -e_major;
                e_minor = -e_minor;
            }
            if (e_major == 0) {
                shade(f);
                continue;
            }
            // The line's minor position at this column or row, times e_major, in sixteenths.
            const s64 minor = minor_a * e_major + (s64{c} * 16 - major_a) * e_minor;
            const s64 nearest = floor_div(minor, 16 * e_major);
            for (s64 j = nearest - 1; j <= nearest + 2; ++j) {
                const s64 distance = 16 * j * e_major - minor;
                const s64 magnitude = distance < 0 ? -distance : distance;
                if (magnitude >= 16 * e_major) {
                    continue;
                }
                const s64 coverage = floor_div(128 * e_major - 8 * magnitude, e_major);
                if (coverage <= 0) {
                    continue;
                }
                Fragment g = f;
                g.x = x_major ? c : static_cast<s32>(j);
                g.y = x_major ? static_cast<s32>(j) : c;
                if (p_.gouraud) {
                    g.color = Rgba{static_cast<s32>(shading.at(0, g.x, g.y)),
                                   static_cast<s32>(shading.at(1, g.x, g.y)),
                                   static_cast<s32>(shading.at(2, g.x, g.y)),
                                   static_cast<s32>(shading.at(3, g.x, g.y))};
                }
                g.fog = static_cast<s32>(shading.at(4, g.x, g.y));
                g.coverage = static_cast<s32>(coverage);
                g.fringe = true; // An AA1 line writes no Z (z-antialiased-2)
                shade(g);
            }
        }
    }

    // A sprite's S and U run from its first vertex to its second across it, and T and V down
    // it, rounded down; Q is the second vertex's.
    void draw_sprite() {
        const GsVertex& a = p_.vertices[0];
        const GsVertex& b = p_.vertices[1];
        const GsRectangle rectangle = sprite_rectangle(p_);

        Fragment f = fragment_from(b, 0, 0);
        const bool textured = p_.textured;
        const s32 exponent_s = common_exponent(a.s, b.s, b.s);
        const s32 exponent_t = common_exponent(a.t, b.t, b.t);
        const s32 exponent_q = common_exponent(b.q, b.q, b.q);
        const s64 q = scaled(b.q, exponent_q);
        // S and U step across by gradients worked out once (sprite_st_along(), sprite_along()).
        const s64 first_s = scaled(a.s, exponent_s);
        const s64 step_s = sprite_st_gradient(first_s, scaled(b.s, exponent_s), a.x, b.x);
        const s64 first_u = a.u;
        const s64 step_u = sprite_gradient(a.u, b.u, a.x, b.x);

        for (s32 y = rectangle.rows.first; y <= rectangle.rows.last; ++y) {
            if (!band_.owns(y)) {
                continue;
            }
            f.y = y;
            const s64 t = sprite_st_along(scaled(a.t, exponent_t), scaled(b.t, exponent_t), a.y,
                                          b.y, s64{y} * subpixels);
            const s64 v = sprite_along(a.v, b.v, a.y, b.y, s64{y} * subpixels);
            for (s32 x = rectangle.columns.first; x <= rectangle.columns.last; ++x) {
                f.x = x;
                if (textured) {
                    place(f, first_s + step_s * (s64{x} * subpixels - a.x), exponent_s, t,
                          exponent_t, q, exponent_q,
                          first_u + ((step_u * (s64{x} * subpixels - a.x)) >> 15), v);
                }
                shade(f);
            }
        }
    }

    // Each row's run of pixels comes from GsTriangle, and every value varies by an integer
    // plane, from gs/interpolation.h.
    void draw_triangle() {
        const std::optional<GsTriangle> triangle = GsTriangle::of(p_);
        if (!triangle) {
            return;
        }

        const GsVertex& v0 = p_.vertices[0];
        const GsVertex& v1 = p_.vertices[1];
        const GsVertex& v2 = p_.vertices[2];
        const s32 origin_x = triangle->first_column();
        const s32 origin_y = triangle->first_row();
        const auto plane = [&](auto field) {
            return plane_of(p_, field(v0), field(v1), field(v2), origin_x, origin_y);
        };
        // Colour, fog and depth vary as the GS's own shading does, not by a plane.
        const GsShading shading = shading_of(p_);

        const s32 exponent_s = common_exponent(v0.s, v1.s, v2.s);
        const s32 exponent_t = common_exponent(v0.t, v1.t, v2.t);
        const s32 exponent_q = common_exponent(v0.q, v1.q, v2.q);
        const GsPlane s =
            plane([&](const GsVertex& vertex) { return scaled(vertex.s, exponent_s); });
        const GsPlane t =
            plane([&](const GsVertex& vertex) { return scaled(vertex.t, exponent_t); });
        const GsPlane q =
            plane([&](const GsVertex& vertex) { return scaled(vertex.q, exponent_q); });

        const bool textured = p_.textured;
        const bool fogged = p_.fogged;
        const bool gouraud = p_.gouraud;

        // Unshaded colour, and anything not interpolated, comes from the last vertex.
        Fragment f = fragment_from(v2, 0, 0);

        if (antialiased(p_)) {
            draw_antialiased(*triangle, shading, s, t, q, exponent_s, exponent_t, exponent_q, f);
            return;
        }

        for (s32 y = triangle->first_row(); y <= triangle->last_row(); ++y) {
            if (!band_.owns(y)) {
                continue;
            }
            const GsSpan span = triangle->row(y);
            if (span.empty()) {
                continue;
            }
            f.y = y;
            // Only the values the primitive uses step along the row.
            const s32 x0 = span.first;
            std::optional<GsPlane::Row> s_row, t_row, q_row;
            if (textured) {
                s_row.emplace(s, x0, y);
                t_row.emplace(t, x0, y);
                q_row.emplace(q, x0, y);
            }
            for (s32 x = span.first; x <= span.last; ++x) {
                f.x = x;
                f.z = static_cast<u32>(shading.depth_at(x, y));
                if (fogged) {
                    f.fog = static_cast<s32>(shading.at(4, x, y));
                }
                if (textured) {
                    // The level of detail comes from Q at the top right pixel of the pixel's 2x2
                    // block: a PS2 changes level only at even columns and rows (gs-probe's
                    // q-ramps and marked-mipmaps).
                    const s64 lod_q = lod_matters_ ? q.at(x | 1, y & ~1) : 0;
                    place(f, s_row->value(), exponent_s, t_row->value(), exponent_t, q_row->value(),
                          lod_q, exponent_q, shading.coordinate_at(0, x, y),
                          shading.coordinate_at(1, x, y));
                    for (GsPlane::Row* row : {&*s_row, &*t_row, &*q_row}) {
                        row->step();
                    }
                }
                if (gouraud) {
                    f.color = Rgba{static_cast<s32>(shading.at(0, x, y)),
                                   static_cast<s32>(shading.at(1, x, y)),
                                   static_cast<s32>(shading.at(2, x, y)),
                                   static_cast<s32>(shading.at(3, x, y))};
                }
                shade(f);
            }
        }
    }

    // With AA1, a triangle also draws the pixels whose centres are within one pixel outside an
    // edge, measured across the edge's minor axis, beside the edge's own run along its major
    // axis: each covers 128 plus 128 times that (negative) distance, rounded down, from the edge
    // it's furthest outside. Measured with gs-probe's antialiased: 95% of those pixels exactly,
    // the rest at the corners. Its own pixels and these go row by row together, as the GPU's
    // do, which matters where rows share Z (z_folded()).
    void draw_antialiased(const GsTriangle& triangle, const GsShading& shading, const GsPlane& s,
                          const GsPlane& t, const GsPlane& q, s32 exponent_s, s32 exponent_t,
                          s32 exponent_q, Fragment f) {
        const auto& v = p_.vertices;
        const s64 area = (s64{v[1].x} - v[0].x) * (s64{v[2].y} - v[0].y) -
                         (s64{v[2].x} - v[0].x) * (s64{v[1].y} - v[0].y);
        if (area == 0) {
            return;
        }
        const s64 orientation = area > 0 ? 1 : -1;
        struct Edge {
            s64 ax, ay, ex, ey, major;
            bool steep;
            s64 low, high; // Its run along its major axis, in sixteenths
        };
        std::array<Edge, 3> edges{};
        for (u32 i = 0; i < 3; ++i) {
            const GsVertex& from = v[i];
            const GsVertex& to = v[(i + 1) % 3];
            Edge& e = edges[i];
            e.ax = from.x;
            e.ay = from.y;
            e.ex = s64{to.x} - from.x;
            e.ey = s64{to.y} - from.y;
            const s64 mx = e.ex < 0 ? -e.ex : e.ex;
            const s64 my = e.ey < 0 ? -e.ey : e.ey;
            e.steep = my >= mx;
            e.major = e.steep ? my : mx;
            e.low = e.steep ? std::min<s64>(from.y, to.y) : std::min<s64>(from.x, to.x);
            e.high = e.steep ? std::max<s64>(from.y, to.y) : std::max<s64>(from.x, to.x);
        }
        const s32 x0 = std::min({v[0].x, v[1].x, v[2].x}) / 16 - 1;
        const s32 x1 = std::max({v[0].x, v[1].x, v[2].x}) / 16 + 1;
        const s32 y0 = std::max(std::min({v[0].y, v[1].y, v[2].y}) / 16 - 1, scissor_y0_);
        const s32 y1 = std::min(std::max({v[0].y, v[1].y, v[2].y}) / 16 + 1, scissor_y1_);
        for (s32 y = y0; y <= y1; ++y) {
            if (!band_.owns(y)) {
                continue;
            }
            const GsSpan span = y >= triangle.first_row() && y <= triangle.last_row()
                                    ? triangle.row(y)
                                    : GsSpan{1, 0};
            for (s32 x = std::max(x0, scissor_x0_); x <= std::min(x1, scissor_x1_); ++x) {
                const bool own = !span.empty() && x >= span.first && x <= span.last;
                s64 coverage = 128;
                bool beside = own;
                for (const Edge& e : edges) {
                    if (own) {
                        break;
                    }
                    if (e.major == 0) {
                        continue;
                    }
                    const s64 inside =
                        (e.ex * (s64{y} * 16 - e.ay) - e.ey * (s64{x} * 16 - e.ax)) * orientation;
                    if (inside >= 0 || inside <= -16 * e.major) {
                        continue;
                    }
                    const s64 along_edge = s64{e.steep ? y : x} * 16;
                    if (along_edge < e.low || along_edge > e.high) {
                        continue;
                    }
                    beside = true;
                    coverage =
                        std::min(coverage, floor_div(2048 * e.major + 128 * inside, 16 * e.major));
                }
                if (!beside || coverage <= 0) {
                    continue;
                }
                f.x = x;
                f.y = y;
                f.z = static_cast<u32>(shading.depth_at(x, y));
                f.fog = static_cast<s32>(shading.at(4, x, y));
                if (p_.gouraud) {
                    f.color = Rgba{static_cast<s32>(shading.at(0, x, y)),
                                   static_cast<s32>(shading.at(1, x, y)),
                                   static_cast<s32>(shading.at(2, x, y)),
                                   static_cast<s32>(shading.at(3, x, y))};
                }
                if (p_.textured) {
                    place(f, s.at(x, y), exponent_s, t.at(x, y), exponent_t, q.at(x, y),
                          lod_matters_ ? q.at(x | 1, y & ~1) : 0, exponent_q,
                          shading.coordinate_at(0, x, y), shading.coordinate_at(1, x, y));
                }
                f.coverage = static_cast<s32>(coverage);
                f.fringe = !own;
                shade(f);
            }
        }
    }

    Rgba expand_alpha(Rgba c, Psm psm, bool stencil_bit) const {
        const bool black = c.r == 0 && c.g == 0 && c.b == 0;

        if (has_no_alpha(psm)) {
            c.a = black_is_clear_ && black ? 0 : texa_alpha0_;
        } else if (is_16_bit(psm)) {
            c.a = stencil_bit ? texa_alpha1_ : (black_is_clear_ && black ? 0 : texa_alpha0_);
        }
        return c;
    }

    Rgba clut_color(u32 index) const {
        const u32 entry = clut_[index & 0xFF];

        if (is_16_bit(clut_format_)) {
            const Rgba c = unpack_ct16(entry);
            return expand_alpha(c, clut_format_, (entry >> 15) != 0);
        }
        return unpack_ct32(entry);
    }

    Rgba texel(const Mip& mip, s32 u, s32 v) const {
        const s32 x = wrap(u, mip.width, clamp_mode_u_, mip.u_minimum, mip.u_maximum);
        const s32 y = wrap(v, mip.height, clamp_mode_v_, mip.v_minimum, mip.v_maximum);
        return texel_at(mip, x, y);
    }

    Rgba texel_at(const Mip& mip, s32 x, s32 y) const {
        const u32 raw = mip.view.read(static_cast<u32>(x), static_cast<u32>(y));

        switch (tex_psm_) {
        case Psm::Ct32:
        case Psm::Z32: return unpack_ct32(raw);
        case Psm::Ct24:
        case Psm::Z24: return expand_alpha(unpack_ct32(raw), tex_psm_, false);
        case Psm::Ct16:
        case Psm::Ct16s:
        case Psm::Z16:
        case Psm::Z16s: return expand_alpha(unpack_ct16(raw), tex_psm_, (raw >> 15) != 0);
        case Psm::T4:
        case Psm::T4hl:
        case Psm::T4hh: return clut_color(raw + clut_offset_);
        default: return clut_color(raw);
        }
    }

    // Samples one mip level. Coordinates are in sixteenths of a level 0 texel, and texel
    // centres sit half a texel in, so filtering starts half a texel back, and its weights are
    // the four bits below the texel.
    Rgba sample_level(u32 level, s32 u, s32 v, bool linear) const {
        const Mip& mip = mips_[level];
        const s32 level_u = u >> level;
        const s32 level_v = v >> level;

        if (!linear) {
            return texel(mip, level_u >> 4, level_v >> 4);
        }

        const s32 fu = level_u - 8;
        const s32 fv = level_v - 8;
        const s32 iu = fu >> 4;
        const s32 iv = fv >> 4;
        const s32 wu = fu & 15;
        const s32 wv = fv & 15;

        // With REPEAT, a PS2 wraps the second texel at level 0's size, not the level's, so at a
        // smaller level it can read just past the level's edge (docs/hardware/gs-hardware.md).
        const auto pair = [](s32 i, s32 size, s32 first_size, u32 mode, s32 minimum, s32 maximum) {
            const s32 first = wrap(i, size, mode, minimum, maximum);
            return std::array<s32, 2>{first, mode == 0 ? (first + 1) & (first_size - 1)
                                                       : wrap(i + 1, size, mode, minimum, maximum)};
        };
        const auto xs =
            pair(iu, mip.width, mips_[0].width, clamp_mode_u_, mip.u_minimum, mip.u_maximum);
        const auto ys =
            pair(iv, mip.height, mips_[0].height, clamp_mode_v_, mip.v_minimum, mip.v_maximum);
        const Rgba c00 = texel_at(mip, xs[0], ys[0]);
        const Rgba c10 = texel_at(mip, xs[1], ys[0]);
        const Rgba c01 = texel_at(mip, xs[0], ys[1]);
        const Rgba c11 = texel_at(mip, xs[1], ys[1]);

        const auto filter = [&](s32 a, s32 b, s32 c, s32 d) {
            const s32 top = a * (16 - wu) + b * wu;
            const s32 bottom = c * (16 - wu) + d * wu;
            return (top * (16 - wv) + bottom * wv) >> 8;
        };

        return {filter(c00.r, c10.r, c01.r, c11.r), filter(c00.g, c10.g, c01.g, c11.g),
                filter(c00.b, c10.b, c01.b, c11.b), filter(c00.a, c10.a, c01.a, c11.a)};
    }

    // With a level of detail of 0 or less, the texture is magnified; past it, minified, by
    // TEX1's filter, from the nearest level or blending the two around it. Without mipmaps (MXL
    // of 0), a PS2 filters by MMAG at any level of detail, whatever MMIN says (gs-probe's
    // game-filters: 1,091 pixels differing to 414, the rest the level of detail's own).
    Rgba sample(const Fragment& f) const {
        const s32 lod = f.lod;
        if (lod <= 0 || last_level_ == 0) {
            return sample_level(0, f.u, f.v, magnify_linear_);
        }

        const u32 mode = minify_mode_;
        if (mode <= 1) {
            return sample_level(0, f.u, f.v, mode == 1);
        }

        const bool linear = mode >= 4;
        const s32 clamped = std::min(lod, static_cast<s32>(last_level_) * 16);
        if (mode == 2 || mode == 4) {
            return sample_level(static_cast<u32>((clamped + 8) >> 4), f.u, f.v, linear);
        }

        const auto lower = static_cast<u32>(clamped >> 4);
        const u32 upper = std::min(lower + 1, last_level_);
        const s32 weight = clamped & 15;

        const Rgba a = sample_level(lower, f.u, f.v, linear);
        const Rgba b = sample_level(upper, f.u, f.v, linear);
        const auto blend_levels = [weight](s32 x, s32 y) {
            return (x * (16 - weight) + y * weight) >> 4;
        };

        return {blend_levels(a.r, b.r), blend_levels(a.g, b.g), blend_levels(a.b, b.b),
                blend_levels(a.a, b.a)};
    }

    // The texture function, from TEX0.TFX and TCC.
    Rgba apply_texture(const Rgba& vertex, const Rgba& t) const {
        const auto modulate = [](s32 a, s32 b) { return std::min((a * b) >> 7, 255); };

        switch (texture_function_) {
        case 0: // MODULATE
            return {modulate(vertex.r, t.r), modulate(vertex.g, t.g), modulate(vertex.b, t.b),
                    texture_alpha_ ? modulate(vertex.a, t.a) : vertex.a};
        case 1: // DECAL
            return {t.r, t.g, t.b, texture_alpha_ ? t.a : vertex.a};
        default: { // HIGHLIGHT and HIGHLIGHT2
            const auto highlight = [&](s32 a, s32 b) {
                return std::min(((a * b) >> 7) + vertex.a, 255);
            };
            const s32 alpha = texture_function_ == 2 ? std::min(t.a + vertex.a, 255) : t.a;
            return {highlight(vertex.r, t.r), highlight(vertex.g, t.g), highlight(vertex.b, t.b),
                    texture_alpha_ ? alpha : vertex.a};
        }
        }
    }

    // Measured on a PS2: the fog colour weighs 256 - F, not 255 - F, and the sum rounds down
    // once. See docs/hardware/gs-hardware.md.
    Rgba apply_fog(const Rgba& c, s32 fog) const {
        const auto mix = [&](s32 color, s32 distant) {
            return (fog * color + (256 - fog) * distant) >> 8;
        };
        return {mix(c.r, fog_r_), mix(c.g, fog_g_), mix(c.b, fog_b_), c.a};
    }

    bool alpha_passes(s32 a) const {
        const s32 reference = alpha_reference_;

        switch (alpha_method_) {
        case 0: return false;
        case 1: return true;
        case 2: return a < reference;
        case 3: return a <= reference;
        case 4: return a == reference;
        case 5: return a >= reference;
        case 6: return a > reference;
        default: return a != reference;
        }
    }

    u32 read_frame(s32 x, s32 y) const {
        const u32 raw = frame_surface_.read(static_cast<u32>(x), static_cast<u32>(y));
        if (frame_16_bit_) {
            return pack_ct32(unpack_ct16(raw));
        }
        return frame_no_alpha_ ? raw | (opaque_alpha << 24) : raw;
    }

    void write_frame(s32 x, s32 y, u32 value) {
        frame_surface_.write(static_cast<u32>(x), static_cast<u32>(y),
                             frame_16_bit_ ? pack_ct16(value) : value);
    }

    bool destination_alpha_passes(u32 destination) const {
        return !destination_alpha_test_ || bit(destination, 31) == destination_alpha_wanted_;
    }

    bool depth_passes(s32 x, s32 y, u32 z) const {
        const auto stored = [&] {
            u32 zx = static_cast<u32>(x), zy = static_cast<u32>(y);
            if (z_folded_) {
                fold_z(zx, zy);
            }
            return z_surface_.read(zx, zy);
        };

        switch (depth_method_) {
        case 0: return false;
        case 1: return true;
        case 2: return z >= stored();
        default: return z > stored();
        }
    }

    s32 blend_channel(s32 source, s32 destination, s32 alpha) const {
        const auto choose = [&](u32 selector) {
            return selector == 0 ? source : (selector == 1 ? destination : 0);
        };
        const s32 difference = choose(blend_a_) - choose(blend_b_);
        return ((difference * alpha) >> 7) + choose(blend_d_);
    }

    Rgba blend(const Rgba& source, const Rgba& destination) const {
        s32 alpha = 0;

        switch (blend_c_) {
        case 0: alpha = source.a; break;
        case 1: alpha = destination.a; break;
        default: alpha = blend_fix_; break;
        }

        return {blend_channel(source.r, destination.r, alpha),
                blend_channel(source.g, destination.g, alpha),
                blend_channel(source.b, destination.b, alpha), source.a};
    }

    s32 finish_channel(s32 value) const {
        return clamp_colors_ ? std::clamp(value, 0, 255) : value & 0xFF;
    }

    Rgba finish_color(Rgba c, s32 x, s32 y) const {
        if (dither_) {
            const unsigned shift = static_cast<unsigned>((y & 3) * 16 + (x & 3) * 4);
            const auto entry = static_cast<u32>((p_.dimx >> shift) & 7);
            const s32 offset = sign_extend<3>(entry);
            c.r += offset;
            c.g += offset;
            c.b += offset;
        }
        return {finish_channel(c.r), finish_channel(c.g), finish_channel(c.b), c.a};
    }

    void shade(const Fragment& f) {
        if (f.x < scissor_x0_ || f.x > scissor_x1_ || f.y < scissor_y0_ || f.y > scissor_y1_ ||
            !band_.owns(f.y)) {
            return;
        }

        if ((scan_mask_ == 2 && (f.y & 1) == 0) || (scan_mask_ == 3 && (f.y & 1) != 0)) {
            return;
        }

        Rgba color = f.color;

        if (p_.textured) {
            color = apply_texture(color, sample(f));
        }
        if (p_.fogged) {
            color = apply_fog(color, f.fog);
        }

        bool write_color = true;
        bool write_alpha = true;
        bool write_depth = z_write_;

        if (alpha_test_ && !alpha_passes(color.a)) {
            switch (alpha_fail_) {
            case 0: return;
            case 1: write_depth = false; break;
            case 2: write_color = false; break;
            default:
                write_alpha = false;
                write_depth = false;
                break;
            }
        }

        const u32 destination = read_frame(f.x, f.y);

        if (!destination_alpha_passes(destination)) {
            return;
        }

        const u32 z = std::min(f.z, z_limit_);

        if (depth_test_ && !depth_passes(f.x, f.y, z)) {
            return;
        }

        if (f.fringe) {
            write_depth = false; // AA1's edges are tested against Z but don't write it (cube,
                                 // z-antialiased-2)
        }
        if (write_depth) {
            u32 zx = static_cast<u32>(f.x), zy = static_cast<u32>(f.y);
            if (z_folded_) {
                fold_z(zx, zy);
            }
            z_surface_.write(zx, zy, z);
        }

        if (!write_color) {
            return;
        }

        const bool per_pixel_off = per_pixel_blend_ && color.a < static_cast<s32>(opaque_alpha);
        // AA1 with ABE blends with the pixel's own alpha, except that an edge's pixel whose alpha
        // is 0x80 takes its coverage instead, to blend with and to write (game-primitives'
        // textured cells, whose texture's alpha is 0x80).
        if (antialiased_ && p_.blended && f.fringe && color.a == 0x80) {
            color.a = f.coverage;
        }
        if (p_.blended && !per_pixel_off) {
            color = blend(color, unpack_ct32(destination));
        } else if (antialiased_ && !p_.blended) {
            // AA1 without ABE blends as ALPHA says all the same, with the coverage where the
            // pixel's own alpha would be, and writes the coverage as alpha; with ABE it blends
            // with its own alpha and leaves the coverage out (gs-probe's antialiased, and
            // game-primitives for ALPHA's part).
            color.a = f.coverage;
            color = blend(color, unpack_ct32(destination));
        }

        color = finish_color(color, f.x, f.y);

        if (force_alpha_) {
            color.a |= static_cast<s32>(opaque_alpha);
        }

        u32 mask = frame_mask_;
        if (!write_alpha) {
            mask |= 0xFF000000;
        }

        write_frame(f.x, f.y, (pack_ct32(color) & ~mask) | (destination & mask));
    }

    const GsPrimitive& p_;
    Vram& vram_;
    const Vram& textures_;
    const GsClut& clut_;
    GsBand band_;
    VramSurface frame_surface_;
    VramSurface z_surface_;
    bool z_folded_ = false;
    bool antialiased_ = false;

    Psm frame_psm_;
    u32 frame_mask_;
    bool frame_16_bit_;
    bool frame_no_alpha_;

    Psm z_psm_;
    bool z_write_;
    u32 z_limit_;

    s32 scissor_x0_;
    s32 scissor_x1_;
    s32 scissor_y0_;
    s32 scissor_y1_;
    u32 scan_mask_;

    bool alpha_test_;
    u32 alpha_method_;
    s32 alpha_reference_;
    u32 alpha_fail_;
    bool destination_alpha_test_;
    bool destination_alpha_wanted_;
    bool depth_test_;
    u32 depth_method_;

    u32 blend_a_;
    u32 blend_b_;
    u32 blend_c_;
    u32 blend_d_;
    s32 blend_fix_;
    bool per_pixel_blend_;
    bool clamp_colors_;
    bool force_alpha_;
    bool dither_;

    s32 fog_r_;
    s32 fog_g_;
    s32 fog_b_;

    Psm tex_psm_;
    u32 tex_base_;
    u32 tex_width_;
    s32 tex_w_;
    s32 tex_h_;
    bool texture_alpha_;
    u32 texture_function_;
    Psm clut_format_;
    u32 clut_offset_;
    u32 clamp_mode_u_;
    u32 clamp_mode_v_;
    s32 texa_alpha0_;
    s32 texa_alpha1_;
    bool black_is_clear_;

    bool magnify_linear_;
    u32 minify_mode_;
    u32 last_level_;
    bool lod_fixed_;
    s32 lod_k_; // Sixteenths of a level
    u32 lod_shift_;
    u32 tex_w_log2_;
    u32 tex_h_log2_;
    std::array<Mip, 8> mips_{};
    bool lod_matters_ = false;
};

} // namespace

// A primitive that samples its own targets reads them as they were before it began.
void SoftwareRenderer::draw(const GsPrimitive& primitive, Vram& vram, const GsClut& clut) {
    if (texture_source_ == nullptr && samples_own_targets(primitive)) {
        copy_pages(snapshot_, vram, texture_reads(primitive));
        Draw{primitive, vram, snapshot_, clut}.run();
        return;
    }
    Draw{primitive, vram, texture_source_ != nullptr ? *texture_source_ : vram, clut}.run();
}

void SoftwareRenderer::draw_band(const GsPrimitive& primitive, Vram& vram, const GsClut& clut,
                                 GsBand band) {
    Draw{primitive, vram, texture_source_ != nullptr ? *texture_source_ : vram, clut, band}.run();
}
