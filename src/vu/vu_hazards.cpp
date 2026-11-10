#include "vu/vu_hazards.h"

#include "common/bits.h"

namespace {

constexpr u32 upper_flag_load_i = 1u << 31;
constexpr u32 lower_group = 0x40;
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
    }
    if (funct < 0x1C) { // By a broadcast
        a.read(fs, dest);
        a.read(ft, lane_mask(funct & 3));
        a.write(fd, dest);
        return;
    }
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
}

void lower_access(VuAccess& a, u32 raw) {
    const u32 opcode = bits(raw, 31, 25);
    const u32 dest = bits(raw, 24, 21);
    const u32 ft = bits(raw, 20, 16); // Also IT
    const u32 fs = bits(raw, 15, 11); // Also IS
    const u32 fsf = bits(raw, 22, 21);
    const u32 ftf = bits(raw, 24, 23);

    switch (opcode) {
    case 0x00: // LQ
        a.read_vi(fs);
        a.write(ft, dest);
        return;
    case 0x01: // SQ
        a.read(fs, dest);
        a.read_vi(ft);
        return;
    case 0x04: // ILW
        a.read_vi(fs);
        a.load_vi(ft);
        return;
    case 0x05: // ISW
        a.read_vi(fs);
        a.read_vi(ft);
        return;
    case 0x08: case 0x09: // IADDIU, ISUBIU
        a.read_vi(fs);
        return;
    case 0x18: case 0x1A: case 0x1B: // FMEQ, FMAND, FMOR
        a.read_vi(fs);
        return;
    case 0x24: case 0x25: // JR, JALR
        a.read_vi(fs);
        return;
    case 0x28: case 0x29: // IBEQ, IBNE
        a.read_vi(ft);
        a.read_vi(fs);
        return;
    case 0x2C: case 0x2D: case 0x2E: case 0x2F: // IBLTZ, IBGTZ, IBLEZ, IBGEZ
        a.read_vi(fs);
        return;
    case lower_group: break;
    default: return;
    }

    switch (raw & 0x3F) {
    case 0x30: case 0x31: case 0x34: case 0x35: // IADD, ISUB, IAND, IOR
        a.read_vi(fs);
        a.read_vi(ft);
        return;
    case 0x32: // IADDI
        a.read_vi(fs);
        return;
    default: break;
    }

    switch (raw & 0x7FF) {
    case 0x33C: // MOVE
        a.read(fs, dest);
        a.write(ft, dest);
        return;
    case 0x33D: // MR32
        a.read(fs, rotated(dest));
        a.write(ft, dest);
        return;
    case 0x37C: case 0x37E: // LQI, LQD
        a.read_vi(fs);
        a.write(ft, dest);
        return;
    case 0x37D: case 0x37F: // SQI, SQD
        a.read(fs, dest);
        a.read_vi(ft);
        return;
    case 0x3BC: case 0x3BE: // DIV, RSQRT
        a.read(fs, lane_mask(fsf));
        a.read(ft, lane_mask(ftf));
        return;
    case 0x3BD: // SQRT
        a.read(ft, lane_mask(ftf));
        return;
    case 0x3FC: // MTIR
        a.read(fs, lane_mask(fsf));
        return;
    case 0x3FD: // MFIR
        a.read_vi(fs);
        a.write(ft, dest);
        return;
    case 0x3FE: // ILWR
        a.read_vi(fs);
        a.load_vi(ft);
        return;
    case 0x3FF: // ISWR
        a.read_vi(fs);
        a.read_vi(ft);
        return;
    case 0x43C: case 0x43D: // RNEXT, RGET
        a.write(ft, dest);
        return;
    case 0x43E: case 0x43F: // RINIT, RXOR
        a.read(fs, lane_mask(fsf));
        return;
    case 0x67C: // MFP
        a.write(ft, dest);
        return;
    case 0x6FC: // XGKICK
        a.read_vi(fs);
        return;
    case 0x73C: case 0x73D: case 0x73E: case 0x73F: // ESADD, ERSADD, ELENG, ERLENG
        a.read(fs, xyz);
        return;
    case 0x77E: // ESUM
        a.read(fs, all);
        return;
    case 0x77C: // EATANxy
        a.read(fs, 0b1100);
        return;
    case 0x77D: // EATANxz
        a.read(fs, 0b1010);
        return;
    case 0x7BC: case 0x7BD: case 0x7BE: case 0x7FC: case 0x7FD: case 0x7FE: // One lane's EFU
        a.read(fs, lane_mask(fsf));
        return;
    default: return;
    }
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
    if ((upper & upper_flag_load_i) == 0) {
        lower_access(access, lower);
    }
    return access;
}
