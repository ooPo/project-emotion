#include "gs/software_renderer.h"

#include "common/bits.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <limits>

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
    double s;
    double t;
    double q;
    double u;
    double v;
};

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

float as_float(u32 bits_value) {
    return std::bit_cast<float>(bits_value);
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

// Rounds a quotient down, for a positive divisor.
s64 floor_divide(s64 dividend, s64 divisor) {
    return dividend >= 0 ? dividend / divisor : -((-dividend + divisor - 1) / divisor);
}

// One value at each of a triangle's three vertices, to blend by weights that sum to one.
struct Corners {
    double at[3];

    double mix(const double (&w)[3]) const { return w[0] * at[0] + w[1] * at[1] + w[2] * at[2]; }
};

// Draws one primitive. Every register field it depends on is decoded once, when it's made, and
// each pixel reads them from here.
class Draw {
public:
    Draw(const GsPrimitive& primitive, Vram& vram, const GsClut& clut, GsBand band = {})
        : p_{primitive}, vram_{vram}, clut_{clut}, band_{band},
          frame_surface_{
              vram.surface(static_cast<Psm>(bits(p_.frame, 29, 24)),
                           static_cast<u32>(bits(p_.frame, 8, 0)) * blocks_per_frame_unit,
                           static_cast<u32>(bits(p_.frame, 21, 16)))},
          z_surface_{vram.surface(static_cast<Psm>(bits(p_.zbuf, 27, 24) | 0x30),
                                  static_cast<u32>(bits(p_.zbuf, 8, 0)) * blocks_per_frame_unit,
                                  static_cast<u32>(bits(p_.frame, 21, 16)))} {
        frame_psm_ = static_cast<Psm>(bits(p_.frame, 29, 24));
        frame_mask_ = static_cast<u32>(p_.frame >> 32);
        frame_16_bit_ = is_16_bit(frame_psm_);
        frame_no_alpha_ = has_no_alpha(frame_psm_);

        z_psm_ = static_cast<Psm>(bits(p_.zbuf, 27, 24) | 0x30);
        z_write_ = !bit(p_.zbuf, 32);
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
        lod_k_ = sign_extend<12>(static_cast<u32>(bits(p_.tex1, 43, 32))) / 16.0;
        lod_scale_ = 1 << static_cast<u32>(bits(p_.tex1, 20, 19));

        if (p_.textured) {
            // Each level the texture can use, looked up once rather than for every sample.
            for (u32 level = 0; level <= last_level_; ++level) {
                mips_[level] = mip_level(level);
            }

            // With no levels beyond the first, and the same filter both ways, every sample reads
            // level 0 alike, whatever the level of detail.
            const bool minify_linear = minify_mode_ == 1 || minify_mode_ >= 4;
            lod_matters_ = last_level_ != 0 || magnify_linear_ != minify_linear;
        }
    }

    u64 run() {
        switch (p_.type) {
        case GsPrimitiveType::Point: draw_point(); break;
        case GsPrimitiveType::Line:
        case GsPrimitiveType::LineStrip: draw_line(); break;
        case GsPrimitiveType::Sprite: draw_sprite(); break;
        default: draw_triangle(); break;
        }
        return pixels_written_;
    }

private:
    Fragment fragment_from(const GsVertex& v, s32 x, s32 y) const {
        return {x,
                y,
                v.z,
                Rgba{v.r, v.g, v.b, v.a},
                v.fog,
                as_float(v.s),
                as_float(v.t),
                as_float(v.q),
                v.u / 16.0,
                v.v / 16.0};
    }

    void draw_point() {
        const GsVertex& v = p_.vertices[0];
        shade(fragment_from(v, (v.x + subpixels / 2) >> 4, (v.y + subpixels / 2) >> 4));
    }

    // A line covers the pixels it passes through, without its end point, so strips join cleanly.
    void draw_line() {
        const GsVertex& a = p_.vertices[0];
        const GsVertex& b = p_.vertices[1];

        const s32 x0 = (a.x + subpixels / 2) >> 4;
        const s32 y0 = (a.y + subpixels / 2) >> 4;
        const s32 x1 = (b.x + subpixels / 2) >> 4;
        const s32 y1 = (b.y + subpixels / 2) >> 4;

        const s32 steps = std::max(std::abs(x1 - x0), std::abs(y1 - y0));

        for (s32 step = 0; step < steps; ++step) {
            const double t = static_cast<double>(step) / steps;
            const s32 x = x0 + static_cast<s32>(std::lround((x1 - x0) * t));
            const s32 y = y0 + static_cast<s32>(std::lround((y1 - y0) * t));

            Fragment f = fragment_from(b, x, y);
            const auto mix = [t](double from, double to) { return from + (to - from) * t; };

            f.z = static_cast<u32>(mix(a.z, b.z));
            f.fog = static_cast<s32>(mix(a.fog, b.fog));
            f.s = mix(as_float(a.s), as_float(b.s));
            f.t = mix(as_float(a.t), as_float(b.t));
            f.q = mix(as_float(a.q), as_float(b.q));
            f.u = mix(a.u, b.u) / 16.0;
            f.v = mix(a.v, b.v) / 16.0;

            if (p_.gouraud) {
                f.color = Rgba{static_cast<s32>(mix(a.r, b.r)), static_cast<s32>(mix(a.g, b.g)),
                               static_cast<s32>(mix(a.b, b.b)), static_cast<s32>(mix(a.a, b.a))};
            }
            shade(f);
        }
    }

    void draw_sprite() {
        const GsVertex& a = p_.vertices[0];
        const GsVertex& b = p_.vertices[1];

        const s32 left = std::min(a.x, b.x);
        const s32 right = std::max(a.x, b.x);
        const s32 top = std::min(a.y, b.y);
        const s32 bottom = std::max(a.y, b.y);

        if (left == right || top == bottom) {
            return;
        }

        // Pixels sit at integer positions, and the right and bottom edges aren't drawn.
        const s32 first_x = std::max((left + subpixels - 1) >> 4, scissor_x0_);
        const s32 end_x = std::min(((right + subpixels - 1) >> 4) - 1, scissor_x1_);
        const s32 first_y = std::max((top + subpixels - 1) >> 4, scissor_y0_);
        const s32 end_y = std::min(((bottom + subpixels - 1) >> 4) - 1, scissor_y1_);

        Fragment f = fragment_from(b, 0, 0);

        const double width = b.x - a.x;
        const double height = b.y - a.y;
        const bool textured = p_.textured;

        for (s32 y = first_y; y <= end_y; ++y) {
            if (!band_.owns(y)) {
                continue;
            }
            f.y = y;
            if (textured) {
                const double ty = (y * subpixels - a.y) / height;
                f.t = as_float(a.t) + (as_float(b.t) - as_float(a.t)) * ty;
                f.v = (a.v + (static_cast<double>(b.v) - a.v) * ty) / 16.0;
            }

            for (s32 x = first_x; x <= end_x; ++x) {
                f.x = x;
                if (textured) {
                    const double tx = (x * subpixels - a.x) / width;
                    f.s = as_float(a.s) + (as_float(b.s) - as_float(a.s)) * tx;
                    f.u = (a.u + (static_cast<double>(b.u) - a.u) * tx) / 16.0;
                }
                shade(f);
            }
        }
    }

    // Covers the pixels whose centres are inside, with the top and left edges' own. Each row
    // works out where its run of pixels starts and ends, from each edge, rather than testing
    // every pixel of the bounding box, and only the values the primitive uses are interpolated.
    void draw_triangle() {
        const GsVertex* a = &p_.vertices[0];
        const GsVertex* b = &p_.vertices[1];
        const GsVertex* c = &p_.vertices[2];

        const auto cross = [](const GsVertex& from, const GsVertex& to, s64 x, s64 y) {
            return (s64{to.x} - from.x) * (y - from.y) - (s64{to.y} - from.y) * (x - from.x);
        };

        const s64 area = cross(*a, *b, c->x, c->y);
        if (area == 0) {
            return;
        }

        // Keeps a consistent winding, while the weights still follow the original vertices.
        const bool flipped = area < 0;
        if (flipped) {
            std::swap(a, b);
        }
        const double total = static_cast<double>(std::abs(area));

        const auto top_or_left = [](const GsVertex& from, const GsVertex& to) {
            const s32 dy = to.y - from.y;
            return dy < 0 || (dy == 0 && to.x > from.x);
        };

        // An edge's function falls by `step` for each pixel to the right; a pixel is inside it
        // where the function is at least `least`, which takes in zero only on top or left edges.
        struct Edge {
            const GsVertex* from;
            const GsVertex* to;
            s64 step;
            s64 least;
        };
        const auto edge = [&](const GsVertex* from, const GsVertex* to) {
            return Edge{from, to, (s64{to->y} - from->y) * subpixels,
                        top_or_left(*from, *to) ? 0 : 1};
        };
        const std::array edges{edge(a, b), edge(b, c), edge(c, a)};

        const s32 left = std::min({a->x, b->x, c->x});
        const s32 right = std::max({a->x, b->x, c->x});
        const s32 top = std::min({a->y, b->y, c->y});
        const s32 bottom = std::max({a->y, b->y, c->y});

        const s32 first_x = std::max((left + subpixels - 1) >> 4, scissor_x0_);
        const s32 last_x = std::min(right >> 4, scissor_x1_);
        const s32 first_y = std::max((top + subpixels - 1) >> 4, scissor_y0_);
        const s32 last_y = std::min(bottom >> 4, scissor_y1_);
        if (first_x > last_x) {
            return;
        }

        const GsVertex& v0 = p_.vertices[0];
        const GsVertex& v1 = p_.vertices[1];
        const GsVertex& v2 = p_.vertices[2];
        const auto corners = [&](auto field) {
            return Corners{{static_cast<double>(field(v0)), static_cast<double>(field(v1)),
                            static_cast<double>(field(v2))}};
        };
        const Corners z = corners([](const GsVertex& vertex) { return vertex.z; });
        const Corners fog = corners([](const GsVertex& vertex) { return vertex.fog; });
        const Corners s = corners([](const GsVertex& vertex) { return as_float(vertex.s); });
        const Corners t = corners([](const GsVertex& vertex) { return as_float(vertex.t); });
        const Corners q = corners([](const GsVertex& vertex) { return as_float(vertex.q); });
        const Corners u = corners([](const GsVertex& vertex) { return vertex.u; });
        const Corners v = corners([](const GsVertex& vertex) { return vertex.v; });
        const Corners red = corners([](const GsVertex& vertex) { return vertex.r; });
        const Corners green = corners([](const GsVertex& vertex) { return vertex.g; });
        const Corners blue = corners([](const GsVertex& vertex) { return vertex.b; });
        const Corners alpha = corners([](const GsVertex& vertex) { return vertex.a; });

        const bool textured = p_.textured;
        const bool needs_st = textured && !p_.use_uv;
        const bool needs_q = textured && (!p_.use_uv || lod_matters_);
        const bool needs_uv = textured && p_.use_uv;
        const bool fogged = p_.fogged;
        const bool gouraud = p_.gouraud;

        // Unshaded colour, and anything not interpolated, comes from the last vertex.
        Fragment f = fragment_from(v2, 0, 0);

        for (s32 y = first_y; y <= last_y; ++y) {
            if (!band_.owns(y)) {
                continue;
            }
            const s64 py = s64{y} * subpixels;

            // Where the row is inside all three edges.
            s64 from_x = first_x;
            s64 to_x = last_x;
            for (const Edge& e : edges) {
                const s64 at_zero = cross(*e.from, *e.to, 0, py);
                if (e.step == 0) {
                    if (at_zero < e.least) {
                        to_x = from_x - 1;
                    }
                } else if (e.step > 0) {
                    to_x = std::min(to_x, floor_divide(at_zero - e.least, e.step));
                } else {
                    from_x = std::max(from_x, -floor_divide(at_zero - e.least, -e.step));
                }
            }
            if (from_x > to_x) {
                continue;
            }

            s64 e_ab = cross(*edges[0].from, *edges[0].to, from_x * subpixels, py);
            s64 e_bc = cross(*edges[1].from, *edges[1].to, from_x * subpixels, py);
            s64 e_ca = cross(*edges[2].from, *edges[2].to, from_x * subpixels, py);
            f.y = y;

            for (s64 x = from_x; x <= to_x; ++x) {
                const double wc = static_cast<double>(e_ab) / total;
                const double wa = static_cast<double>(e_bc) / total;
                const double wb = static_cast<double>(e_ca) / total;
                const double w[3] = {flipped ? wb : wa, flipped ? wa : wb, wc};

                f.x = static_cast<s32>(x);
                f.z = static_cast<u32>(z.mix(w));
                if (fogged) {
                    f.fog = static_cast<s32>(fog.mix(w));
                }
                if (needs_st) {
                    f.s = s.mix(w);
                    f.t = t.mix(w);
                }
                if (needs_q) {
                    f.q = q.mix(w);
                }
                if (needs_uv) {
                    f.u = u.mix(w) / 16.0;
                    f.v = v.mix(w) / 16.0;
                }
                if (gouraud) {
                    f.color = Rgba{static_cast<s32>(red.mix(w)), static_cast<s32>(green.mix(w)),
                                   static_cast<s32>(blue.mix(w)), static_cast<s32>(alpha.mix(w))};
                }
                shade(f);

                e_ab -= edges[0].step;
                e_bc -= edges[1].step;
                e_ca -= edges[2].step;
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

    Mip mip_level(u32 level) const {
        const auto shrink = [level](s32 size) { return std::max(size >> level, 1); };
        const auto region = [level](u64 value) { return static_cast<s32>(value) >> level; };

        Mip mip;
        if (level == 0) {
            mip.view = vram_.view(tex_psm_, tex_base_, tex_width_);
            mip.width = tex_w_;
            mip.height = tex_h_;
        } else {
            const u64 source = level <= 3 ? p_.miptbp1 : p_.miptbp2;
            const unsigned low = ((level - 1) % 3) * 20;
            mip.view = vram_.view(tex_psm_, static_cast<u32>(bits(source, low + 13, low)),
                                  static_cast<u32>(bits(source, low + 19, low + 14)));
            mip.width = shrink(tex_w_);
            mip.height = shrink(tex_h_);
        }
        mip.u_minimum = region(bits(p_.clamp, 13, 4));
        mip.u_maximum = region(bits(p_.clamp, 23, 14));
        mip.v_minimum = region(bits(p_.clamp, 33, 24));
        mip.v_maximum = region(bits(p_.clamp, 43, 34));
        return mip;
    }

    Rgba texel(const Mip& mip, s32 u, s32 v) const {
        const s32 x = wrap(u, mip.width, clamp_mode_u_, mip.u_minimum, mip.u_maximum);
        const s32 y = wrap(v, mip.height, clamp_mode_v_, mip.v_minimum, mip.v_maximum);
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

    // Samples one mip level. Coordinates are in level 0 texels, and texel centres sit on .5.
    Rgba sample_level(u32 level, double u, double v, bool linear) const {
        const Mip& mip = mips_[level];
        const double scale = 1 << level;
        const double level_u = u / scale;
        const double level_v = v / scale;

        if (!linear) {
            return texel(mip, static_cast<s32>(std::floor(level_u)),
                         static_cast<s32>(std::floor(level_v)));
        }

        const double fu = level_u - 0.5;
        const double fv = level_v - 0.5;
        const auto iu = static_cast<s32>(std::floor(fu));
        const auto iv = static_cast<s32>(std::floor(fv));
        const auto wu = static_cast<s32>((fu - iu) * 16);
        const auto wv = static_cast<s32>((fv - iv) * 16);

        const Rgba c00 = texel(mip, iu, iv);
        const Rgba c10 = texel(mip, iu + 1, iv);
        const Rgba c01 = texel(mip, iu, iv + 1);
        const Rgba c11 = texel(mip, iu + 1, iv + 1);

        const auto filter = [&](s32 a, s32 b, s32 c, s32 d) {
            const s32 top = a * (16 - wu) + b * wu;
            const s32 bottom = c * (16 - wu) + d * wu;
            return (top * (16 - wv) + bottom * wv) >> 8;
        };

        return {filter(c00.r, c10.r, c01.r, c11.r), filter(c00.g, c10.g, c01.g, c11.g),
                filter(c00.b, c10.b, c01.b, c11.b), filter(c00.a, c10.a, c01.a, c11.a)};
    }

    double level_of_detail(double q) const {
        if (lod_fixed_) {
            return lod_k_;
        }
        const double magnitude = std::max(std::abs(q), std::numeric_limits<double>::min());
        return -std::log2(magnitude) * lod_scale_ + lod_k_;
    }

    Rgba sample(const Fragment& f) const {
        double u = f.u;
        double v = f.v;

        if (!p_.use_uv) {
            const double q = f.q != 0.0 ? f.q : 1.0;
            u = f.s / q * tex_w_;
            v = f.t / q * tex_h_;
        }

        const double lod = lod_matters_ ? level_of_detail(f.q) : 0.0;

        if (lod <= 0.0) {
            return sample_level(0, u, v, magnify_linear_);
        }

        const u32 mode = minify_mode_;

        if (mode <= 1) {
            return sample_level(0, u, v, mode == 1);
        }

        const bool linear = mode >= 4;
        const auto last_level = static_cast<double>(last_level_);
        const double clamped = std::min(lod, last_level);

        if (mode == 2 || mode == 4) {
            return sample_level(static_cast<u32>(std::floor(clamped + 0.5)), u, v, linear);
        }

        const auto lower = static_cast<u32>(std::floor(clamped));
        const u32 upper = std::min(lower + 1, last_level_);
        const auto weight = static_cast<s32>((clamped - lower) * 16);

        const Rgba a = sample_level(lower, u, v, linear);
        const Rgba b = sample_level(upper, u, v, linear);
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

    Rgba apply_fog(const Rgba& c, s32 fog) const {
        const auto mix = [&](s32 color, s32 distant) {
            return ((fog * color) >> 8) + (((255 - fog) * distant) >> 8);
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
            return z_surface_.read(static_cast<u32>(x), static_cast<u32>(y));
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

        if (write_depth) {
            z_surface_.write(static_cast<u32>(f.x), static_cast<u32>(f.y), z);
        }

        if (!write_color) {
            return;
        }

        const bool per_pixel_off = per_pixel_blend_ && color.a < static_cast<s32>(opaque_alpha);
        if (p_.blended && !per_pixel_off) {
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
        ++pixels_written_;
    }

    const GsPrimitive& p_;
    Vram& vram_;
    const GsClut& clut_;
    GsBand band_;
    VramSurface frame_surface_;
    VramSurface z_surface_;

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
    double lod_k_;
    double lod_scale_;
    std::array<Mip, 8> mips_{};
    bool lod_matters_ = false;

    u64 pixels_written_ = 0;
};

} // namespace

u64 SoftwareRenderer::draw(const GsPrimitive& primitive, Vram& vram, const GsClut& clut) {
    return Draw{primitive, vram, clut}.run();
}

u64 SoftwareRenderer::draw_band(const GsPrimitive& primitive, Vram& vram, const GsClut& clut,
                                GsBand band) {
    return Draw{primitive, vram, clut, band}.run();
}
