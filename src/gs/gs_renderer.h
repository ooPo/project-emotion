#pragma once

#include "common/types.h"
#include "gs/vram.h"

#include <array>

using GsClut = std::array<u32, 256>;

enum class GsPrimitiveType : u8 {
    Point = 0,
    Line = 1,
    LineStrip = 2,
    Triangle = 3,
    TriangleStrip = 4,
    TriangleFan = 5,
    Sprite = 6,
};

// X and Y are in sixteenths of a pixel, with XYOFFSET already applied.
struct GsVertex {
    s32 x;
    s32 y;
    u32 z;
    u8 r;
    u8 g;
    u8 b;
    u8 a;
    u8 fog;
    u32 s; // S, T and Q hold raw single-precision floats
    u32 t;
    u32 q;
    u32 u; // U and V are in sixteenths of a texel
    u32 v;
};

// One draw, complete with the registers it depends on. Nothing refers back to the GS, so a
// renderer could work through these on another thread. Mode registers stay in their packed
// hardware layouts, which renderers decode.
struct GsPrimitive {
    GsPrimitiveType type;
    std::array<GsVertex, 3> vertices;

    bool gouraud;
    bool textured;
    bool fogged;
    bool blended;
    bool use_uv;

    u64 frame;
    u64 zbuf;
    u64 test;
    u64 alpha;
    u64 scissor;
    u64 tex0;
    u64 tex1;
    u64 miptbp1;
    u64 miptbp2;
    u64 clamp;
    u64 fba;
    u64 texa;
    u64 fogcol;
    u64 colclamp;
    u64 pabe;
    u64 dthe;
    u64 dimx;
    u64 scanmsk;
};

// A way of turning primitives into pixels in VRAM.
class GsRenderer {
public:
    virtual ~GsRenderer() = default;

    // Returns how many pixels it wrote, which sets how long the draw takes in guest time.
    virtual u64 draw(const GsPrimitive& primitive, Vram& vram, const GsClut& clut) = 0;
};
