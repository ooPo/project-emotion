#include "vu/vu_hazards.h"

#include "common/bits.h"
#include "vu/vu_lower.h"

namespace {

constexpr u32 xyz = 0b1110;
constexpr u32 all = 0b1111;

constexpr u32 lane_mask(u32 lane) {
    return 8u >> lane;
}

// MR32 writes X from Y, Y from Z, Z from W and W from X.
constexpr u32 rotated(u32 dest) {
    return ((dest << 1) & 0b1110) | ((dest >> 3) & 1);
}

void upper_access(VuAccess& a, u32 raw) {
    const u32 dest = bits(raw, 24, 21);
    const u32 ft = bits(raw, 20, 16);
    const u32 fs = bits(raw, 15, 11);
    const u32 fd = bits(raw, 10, 6);
    const u32 funct = raw & 0x3F;

    if (funct >= 0x3C) {
        const u32 code = raw & 0x7FF;
        // clang-format off
        switch (code & ~3u) {
        case 0x03C: case 0x07C: case 0x0BC: case 0x0FC: case 0x1BC: // To ACC, by a broadcast
            a.read(fs, dest);
            a.read(ft, lane_mask(code & 3));
            return;
        case 0x13C: case 0x17C: // ITOF, FTOI
            a.read(fs, dest);
            a.write(ft, dest);
            return;
        default: break;
        }
        // clang-format on
        // clang-format off
        switch (code) {
        case 0x1FC: case 0x1FE: case 0x23C: case 0x23D: case 0x23E: case 0x23F: case 0x27C:
        case 0x27D: case 0x27E: case 0x27F: // To ACC, with Q or I
            a.read(fs, dest);
            return;
        case 0x2BC: case 0x2BD: case 0x2BE: case 0x2FC: case 0x2FD: // To ACC, from two
            a.read(fs, dest);
            a.read(ft, dest);
            return;
        case 0x2FE: // OPMULA
            a.read(fs, xyz);
            a.read(ft, xyz);
            return;
        case 0x1FD: // ABS
            a.read(fs, dest);
            a.write(ft, dest);
            return;
        case 0x1FF: // CLIP
            a.read(fs, xyz);
            a.read(ft, lane_mask(3));
            return;
        default: return; // NOP, and anything unknown
        }
        // clang-format on
    }
    if (funct < 0x1C) { // By a broadcast
        a.read(fs, dest);
        a.read(ft, lane_mask(funct & 3));
        a.write(fd, dest);
        return;
    }
    // clang-format off
    switch (funct) {
    case 0x28: case 0x29: case 0x2A: case 0x2B: case 0x2C: case 0x2D: case 0x2F: // From two
        a.read(fs, dest);
        a.read(ft, dest);
        a.write(fd, dest);
        return;
    case 0x2E: // OPMSUB
        a.read(fs, xyz);
        a.read(ft, xyz);
        a.write(fd, xyz);
        return;
    default: // With Q or I
        a.read(fs, dest);
        a.write(fd, dest);
        return;
    }
    // clang-format on
}

void lower_access(VuAccess& a, u32 raw) {
    const u32 dest = bits(raw, 24, 21);
    const u32 ft = bits(raw, 20, 16); // Also IT
    const u32 fs = bits(raw, 15, 11); // Also IS
    const u32 fsf = bits(raw, 22, 21);
    const u32 ftf = bits(raw, 24, 23);

    using Op = VuLowerOp;
    // clang-format off
    switch (decode_vu_lower(raw)) {
    case Op::Lq: case Op::Lqi: case Op::Lqd:
        a.read_vi(fs);
        a.write(ft, dest);
        return;
    case Op::Sq: case Op::Sqi: case Op::Sqd:
        a.read(fs, dest);
        a.read_vi(ft);
        return;
    case Op::Ilw: case Op::Ilwr:
        a.read_vi(fs);
        a.load_vi(ft);
        return;
    case Op::Isw: case Op::Iswr:
    case Op::Ibeq: case Op::Ibne:
    case Op::Iadd: case Op::Isub: case Op::Iand: case Op::Ior:
        a.read_vi(fs);
        a.read_vi(ft);
        return;
    case Op::Iaddiu: case Op::Isubiu: case Op::Iaddi:
    case Op::Fmeq: case Op::Fmand: case Op::Fmor:
    case Op::Jr: case Op::Jalr:
    case Op::Ibltz: case Op::Ibgtz: case Op::Iblez: case Op::Ibgez:
    case Op::Xgkick:
        a.read_vi(fs);
        return;
    case Op::Move:
        a.read(fs, dest);
        a.write(ft, dest);
        return;
    case Op::Mr32:
        a.read(fs, rotated(dest));
        a.write(ft, dest);
        return;
    case Op::Div: case Op::Rsqrt:
        a.read(fs, lane_mask(fsf));
        a.read(ft, lane_mask(ftf));
        return;
    case Op::Sqrt:
        a.read(ft, lane_mask(ftf));
        return;
    case Op::Mtir: case Op::Rinit: case Op::Rxor:
    case Op::Esqrt: case Op::Ersqrt: case Op::Ercpr: case Op::Esin: case Op::Eatan: case Op::Eexp:
        a.read(fs, lane_mask(fsf));
        return;
    case Op::Mfir:
        a.read_vi(fs);
        a.write(ft, dest);
        return;
    case Op::Rnext: case Op::Rget: case Op::Mfp:
        a.write(ft, dest);
        return;
    case Op::Esadd: case Op::Ersadd: case Op::Eleng: case Op::Erleng:
        a.read(fs, xyz);
        return;
    case Op::Esum:
        a.read(fs, all);
        return;
    case Op::Eatanxy:
        a.read(fs, 0b1100);
        return;
    case Op::Eatanxz:
        a.read(fs, 0b1010);
        return;
    default: return;
    }
    // clang-format on
}

} // namespace

void VuAccess::read(u32 reg, u32 lanes) {
    if (reg != 0 && lanes != 0) {
        reads[read_count++] = {static_cast<u8>(reg), static_cast<u8>(lanes)};
    }
}

void VuAccess::write(u32 reg, u32 lanes) {
    if (reg != 0 && lanes != 0) {
        writes[write_count++] = {static_cast<u8>(reg), static_cast<u8>(lanes)};
    }
}

void VuAccess::read_vi(u32 reg) {
    vi_reads = static_cast<u16>(vi_reads | ((reg & 15) != 0 ? 1u << (reg & 15) : 0u));
}

void VuAccess::load_vi(u32 reg) {
    vi_loads = static_cast<u16>(vi_loads | ((reg & 15) != 0 ? 1u << (reg & 15) : 0u));
}

VuAccess vu_access(u32 lower, u32 upper) {
    VuAccess access;
    upper_access(access, upper);
    if ((upper & vu_upper_load_i) == 0) {
        lower_access(access, lower);
    }
    return access;
}
