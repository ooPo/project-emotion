#include "gs/gs_usage.h"

#include "common/bits.h"
#include "common/usage.h"

#include <array>
#include <format>
#include <string>

namespace gs_usage {

namespace {

std::string psm_name(u32 psm) {
    switch (psm) {
    case 0x00: return "PSMCT32";
    case 0x01: return "PSMCT24";
    case 0x02: return "PSMCT16";
    case 0x0A: return "PSMCT16S";
    case 0x13: return "PSMT8";
    case 0x14: return "PSMT4";
    case 0x1B: return "PSMT8H";
    case 0x24: return "PSMT4HL";
    case 0x2C: return "PSMT4HH";
    case 0x30: return "PSMZ32";
    case 0x31: return "PSMZ24";
    case 0x32: return "PSMZ16";
    case 0x3A: return "PSMZ16S";
    default: return std::format("PSM-{:#04x}", psm);
    }
}

bool paletted(u32 psm) {
    return psm == 0x13 || psm == 0x14 || psm == 0x1B || psm == 0x24 || psm == 0x2C;
}

void note_texture(const GsPrimitive& p) {
    const u32 psm = static_cast<u32>(bits(p.tex0, 25, 20));
    const u32 tcc = bit(p.tex0, 34);
    const u32 tfx = static_cast<u32>(bits(p.tex0, 36, 35));
    const u32 cpsm = paletted(psm) ? static_cast<u32>(bits(p.tex0, 54, 51)) : 0;
    const u32 csm = paletted(psm) ? bit(p.tex0, 55) : 0;
    // TEXA's AEM, and whether TA0 or TA1 aren't the usual, matter only where alpha is expanded.
    const bool expands = psm == 0x01 || psm == 0x02 || psm == 0x0A ||
                         (paletted(psm) && cpsm != 0);
    const u32 aem = expands ? bit(p.texa, 15) : 0;

    usage::note("gs.texture",
                u64{psm} | u64{tcc} << 6 | u64{tfx} << 7 | u64{cpsm} << 9 | u64{csm} << 13 |
                    u64{aem} << 14,
                [&] {
                    constexpr std::array<const char*, 4> functions = {"MODULATE", "DECAL",
                                                                      "HIGHLIGHT", "HIGHLIGHT2"};
                    std::string text = std::format("{} {} {}", psm_name(psm), functions[tfx],
                                                   tcc != 0 ? "RGBA" : "RGB");
                    if (paletted(psm)) {
                        text += std::format(" CLUT-{} CSM{}", psm_name(cpsm), csm + 1);
                    }
                    if (aem != 0) {
                        text += " AEM";
                    }
                    return text;
                });

    const u32 lcm = bit(p.tex1, 0);
    const u32 mxl = static_cast<u32>(bits(p.tex1, 4, 2));
    const u32 mmag = bit(p.tex1, 5);
    const u32 mmin = static_cast<u32>(bits(p.tex1, 8, 6));
    const u32 mtba = mxl != 0 ? bit(p.tex1, 9) : 0;
    const bool k_set = bits(p.tex1, 43, 32) != 0 || bits(p.tex1, 20, 19) != 0;
    usage::note("gs.filter",
                u64{lcm} | u64{mxl != 0} << 1 | u64{mmag} << 2 | u64{mmin} << 3 | u64{mtba} << 6 |
                    u64{k_set} << 7 | u64{p.use_uv} << 8,
                [&] {
                    constexpr std::array<const char*, 8> minify = {
                        "NEAREST", "LINEAR", "NEAREST_MIPMAP_NEAREST", "NEAREST_MIPMAP_LINEAR",
                        "LINEAR_MIPMAP_NEAREST", "LINEAR_MIPMAP_LINEAR", "MMIN-6", "MMIN-7"};
                    std::string text = std::format("{} MMAG-{} MMIN-{}", p.use_uv ? "UV" : "STQ",
                                                   mmag != 0 ? "LINEAR" : "NEAREST", minify[mmin]);
                    if (mxl != 0) {
                        text += " mipmapped";
                        text += lcm != 0 ? " fixed-LOD" : " LOD-from-Q";
                        if (mtba != 0) {
                            text += " MTBA";
                        }
                    }
                    if (k_set) {
                        text += " L/K-set";
                    }
                    return text;
                });

    const u32 wms = static_cast<u32>(bits(p.clamp, 1, 0));
    const u32 wmt = static_cast<u32>(bits(p.clamp, 3, 2));
    usage::note("gs.clamp", u64{wms} | u64{wmt} << 2, [&] {
        constexpr std::array<const char*, 4> modes = {"REPEAT", "CLAMP", "REGION_CLAMP",
                                                      "REGION_REPEAT"};
        return std::format("S-{} T-{}", modes[wms], modes[wmt]);
    });
}

void note_blend(const GsPrimitive& p, bool antialiased) {
    const u32 a = static_cast<u32>(bits(p.alpha, 1, 0));
    const u32 b = static_cast<u32>(bits(p.alpha, 3, 2));
    const u32 c = static_cast<u32>(bits(p.alpha, 5, 4));
    const u32 d = static_cast<u32>(bits(p.alpha, 7, 6));
    const u32 pabe = bit(p.pabe, 0);
    usage::note("gs.blend",
                u64{a} | u64{b} << 2 | u64{c} << 4 | u64{d} << 6 | u64{pabe} << 8 |
                    u64{antialiased} << 9 | u64{p.blended} << 10,
                [&] {
                    constexpr std::array<const char*, 4> colours = {"Cs", "Cd", "0", "?"};
                    constexpr std::array<const char*, 4> alphas = {"As", "Ad", "FIX", "?"};
                    std::string text = std::format("({}-{})*{}+{}", colours[a],
                                                   colours[b], alphas[c], colours[d]);
                    if (pabe != 0) {
                        text += " PABE";
                    }
                    if (antialiased) {
                        text += p.blended ? " AA1" : " AA1-only";
                    }
                    return text;
                });
}

void note_test(const GsPrimitive& p) {
    const u32 ate = bit(p.test, 0);
    const u32 atst = ate != 0 ? static_cast<u32>(bits(p.test, 3, 1)) : 0;
    const u32 afail = ate != 0 ? static_cast<u32>(bits(p.test, 13, 12)) : 0;
    const u32 date = bit(p.test, 14);
    const u32 datm = date != 0 ? bit(p.test, 15) : 0;
    const u32 zte = bit(p.test, 16);
    const u32 ztst = static_cast<u32>(bits(p.test, 18, 17));
    usage::note("gs.test",
                u64{ate} | u64{atst} << 1 | u64{afail} << 4 | u64{date} << 6 | u64{datm} << 7 |
                    u64{zte} << 8 | u64{ztst} << 9,
                [&] {
                    constexpr std::array<const char*, 8> alpha_tests = {
                        "NEVER", "ALWAYS", "LESS", "LEQUAL", "EQUAL", "GEQUAL", "GREATER",
                        "NOTEQUAL"};
                    constexpr std::array<const char*, 4> fails = {"KEEP", "FB_ONLY", "ZB_ONLY",
                                                                  "RGB_ONLY"};
                    constexpr std::array<const char*, 4> depth_tests = {"NEVER", "ALWAYS",
                                                                        "GEQUAL", "GREATER"};
                    std::string text;
                    if (ate != 0) {
                        text += std::format("alpha-{} fail-{} ", alpha_tests[atst], fails[afail]);
                    }
                    if (date != 0) {
                        text += datm != 0 ? "destination-alpha-1 " : "destination-alpha-0 ";
                    }
                    text += std::format("depth-{}{}", depth_tests[ztst], zte != 0 ? "" : " ZTE-0");
                    return text;
                });
}

void note_buffers(const GsPrimitive& p) {
    const u32 frame_psm = static_cast<u32>(bits(p.frame, 29, 24));
    const u32 fbmsk = static_cast<u32>(p.frame >> 32);
    const u32 mask_kind = fbmsk == 0 ? 0 : fbmsk == 0xFFFFFFFF ? 2 : 1;
    const u32 z_psm = static_cast<u32>(bits(p.zbuf, 27, 24)) | 0x30;
    const u32 zmsk = bit(p.zbuf, 32);
    const u32 fba = bit(p.fba, 0);
    const u32 colclamp = bit(p.colclamp, 0);
    const u32 dthe = bit(p.dthe, 0);
    const u32 scanmsk = static_cast<u32>(bits(p.scanmsk, 1, 0));
    usage::note("gs.buffers",
                u64{frame_psm} | u64{mask_kind} << 6 | u64{z_psm} << 8 | u64{zmsk} << 14 |
                    u64{fba} << 15 | u64{colclamp} << 16 | u64{dthe} << 17 | u64{scanmsk} << 18,
                [&] {
                    constexpr std::array<const char*, 3> masks = {"", " FBMSK-partial",
                                                                  " FBMSK-all"};
                    std::string text = std::format("frame-{}{} depth-{}{}", psm_name(frame_psm),
                                                   masks[mask_kind], psm_name(z_psm),
                                                   zmsk != 0 ? " ZMSK" : "");
                    if (fba != 0) {
                        text += " FBA";
                    }
                    if (colclamp == 0) {
                        text += " wrapping";
                    }
                    if (dthe != 0) {
                        text += " dither";
                    }
                    if (scanmsk >= 2) {
                        text += scanmsk == 2 ? " SCANMSK-even" : " SCANMSK-odd";
                    }
                    return text;
                });
}

} // namespace

void note_primitive(const GsPrimitive& p, u64 attributes, bool prmodecont) {
    const auto type = static_cast<u32>(p.type);
    const u32 aa1 = bit(attributes, 7);
    const u32 fix = bit(attributes, 10);
    usage::note("gs.primitive",
                u64{type} | (attributes & 0x3F8) | u64{fix} << 10 | u64{prmodecont} << 11, [&] {
                    constexpr std::array<const char*, 8> types = {
                        "POINT", "LINE", "LINE_STRIP", "TRIANGLE", "TRIANGLE_STRIP",
                        "TRIANGLE_FAN", "SPRITE", "PRIM-7"};
                    std::string text = types[type];
                    const auto flag = [&](bool set, const char* name) {
                        if (set) {
                            text += ' ';
                            text += name;
                        }
                    };
                    flag(p.gouraud, "IIP");
                    flag(p.textured, "TME");
                    flag(p.fogged, "FGE");
                    flag(p.blended, "ABE");
                    flag(aa1 != 0, "AA1");
                    flag(p.textured && p.use_uv, "FST");
                    flag(bit(attributes, 9), "CTXT-2");
                    flag(fix != 0, "FIX");
                    flag(!prmodecont, "PRMODE");
                    return text;
                });

    if (p.textured) {
        note_texture(p);
    }
    if (p.blended || aa1 != 0) {
        note_blend(p, aa1 != 0);
    }
    note_test(p);
    note_buffers(p);
}

void note_transfer(u32 direction, u64 bitbltbuf) {
    const u32 psm = static_cast<u32>(direction == 1 ? bits(bitbltbuf, 29, 24)
                                                    : bits(bitbltbuf, 61, 56));
    const u32 source_psm = static_cast<u32>(bits(bitbltbuf, 29, 24));
    const u32 destination_psm = static_cast<u32>(bits(bitbltbuf, 61, 56));
    usage::note("gs.transfer",
                u64{direction} << 16 | u64{direction == 2 ? source_psm << 8 : 0} | psm, [&] {
                    switch (direction) {
                    case 0: return std::format("host-to-local {}", psm_name(destination_psm));
                    case 1: return std::format("local-to-host {}", psm_name(source_psm));
                    case 2:
                        return std::format("local-to-local {}-to-{}", psm_name(source_psm),
                                           psm_name(destination_psm));
                    default: return std::string{"TRXDIR-3"};
                    }
                });
}

void note_privileged(u32 index, u64 value) {
    constexpr std::array<const char*, 15> names = {
        "PMODE",    "SMODE1",   "SMODE2",  "SRFSH",   "SYNCH1",   "SYNCH2",  "SYNCV", "DISPFB1",
        "DISPLAY1", "DISPFB2", "DISPLAY2", "EXTBUF", "EXTDATA", "EXTWRITE", "BGCOLOR"};
    if (index >= names.size()) {
        return;
    }
    u64 fields = 0;
    switch (index) {
    case 0: fields = value & 0xE3; break; // EN1, EN2, MMOD, AMOD and SLBG
    case 2: fields = value & 3; break; // INT and FFMD
    case 7:
    case 9: fields = bits(value, 19, 15); break; // PSM
    case 13: fields = value & 1; break; // WRITE
    default: break;
    }
    usage::note("gs.privileged", u64{index} << 32 | fields, [&] {
        std::string text = names[index];
        switch (index) {
        case 0:
            text += std::format("{}{} {}{}{}", bit(value, 0) ? " circuit-1" : "",
                                bit(value, 1) ? " circuit-2" : "",
                                bit(value, 5) ? "fixed-alpha" : "circuit-1-alpha",
                                bit(value, 6) ? " alpha-from-2" : "",
                                bit(value, 7) ? " blend-with-background" : "");
            break;
        case 2:
            text += bit(value, 0) ? " interlaced" : " progressive";
            text += bit(value, 1) ? " frame" : " field";
            break;
        case 7:
        case 9: text += ' ' + psm_name(static_cast<u32>(bits(value, 19, 15))); break;
        case 13: text += bit(value, 0) ? " on" : " off"; break;
        default: break;
        }
        return text;
    });
}

} // namespace gs_usage
