#include "vu/vu_lower.h"

#include "common/bits.h"

namespace {

constexpr u32 lower_group = 0x40;

} // namespace

VuLowerOp decode_vu_lower(u32 raw) {
    using Op = VuLowerOp;
    switch (bits(raw, 31, 25)) {
    case 0x00: return Op::Lq;
    case 0x01: return Op::Sq;
    case 0x04: return Op::Ilw;
    case 0x05: return Op::Isw;
    case 0x08: return Op::Iaddiu;
    case 0x09: return Op::Isubiu;
    case 0x10: return Op::Fceq;
    case 0x11: return Op::Fcset;
    case 0x12: return Op::Fcand;
    case 0x13: return Op::Fcor;
    case 0x14: return Op::Fseq;
    case 0x15: return Op::Fsset;
    case 0x16: return Op::Fsand;
    case 0x17: return Op::Fsor;
    case 0x18: return Op::Fmeq;
    case 0x1A: return Op::Fmand;
    case 0x1B: return Op::Fmor;
    case 0x1C: return Op::Fcget;
    case 0x20: return Op::B;
    case 0x21: return Op::Bal;
    case 0x24: return Op::Jr;
    case 0x25: return Op::Jalr;
    case 0x28: return Op::Ibeq;
    case 0x29: return Op::Ibne;
    case 0x2C: return Op::Ibltz;
    case 0x2D: return Op::Ibgtz;
    case 0x2E: return Op::Iblez;
    case 0x2F: return Op::Ibgez;
    case lower_group: break;
    default: return Op::Unknown;
    }

    // The integer arithmetic is selected by the low six bits alone.
    switch (raw & 0x3F) {
    case 0x30: return Op::Iadd;
    case 0x31: return Op::Isub;
    case 0x32: return Op::Iaddi;
    case 0x34: return Op::Iand;
    case 0x35: return Op::Ior;
    default: break;
    }

    switch (raw & 0x7FF) {
    case 0x33C: return Op::Move;
    case 0x33D: return Op::Mr32;
    case 0x37C: return Op::Lqi;
    case 0x37D: return Op::Sqi;
    case 0x37E: return Op::Lqd;
    case 0x37F: return Op::Sqd;
    case 0x3BC: return Op::Div;
    case 0x3BD: return Op::Sqrt;
    case 0x3BE: return Op::Rsqrt;
    case 0x3BF: return Op::Waitq;
    case 0x3FC: return Op::Mtir;
    case 0x3FD: return Op::Mfir;
    case 0x3FE: return Op::Ilwr;
    case 0x3FF: return Op::Iswr;
    case 0x43C: return Op::Rnext;
    case 0x43D: return Op::Rget;
    case 0x43E: return Op::Rinit;
    case 0x43F: return Op::Rxor;
    case 0x67C: return Op::Mfp;
    case 0x6BC: return Op::Xtop;
    case 0x6BD: return Op::Xitop;
    case 0x6FC: return Op::Xgkick;
    case 0x73C: return Op::Esadd;
    case 0x73D: return Op::Ersadd;
    case 0x73E: return Op::Eleng;
    case 0x73F: return Op::Erleng;
    case 0x77C: return Op::Eatanxy;
    case 0x77D: return Op::Eatanxz;
    case 0x77E: return Op::Esum;
    case 0x7BC: return Op::Esqrt;
    case 0x7BD: return Op::Ersqrt;
    case 0x7BE: return Op::Ercpr;
    case 0x7BF: return Op::Waitp;
    case 0x7FC: return Op::Esin;
    case 0x7FD: return Op::Eatan;
    case 0x7FE: return Op::Eexp;
    default: return Op::Unknown;
    }
}

// From the VU manual, as PCSX2 tables them.
std::optional<u32> vu_efu_latency(VuLowerOp op) {
    switch (op) {
    case VuLowerOp::Esadd: return 11;
    case VuLowerOp::Ersadd: return 18;
    case VuLowerOp::Eleng: return 18;
    case VuLowerOp::Erleng: return 24;
    case VuLowerOp::Eatanxy:
    case VuLowerOp::Eatanxz: return 54;
    case VuLowerOp::Esum: return 12;
    case VuLowerOp::Esqrt: return 12;
    case VuLowerOp::Ersqrt: return 18;
    case VuLowerOp::Ercpr: return 12;
    case VuLowerOp::Esin: return 29;
    case VuLowerOp::Eatan: return 54;
    case VuLowerOp::Eexp: return 44;
    default: return std::nullopt;
    }
}
