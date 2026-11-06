#pragma once

#include "common/types.h"
#include "gs/gs_renderer.h"

#include <optional>

// A primitive as the GPU's drawing shader takes it: which pixels it covers and how its values
// vary, set up on the CPU by the same code the software renderer draws by, so the two agree in
// every pixel. The layout matches `Primitive` in shaders/draw.comp, field for field.
// A GsPlane, as the shader takes it. For a small triangle, the primitive's `exact` is set, and
// these hold the first vertex's value and the others' differences from it instead.
struct GpuPlane {
    s64 origin;
    s64 step_x;
    s64 step_y;
    s64 lowest;
    s64 highest;
};

struct GpuPrimitive {
    enum Kind : s32 { triangle = 0, sprite = 1 };
    enum Flags : s32 {
        gouraud = 1 << 0,
        depth_test = 1 << 1,
        depth_write = 1 << 2,
        force_alpha = 1 << 3,
    };

    s32 kind;
    s32 flags;
    s32 first_x; // The pixels it could cover, inside the scissor
    s32 last_x;
    s32 first_y;
    s32 last_y;
    s32 origin_x; // Where its planes start
    s32 origin_y;
    s32 edges[3][4]; // A triangle's edges: from x, from y, to x, to y, in sixteenths
    s32 least[3];    // Inside an edge where its function is at least this
    s32 scan_mask;
    u32 frame_base; // In blocks
    u32 frame_width;
    u32 frame_psm;
    u32 frame_mask;
    u32 z_base;
    u32 z_psm;
    u32 z_method;
    u32 z_limit;
    u32 color; // Without Gouraud shading
    u32 z;     // A sprite's
    s32 exact; // A small triangle, whose planes are exact: see GsPlane
    s32 second_edge[4];
    s32 third_edge[4];
    s32 padding;
    s64 area;
    GpuPlane planes[10]; // Z, red, green, blue, alpha, then S, T and Q scaled, U and V

    // Texturing, as the software renderer decodes it.
    s32 textured;
    s32 use_uv;
    u32 tex_psm;
    u32 tex_w_log2;
    u32 tex_h_log2;
    u32 texture_alpha;
    u32 texture_function;
    u32 clut_psm;
    u32 clut_offset;
    u32 clut_index; // Which of the batch's CLUTs it reads
    u32 clamp_u;
    u32 clamp_v;
    s32 texa_alpha0;
    s32 texa_alpha1;
    u32 black_is_clear;
    u32 magnify_linear;
    u32 minify_mode;
    u32 last_level;
    u32 lod_matters;
    u32 lod_fixed;
    s32 lod_k;
    u32 lod_shift;
    s32 exponent_s;
    s32 exponent_t;
    s32 exponent_q;
    s32 sprite_x0; // A sprite's corners, in sixteenths, for its texture coordinates
    s32 sprite_x1;
    s32 sprite_y0;
    s32 sprite_y1;
    s32 padding_2;
    s64 sprite_s[2]; // S, T, U and V at its first and second vertices, and its Q
    s64 sprite_t[2];
    s64 sprite_u[2];
    s64 sprite_v[2];
    s64 sprite_q;
    struct Mip {
        u32 base;
        u32 buffer_width;
        s32 width;
        s32 height;
        s32 u_minimum;
        s32 u_maximum;
        s32 v_minimum;
        s32 v_maximum;
    } mips[8];
};
static_assert(sizeof(GpuPrimitive) % 8 == 0);

// The primitive's GPU form, or nothing if it uses something the GPU doesn't draw yet: fog,
// blending, the alpha tests, dithering, lines and points. It reads CLUT `clut_index` of its batch.
std::optional<GpuPrimitive> gpu_primitive_of(const GsPrimitive& primitive, u32 clut_index = 0);
