#pragma once

#include "common/types.h"
#include "gs/gs_renderer.h"

#include <array>

// Where a texture's levels live and how large they are, from TEX0, TEX1, MIPTBP1, MIPTBP2 and
// CLAMP, worked out the same way for every renderer.
struct GsMipLevel {
    u32 base;         // In blocks
    u32 buffer_width; // In units of 64 pixels
    s32 width;        // In texels
    s32 height;
    s32 u_minimum; // CLAMP's region, shifted to the level
    s32 u_maximum;
    s32 v_minimum;
    s32 v_maximum;
};

struct GsTextureLevels {
    std::array<GsMipLevel, 8> levels;
    u32 last;         // MXL: the last level the texture can use
    bool lod_matters; // False when every sample reads level 0 alike, whatever the level of detail
};

GsTextureLevels texture_levels(const GsPrimitive& primitive);
