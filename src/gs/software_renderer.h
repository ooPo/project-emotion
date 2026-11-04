#pragma once

#include "gs/gs_renderer.h"

// Draws one pixel at a time, in the order of the GS's own pipeline. The AA1 antialiasing flag is
// ignored, because the manual doesn't describe its coverage closely enough to reproduce.
class SoftwareRenderer final : public GsRenderer {
public:
    void draw(const GsPrimitive& primitive, Vram& vram, const GsClut& clut) override;

    bool draws_in_bands() const override { return true; }
    void draw_band(const GsPrimitive& primitive, Vram& vram, const GsClut& clut,
                   GsBand band) override;
};
