#pragma once

#include "gs/gs_renderer.h"

// Draws one pixel at a time, in the order of the GS's own pipeline. It samples textures at level 0
// with the magnification filter, because mipmap selection isn't implemented yet.
class SoftwareRenderer final : public GsRenderer {
public:
    void draw(const GsPrimitive& primitive, Vram& vram, const GsClut& clut) override;
};
