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
            const s32 exponent = stq_exponent(v);
            place(f, scaled_coordinate(v.s, exponent, v.q), scaled_coordinate(v.t, exponent, v.q),
                  scaled_coordinate(v.q, exponent, v.q), exponent, s64{v.u}, s64{v.v});
        }
        return f;
    }

    // Sets a fragment's texel position and level of detail from S, T and Q, scaled, or from U and
    // V, in sixteenths; the level from lod_q, which a triangle takes once per block of pixels.
    // S, T and Q are all held at one exponent (stq_exponent()).
    void place(Fragment& f, s64 s, s64 t, s64 q, s32 exponent, s64 u, s64 v) const {
        place(f, s, t, q, q, exponent, u, v);
    }
    void place(Fragment& f, s64 s, s64 t, s64 q, s64 lod_q, s32 exponent, s64 u, s64 v) const {
        if (p_.use_uv) {
            f.u = static_cast<s32>(u);
            f.v = static_cast<s32>(v);
        } else {
            f.u = texel_coordinate(s, q, tex_w_log2_);
            f.v = texel_coordinate(t, q, tex_h_log2_);
        }
        f.lod = lod_matters_ ? level_of_detail(lod_q, exponent, lod_shift_, lod_k_, lod_fixed_) : 0;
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

        const s32 exponent = stq_exponent(a, b);
        // A line's second vertex stands for both in Q's sign, as a sprite's does; unmeasured.
        const auto held = [exponent, q = b.q](u32 value) {
            return scaled_coordinate(value, exponent, q);
        };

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
                place(f, mix(held(a.s), held(b.s)), mix(held(a.t), held(b.t)),
                      mix(held(a.q), held(b.q)), exponent, mix(a.u, b.u), mix(a.v, b.v));
            }
            if (!antialiased(p_)) {
                shade(f);
                continue;
            }
            // With AA1, each pixel within one of the line across its minor axis, measured from
            // its centre, covers 128 less 128 times that distance, rounded down (gs-probe's
            // antialiased). A pixel is drawn even where that comes to nothing, which shows with
            // ABE, where it blends by its own alpha: so two pixels at each place along the line,
            // the one a whole pixel above or right of a line through a centre among them.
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
                if (magnitude > 16 * e_major || (magnitude == 16 * e_major && distance < 0)) {
                    continue;
                }
                // A line's coverage has 7 bits: through a centre it's 127, not 128.
                const s64 coverage =
                    std::min<s64>(127, floor_div(128 * e_major - 8 * magnitude, e_major));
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
        const s32 exponent = sprite_stq_exponent(a, b);
        const s64 q = scaled_coordinate(b.q, exponent, b.q);
        // S and U step across by gradients worked out once (sprite_st_along(), sprite_along()).
        const s64 first_s = scaled_coordinate(a.s, exponent, b.q);
        const s64 step_s =
            sprite_st_gradient(first_s, scaled_coordinate(b.s, exponent, b.q), a.x, b.x);
        const s64 first_u = a.u;
        const s64 step_u = sprite_gradient(a.u, b.u, a.x, b.x);

        for (s32 y = rectangle.rows.first; y <= rectangle.rows.last; ++y) {
            if (!band_.owns(y)) {
                continue;
            }
            f.y = y;
            const s64 t = sprite_st_along(scaled_coordinate(a.t, exponent, b.q),
                                          scaled_coordinate(b.t, exponent, b.q), a.y, b.y,
                                          s64{y} * subpixels);
            const s64 v = sprite_along(a.v, b.v, a.y, b.y, s64{y} * subpixels);
            for (s32 x = rectangle.columns.first; x <= rectangle.columns.last; ++x) {
                f.x = x;
                if (textured) {
                    place(f, first_s + step_s * (s64{x} * subpixels - a.x), t, q, exponent,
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
        // Colour, fog and depth vary as the GS's own shading does, not by a plane.
        const GsShading shading = shading_of(p_);

        // S, T and Q step as the shading has them: coordinates 2, 3 and 4.
        const s32 exponent = stq_exponent(v0, v1, v2);

        const bool textured = p_.textured;
        const bool fogged = p_.fogged;
        const bool gouraud = p_.gouraud;

        // Unshaded colour, and anything not interpolated, comes from the last vertex.
        Fragment f = fragment_from(v2, 0, 0);

        if (antialiased(p_)) {
            draw_antialiased(*triangle, shading, exponent, f);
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
            // What's drawn of the row's pair, which says where the level of detail is taken.
            const bool leveled = textured && lod_matters_;
            const GsSpan upper =
                leveled ? ((y & 1) == 0 ? span : triangle->drawn_row(y - 1)) : span;
            const GsSpan lower =
                leveled ? ((y & 1) != 0 ? span : triangle->drawn_row(y + 1)) : span;
            for (s32 x = span.first; x <= span.last; ++x) {
                f.x = x;
                f.z = static_cast<u32>(shading.depth_at(x, y));
                if (fogged) {
                    f.fog = static_cast<s32>(shading.at(4, x, y));
                }
                if (textured) {
                    const s64 lod_q =
                        lod_matters_ ? shading.level_of_detail_q_at(x, y, upper, lower) : 0;
                    place(f, shading.coordinate_at(2, x, y), shading.coordinate_at(3, x, y),
                          shading.coordinate_at(4, x, y), lod_q, exponent,
                          shading.coordinate_at(0, x, y), shading.coordinate_at(1, x, y));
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

    // With AA1, a triangle also draws a fringe: for each edge, at each place along its major
    // axis, the one pixel whose centre is nearest outside it across its minor axis, covering 128
    // less 128 times that distance, rounded down, which may be nothing. A centre exactly on an
    // edge that isn't a top or left one is that edge's pixel there, and one a whole pixel
    // outside a top or left edge is too. The edge's run goes a pixel past each of its ends, and
    // the pixel must pass the other two edges' own tests, which is what settles the corners. As
    // PCSX2's software renderer chooses them, which gs-probe's antialiased suites bear out:
    // every pixel but one with ABE. Its own pixels and these go row by row together, as the
    // GPU's do, which matters where rows share Z (z_folded()).
    void draw_antialiased(const GsTriangle& triangle, const GsShading& shading, s32 exponent,
                          Fragment f) {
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
            bool top_left; // A sample exactly on it counts as inside
            // How a console steps along it in blocks for its fringe's coverage
            // (edge_coverage()), as it does a steep edge that's the triangle's tallest and a
            // shallow one that isn't: `stepped`.
            bool stepped;
            bool inward_positive; // The inside is right of a steep edge, or below a shallow one
            s64 slope;            // Minor over major, to the nearest 1/2^17 of a pixel
            s64 coarse;           // The slope rounded away from 0 to 1/2^11
            s64 outer_minor, outer_major; // Its vertex furthest out across it, in sixteenths
            s32 group;                    // A column its groups of four columns start at
            s32 reference_column;         // The column of a group that's on the line
            s32 reference_row;            // The row of a pair that is: 0 the even one
            s64 shortfall;                // What a pixel inward comes short of 2048 by
            // A steep edge that isn't the tallest steps its own way (minor_coverage()).
            bool minor_stepped;
            bool upper;      // It runs down to the triangle's middle vertex, not from it
            s64 minor_slope; // dx/dy in 1/2^17 of a pixel, rounded as that way has it
            s64 minor_start; // Its line at the opposite vertex's row, in 1/2^21 of a pixel
            s64 opposite_y;  // That vertex's y, in sixteenths
            // A shallow edge that is the tallest steps plainly from its inner end
            // (tall_coverage()).
            bool tall_stepped;
            s64 tall_slope;       // dy/dx in 1/2^17 of a pixel, cut toward 0
            s64 inner_x, inner_y; // The lower end of a top edge, the upper of a bottom one
        };
        std::array<Edge, 3> edges{};
        const s64 height = std::max({v[0].y, v[1].y, v[2].y}) - std::min({v[0].y, v[1].y, v[2].y});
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
            // A top edge is level with the inside below it, a left edge has it to the right: the
            // third vertex says which.
            const GsVertex& third = v[(i + 2) % 3];
            const s64 across = (s64{third.x} - e.ax) * e.ey;
            const s64 down = (s64{third.y} - e.ay) * e.ex;
            e.top_left = e.ey == 0 ? third.y > from.y : e.ey > 0 ? across > down : across < down;

            const s64 major_step = e.steep ? e.ey : e.ex;
            const s64 minor_step = e.steep ? e.ex : e.ey;
            if (major_step == 0) {
                continue;
            }
            e.stepped = e.steep == (my == height);
            e.inward_positive = (e.steep ? -e.ey : e.ex) * orientation > 0;
            const s64 numerator = (major_step < 0 ? -minor_step : minor_step) * (s64{1} << 17);
            const s64 magnitude = numerator < 0 ? -numerator : numerator;
            const s64 rounded = (2 * magnitude + e.major) / (2 * e.major);
            e.slope = numerator < 0 ? -rounded : rounded;
            const s64 up = (rounded + 63) / 64 * 64;
            e.coarse = numerator < 0 ? -up : up;
            const s64 from_minor = e.steep ? from.x : from.y;
            const s64 to_minor = e.steep ? to.x : to.y;
            const s64 from_major = e.steep ? from.y : from.x;
            const s64 to_major = e.steep ? to.y : to.x;
            const bool from_is_outer = from_minor == to_minor
                                           ? from_major < to_major
                                           : (from_minor < to_minor) == e.inward_positive;
            e.outer_minor = from_is_outer ? from_minor : to_minor;
            e.outer_major = from_is_outer ? from_major : to_major;
            const s64 outer_x = e.steep ? e.outer_minor : e.outer_major;
            const s64 other_major = from_is_outer ? to_major : from_major;
            const bool left_end = e.steep ? e.inward_positive : e.outer_major < other_major;
            const bool top_end = e.steep ? e.outer_major < other_major : e.inward_positive;
            e.group = static_cast<s32>((floor_div(outer_x, 16) + (left_end ? 1 : 2)) & ~s64{1});
            e.reference_column = left_end ? 2 : 1;
            e.reference_row = top_end ? 0 : 1;
            e.shortfall = (e.major & (e.major - 1)) == 0 ? 0 : 1;

            e.minor_stepped = e.steep && my != height;
            if (e.minor_stepped) {
                // Top to bottom, the edge runs (dx, dy), dy positive.
                const GsVertex& top = e.ey > 0 ? from : to;
                const s64 dx = e.ey > 0 ? e.ex : -e.ex;
                e.upper = third.y > top.y;
                // The slope goes to the nearest unit when the edge's outermost vertex is the
                // triangle's middle one, and is cut toward 0 when it's the one the tallest
                // edge shares.
                const bool outer_is_top = (dx > 0) == e.inward_positive;
                const s64 size = (dx < 0 ? -dx : dx) * (s64{1} << 17);
                const s64 whole = outer_is_top != e.upper ? (2 * size + my) / (2 * my) : size / my;
                e.minor_slope = dx < 0 ? -whole : whole;
                // The line is the edge's own where it crosses the opposite vertex's row, three
                // units of 1/2^17 further inward.
                e.opposite_y = third.y;
                e.minor_start = s64{top.x} * (s64{1} << 17) +
                                floor_div((s64{third.y} - top.y) * dx * (s64{1} << 17), my) +
                                (e.inward_positive ? 48 : -48);
            }
        }
        for (u32 i = 0; i < 3; ++i) {
            Edge& e = edges[i];
            e.tall_stepped = e.major != 0 && !e.steep && (e.ey < 0 ? -e.ey : e.ey) == height;
            if (e.tall_stepped) {
                // Left to right, the edge runs (dx, dy), dx positive.
                const s64 dy = e.ex > 0 ? e.ey : -e.ey;
                const s64 whole = (dy < 0 ? -dy : dy) * (s64{1} << 17) / e.major;
                e.tall_slope = dy < 0 ? -whole : whole;
                const bool from_is_lower = e.ey < 0;
                const bool from_is_inner = from_is_lower == e.inward_positive;
                e.inner_x = from_is_inner ? e.ax : e.ax + e.ex;
                e.inner_y = from_is_inner ? e.ay : e.ay + e.ey;
            }
        }
        // And for a shallow edge that is the tallest: one line from its inner end, column by
        // column, with nothing in blocks.
        const auto tall_coverage = [&](const Edge& e, s32 x, s32 y) {
            const s64 line = e.inner_y * (s64{1} << 17) + (s64{x} * 16 - e.inner_x) * e.tall_slope;
            const s64 covered = e.inward_positive ? 2048 * (s64{y} + 1) + floor_div(-line, 1024)
                                                  : floor_div(line, 1024) - 2048 * (s64{y} - 1);
            return std::clamp<s64>(floor_div(covered, 16), 0, 128);
        };
        // The same for a steep edge that isn't the triangle's tallest: rows in pairs, the row
        // nearer the middle vertex on a line that starts from the opposite vertex's row, the
        // other row a slope rounded inward to 1/2^11 from it, and nothing short across.
        const auto minor_coverage = [&](const Edge& e, s32 x, s32 y) {
            const s64 s = e.minor_slope;
            const s64 down = floor_div(s, 64) * 64;
            const s64 up = -floor_div(-s, 64) * 64;
            const s32 row = e.upper ? y | 1 : y & ~1;
            s64 line = e.minor_start + (s64{row} * 16 - e.opposite_y) * s;
            if (y != row) {
                // The even row above the line's odd one, or the odd row under its even one.
                line += e.upper ? -(e.inward_positive ? down : up) * 16
                                : (e.inward_positive ? up : down) * 16;
            }
            const s64 covered = e.inward_positive ? 2048 * (s64{x} + 1) + floor_div(-line, 1024)
                                                  : floor_div(line, 1024) - 2048 * (s64{x} - 1);
            return std::clamp<s64>(floor_div(covered, 16), 0, 128);
        };
        // An edge's coverage of its fringe pixel (x, y), of 128, as a console steps it (GS
        // hardware, "Antialiasing"): pixels in blocks of four columns and two rows, one of each
        // block on the edge's own line and the others reckoned from it with a coarser slope
        // along the edge and a pixel that's 2047/2048 of one across it.
        const auto edge_coverage = [&](const Edge& e, s32 x, s32 y) {
            const s32 k = (x - e.group) & 3;
            s64 line = 0;  // The edge's minor coordinate there, in 1/2^21 of a pixel
            s64 steps = 0; // Pixels inward of the block's reference, across the edge
            if (e.steep) {
                const s32 row = (y & ~1) | e.reference_row;
                line = e.outer_minor * (s64{1} << 17) + (s64{row} * 16 - e.outer_major) * e.slope +
                       (y - row) * e.coarse * 16;
                steps = e.inward_positive ? k - e.reference_column : e.reference_column - k;
            } else {
                const s32 column = x - k + e.reference_column;
                line = e.outer_minor * (s64{1} << 17) +
                       (s64{column} * 16 - e.outer_major) * e.slope +
                       (k - e.reference_column) * e.coarse * 16;
                steps = e.inward_positive ? (y & 1) - e.reference_row : e.reference_row - (y & 1);
            }
            const s64 pixel = e.steep ? x : y;
            const s64 covered =
                e.inward_positive
                    ? 2048 * (pixel + 1) + floor_div(-line, 1024) - e.shortfall * steps
                    : floor_div(line, 1024) - 2048 * (pixel - 1) - e.shortfall * steps;
            return std::clamp<s64>(floor_div(covered, 16), 0, 128);
        };
        const s64 least_x = std::min({v[0].x, v[1].x, v[2].x});
        const s64 most_x = std::max({v[0].x, v[1].x, v[2].x});
        const s64 least_y = std::min({v[0].y, v[1].y, v[2].y});
        const s64 most_y = std::max({v[0].y, v[1].y, v[2].y});
        const s32 x0 = static_cast<s32>(least_x / 16 - 1);
        const s32 x1 = static_cast<s32>(most_x / 16 + 1);
        const s32 y0 = std::max(static_cast<s32>(least_y / 16 - 1), scissor_y0_);
        const s32 y1 = std::min(static_cast<s32>(most_y / 16 + 1), scissor_y1_);
        const auto inside_of = [&](const Edge& e, s32 x, s32 y) {
            return (e.ex * (s64{y} * 16 - e.ay) - e.ey * (s64{x} * 16 - e.ax)) * orientation;
        };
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
                // The fringe keeps to whole pixels around the triangle across, and to a pixel
                // above and below it.
                const bool near = s64{x} * 16 >= floor_div(least_x, 16) * 16 &&
                                  s64{x} * 16 <= -floor_div(-most_x, 16) * 16 &&
                                  s64{y} * 16 >= least_y - 16 && s64{y} * 16 <= most_y + 16;
                for (u32 i = 0; i < 3 && !own && near; ++i) {
                    const Edge& e = edges[i];
                    if (e.major == 0) {
                        continue;
                    }
                    const s64 inside = inside_of(e, x, y);
                    const bool nearest_outside = e.top_left ? inside < 0 && inside >= -16 * e.major
                                                            : inside <= 0 && inside > -16 * e.major;
                    const s64 along_edge = s64{e.steep ? y : x} * 16;
                    if (!nearest_outside || along_edge < e.low - 16 || along_edge > e.high + 16) {
                        continue;
                    }
                    const auto passes = [&](const Edge& other) {
                        const s64 in = inside_of(other, x, y);
                        return in > 0 || (in == 0 && other.top_left);
                    };
                    if (!passes(edges[(i + 1) % 3]) || !passes(edges[(i + 2) % 3])) {
                        continue;
                    }
                    beside = true;
                    const s64 edge_covers =
                        e.stepped         ? edge_coverage(e, x, y)
                        : e.minor_stepped ? minor_coverage(e, x, y)
                        : e.tall_stepped  ? tall_coverage(e, x, y)
                                          : floor_div(2048 * e.major + 128 * inside, 16 * e.major);
                    coverage = std::min(coverage, edge_covers);
                }
                if (!beside) {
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
                    place(f, shading.coordinate_at(2, x, y), shading.coordinate_at(3, x, y),
                          shading.coordinate_at(4, x, y),
                          lod_matters_
                              ? shading.level_of_detail_q_at(x, y, triangle.drawn_row(y & ~1),
                                                             triangle.drawn_row(y | 1))
                              : 0,
                          exponent, shading.coordinate_at(0, x, y), shading.coordinate_at(1, x, y));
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
        if (!linear) {
            return texel(mip, nearest_coordinate(u, level) >> 4, nearest_coordinate(v, level) >> 4);
        }

        const s32 fu = filter_coordinate(u, level);
        const s32 fv = filter_coordinate(v, level);
        const s32 iu = fu >> 4;
        const s32 iv = fv >> 4;
        const s32 wu = fu & 15;
        const s32 wv = fv & 15;

        // With REPEAT, a PS2 wraps the second texel at 8 texels where the level is smaller than
        // that: a texture, or a level of one, 1, 2 or 4 texels across reads just past its edge
        // (docs/hardware/gs-hardware.md, "Mipmaps").
        const auto pair = [](s32 i, s32 size, u32 mode, s32 minimum, s32 maximum) {
            const s32 first = wrap(i, size, mode, minimum, maximum);
            return std::array<s32, 2>{first, mode == 0 ? (first + 1) & (std::max(size, 8) - 1)
                                                       : wrap(i + 1, size, mode, minimum, maximum)};
        };
        const auto xs = pair(iu, mip.width, clamp_mode_u_, mip.u_minimum, mip.u_maximum);
        const auto ys = pair(iv, mip.height, clamp_mode_v_, mip.v_minimum, mip.v_maximum);
        const Rgba c00 = texel_at(mip, xs[0], ys[0]);
        const Rgba c10 = texel_at(mip, xs[1], ys[0]);
        const Rgba c01 = texel_at(mip, xs[0], ys[1]);
        const Rgba c11 = texel_at(mip, xs[1], ys[1]);

        // Across first, each row cut to a whole number, then down: with four texels that all
        // differ, one shift at the end is a step too high in two pixels of three
        // (experiments/models/bilinear-order.py).
        const auto filter = [&](s32 a, s32 b, s32 c, s32 d) {
            const s32 top = (a * (16 - wu) + b * wu) >> 4;
            const s32 bottom = (c * (16 - wu) + d * wu) >> 4;
            return (top * (16 - wv) + bottom * wv) >> 4;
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

        // AA1's coverage takes the alpha's place before the alpha test, not only in the blend:
        // PS2SDK's cube draws with a test of alpha against 0, and a PS2 leaves alone the pixels
        // of its fringe that cover nothing (frame-cube). Without ABE the coverage is the alpha,
        // to test, to blend by as ALPHA says all the same, and to write. With ABE a pixel keeps
        // its own alpha, except that an edge's pixel whose alpha is 0x80 takes its coverage
        // (gs-probe's antialiased, and game-primitives' textured cells, whose texture's alpha is
        // 0x80).
        const bool per_pixel_off = per_pixel_blend_ && color.a < static_cast<s32>(opaque_alpha);
        if (antialiased_ && (!p_.blended || (f.fringe && color.a == 0x80))) {
            color.a = f.coverage;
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

        if ((p_.blended && !per_pixel_off) || (antialiased_ && !p_.blended)) {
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
