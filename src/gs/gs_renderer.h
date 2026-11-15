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
    bool antialiased; // AA1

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

// Whether AA1's antialiasing applies: to lines and triangles, as gs-probe's antialiased measures;
// points and sprites with it aren't measured, and draw as without it.
inline bool antialiased(const GsPrimitive& p) {
    return p.antialiased && p.type != GsPrimitiveType::Point && p.type != GsPrimitiveType::Sprite;
}

// The Z buffer's format, from ZBUF.
inline Psm z_buffer_psm(const GsPrimitive& p) {
    return static_cast<Psm>((p.zbuf >> 24 & 0xF) | 0x30);
}

// How the Z buffer is laid out in VRAM. A Z format's blocks are its CT twin's, renumbered; but
// with the frame in a Z format too, a PS2 lays the Z buffer out as the twin, as measured. So the
// Z buffer is always laid out the other way from the frame.
// Under a PSMCT16 frame, a 32- or 24-bit Z buffer is addressed with the frame's page geometry, a
// 64 by 64 pixel page holding only half their Z: pixel (x, y)'s Z goes where the usual layout
// keeps (x', y'), x with bit 5 taken from y and y with bit 4 taken from x's bit 5. So rows 16
// apart share Z. Measured with gs-probe's z-under-16-bit-frames suites, as Gran Turismo 4 draws.
// A PSMCT16S frame doesn't do this (game-buffers).
inline bool z_folded(const GsPrimitive& p) {
    const u32 frame = p.frame >> 24 & 0x3F;
    const u32 z = (p.zbuf >> 24 & 0xF) | 0x30;
    return frame == 0x02 && (z == 0x30 || z == 0x31);
}

inline void fold_z(u32& x, u32& y) {
    const u32 x5 = x & 32;
    x = (x & ~32u) | (y & 32);
    y = (y & ~16u) | (x5 >> 1);
}

inline Psm z_buffer_layout(const GsPrimitive& p) {
    const Psm psm = z_buffer_psm(p);
    const bool frame_is_z = (p.frame >> 24 & 0x30) == 0x30;
    return frame_is_z ? static_cast<Psm>(static_cast<u8>(psm) & 0x0F) : psm;
}

// Which rows one of several drawing threads owns: stripes of 8, dealt out in turn. Each pixel of a
// frame or Z buffer has bytes of its own, so threads on different rows never share any.
struct GsBand {
    static constexpr u32 rows = 8;

    u32 index = 0;
    u32 count = 1;

    bool owns(s32 y) const { return count == 1 || (static_cast<u32>(y) / rows) % count == index; }
};

// A way of turning primitives into pixels in VRAM.
class GsRenderer {
public:
    virtual ~GsRenderer() = default;

    // Draws the pixels gs/coverage.h says the primitive covers. What it finds there never
    // changes how long the draw takes in guest time.
    virtual void draw(const GsPrimitive& primitive, Vram& vram, const GsClut& clut) = 0;

    // A renderer that can draw just one band's rows lets several threads share a primitive.
    virtual bool draws_in_bands() const { return false; }
    virtual void draw_band(const GsPrimitive& primitive, Vram& vram, const GsClut& clut, GsBand) {
        draw(primitive, vram, clut);
    }

    // Reads textures from `source`, a copy of VRAM from before the primitive began, until called
    // with nothing: for a primitive that samples its own targets, drawn in bands.
    virtual void read_textures_from(const Vram* /*source*/) {}
};
