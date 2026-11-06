#include "gs/texture.h"

#include "common/bits.h"

#include <algorithm>

GsTextureLevels texture_levels(const GsPrimitive& p) {
    GsTextureLevels result{};
    result.last = static_cast<u32>(bits(p.tex1, 4, 2));
    const s32 width = 1 << std::min<u32>(static_cast<u32>(bits(p.tex0, 29, 26)), 10);
    const s32 height = 1 << std::min<u32>(static_cast<u32>(bits(p.tex0, 33, 30)), 10);

    for (u32 level = 0; level <= result.last; ++level) {
        const auto shrink = [level](s32 size) { return std::max(size >> level, 1); };
        const auto region = [level](u64 value) { return static_cast<s32>(value) >> level; };
        GsMipLevel& mip = result.levels[level];
        if (level == 0) {
            mip.base = static_cast<u32>(bits(p.tex0, 13, 0));
            mip.buffer_width = static_cast<u32>(bits(p.tex0, 19, 14));
            mip.width = width;
            mip.height = height;
        } else {
            const u64 source = level <= 3 ? p.miptbp1 : p.miptbp2;
            const unsigned low = ((level - 1) % 3) * 20;
            mip.base = static_cast<u32>(bits(source, low + 13, low));
            mip.buffer_width = static_cast<u32>(bits(source, low + 19, low + 14));
            mip.width = shrink(width);
            mip.height = shrink(height);
        }
        mip.u_minimum = region(bits(p.clamp, 13, 4));
        mip.u_maximum = region(bits(p.clamp, 23, 14));
        mip.v_minimum = region(bits(p.clamp, 33, 24));
        mip.v_maximum = region(bits(p.clamp, 43, 34));
    }

    // With no levels beyond the first, and the same filter both ways, every sample reads level 0
    // alike, whatever the level of detail.
    const auto minify = static_cast<u32>(bits(p.tex1, 8, 6));
    const bool minify_linear = minify == 1 || minify >= 4;
    result.lod_matters = result.last != 0 || bit(p.tex1, 5) != minify_linear;
    return result;
}
