#pragma once

#include "common/types.h"
#include "gs/gs_renderer.h"

#include <optional>

// A primitive as the GPU's drawing shader takes it: which pixels it covers and how its values
// vary, set up on the CPU by the same code the software renderer draws by, so the two agree in
// every pixel. The layout matches `Primitive` in shaders/draw.comp, field for field.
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
    u32 color;          // Without Gouraud shading
    u32 z;              // A sprite's
    GpuPlane planes[5]; // Z, red, green, blue and alpha
};
static_assert(sizeof(GpuPrimitive) % 8 == 0);

// The primitive's GPU form, or nothing if it uses something the GPU doesn't draw yet: textures,
// fog, blending, the alpha tests, dithering, lines and points.
std::optional<GpuPrimitive> gpu_primitive_of(const GsPrimitive& primitive);
