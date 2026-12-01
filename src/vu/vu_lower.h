#pragma once

#include "common/types.h"

#include <optional>

// A microprogram's pair: the lower instruction's word, then the upper's.
inline constexpr u32 vu_pair_size = 8;
inline constexpr u32 vu_upper_load_i = 1u
                                       << 31; // The lower word is I's new value, not an instruction
inline constexpr u32 vu_upper_end = 1u << 30; // The program ends after the next pair
inline constexpr u32 vu_upper_nop = 0x2FF;    // In the low 11 bits
// MOVE.xyzw VF0, VF0, as a whole word, which many programs fill gaps with.
inline constexpr u32 vu_lower_nop = 0x8000033C;

// Every lower instruction, as the interpreter, the hazards and the JIT all take them: one table,
// so that an instruction is added or corrected in one place. Unknown is anything else.
// clang-format off
#define VU_LOWER_OPS(X)                                                                            \
    X(Lq) X(Sq) X(Ilw) X(Isw) X(Iaddiu) X(Isubiu)                                                  \
    X(Fceq) X(Fcset) X(Fcand) X(Fcor) X(Fseq) X(Fsset) X(Fsand) X(Fsor) X(Fmeq) X(Fmand) X(Fmor)   \
    X(Fcget)                                                                                       \
    X(B) X(Bal) X(Jr) X(Jalr) X(Ibeq) X(Ibne) X(Ibltz) X(Ibgtz) X(Iblez) X(Ibgez)                  \
    X(Iadd) X(Isub) X(Iaddi) X(Iand) X(Ior)                                                        \
    X(Move) X(Mr32) X(Lqi) X(Sqi) X(Lqd) X(Sqd) X(Div) X(Sqrt) X(Rsqrt) X(Waitq) X(Mtir) X(Mfir)   \
    X(Ilwr) X(Iswr) X(Rnext) X(Rget) X(Rinit) X(Rxor) X(Mfp) X(Xtop) X(Xitop) X(Xgkick)            \
    X(Esadd) X(Ersadd) X(Eleng) X(Erleng) X(Eatanxy) X(Eatanxz) X(Esum) X(Esqrt) X(Ersqrt)         \
    X(Ercpr) X(Waitp) X(Esin) X(Eatan) X(Eexp)                                                     \
    X(Unknown)
// clang-format on

enum class VuLowerOp : u8 {
#define VU_LOWER_ENUM(name) name,
    VU_LOWER_OPS(VU_LOWER_ENUM)
#undef VU_LOWER_ENUM
};

VuLowerOp decode_vu_lower(u32 raw);

// Which fields of a quadword ILW and ILWR take, by their DEST (x in bit 3, w in bit 0): x, y and
// z, their low halves ORed together, and w only when it's alone. Measured on a PS2
// (scripts/vu-probe's integer-loads suites, docs/hardware/vu-hardware.md).
constexpr u32 vu_integer_load_fields(u32 dest) {
    return dest == 1 ? 1 : dest & 0xE;
}

// Whether a pair runs its lower word as an instruction: not with the upper's I bit, and not the
// usual NOP.
constexpr bool vu_pair_has_lower(u32 lower, u32 upper) {
    return (upper & vu_upper_load_i) == 0 && lower != vu_lower_nop;
}

constexpr bool vu_lower_branches(VuLowerOp op) {
    return op >= VuLowerOp::B && op <= VuLowerOp::Ibgez;
}

// The flag tests and FCGET, which read the flags as they were four pairs ago.
constexpr bool vu_lower_reads_flags(VuLowerOp op) {
    // clang-format off
    switch (op) {
    case VuLowerOp::Fceq: case VuLowerOp::Fcand: case VuLowerOp::Fcor: case VuLowerOp::Fseq:
    case VuLowerOp::Fsand: case VuLowerOp::Fsor: case VuLowerOp::Fmeq: case VuLowerOp::Fmand:
    case VuLowerOp::Fmor: case VuLowerOp::Fcget:
        return true;
    default: return false;
    }
    // clang-format on
}

// Which of the three flags a test reads, as bits: FCGET and the FC tests the clipping flag, the
// FM tests the MAC flag, the FS tests the status flag. None for anything else.
namespace vu_flag_kind {
inline constexpr u8 clipping = 1;
inline constexpr u8 mac = 2;
inline constexpr u8 status = 4;
inline constexpr u8 all = clipping | mac | status;
} // namespace vu_flag_kind
constexpr u8 vu_lower_flags_read(VuLowerOp op) {
    // clang-format off
    switch (op) {
    case VuLowerOp::Fceq: case VuLowerOp::Fcand: case VuLowerOp::Fcor: case VuLowerOp::Fcget:
        return vu_flag_kind::clipping;
    case VuLowerOp::Fmeq: case VuLowerOp::Fmand: case VuLowerOp::Fmor:
        return vu_flag_kind::mac;
    case VuLowerOp::Fseq: case VuLowerOp::Fsand: case VuLowerOp::Fsor:
        return vu_flag_kind::status;
    default: return 0;
    }
    // clang-format on
}

// FCSET and FSSET, which write the flags directly rather than through the arithmetic's pipeline.
constexpr bool vu_lower_sets_flags(VuLowerOp op) {
    return op == VuLowerOp::Fcset || op == VuLowerOp::Fsset;
}

// DIV, SQRT and RSQRT, which put their result in Q after the division unit's latency.
constexpr bool vu_lower_divides(VuLowerOp op) {
    return op == VuLowerOp::Div || op == VuLowerOp::Sqrt || op == VuLowerOp::Rsqrt;
}

// Cycles from issue until Q can be read, from the VU manual, as PCSX2 tables them.
constexpr u32 vu_division_latency(VuLowerOp op) {
    return op == VuLowerOp::Rsqrt ? 13 : 7;
}

// The EFU's instructions, which put their result in P this many cycles after issue.
std::optional<u32> vu_efu_latency(VuLowerOp op);
