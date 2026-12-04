#pragma once

#include "common/bits.h"
#include "common/types.h"

#include <string_view>

// Every instruction the decoder recognises, with its assembler mnemonic. Reserved encodings raise
// an exception on hardware, while Unimplemented marks valid ones the emulator doesn't have yet.
// VectorUnits decodes macro instructions itself.
#define EE_CORE_OPS(X)                                                                             \
    X(Sll, "sll")                                                                                  \
    X(Srl, "srl")                                                                                  \
    X(Sra, "sra")                                                                                  \
    X(Sllv, "sllv")                                                                                \
    X(Srlv, "srlv")                                                                                \
    X(Srav, "srav")                                                                                \
    X(Jr, "jr")                                                                                    \
    X(Jalr, "jalr")                                                                                \
    X(Movz, "movz")                                                                                \
    X(Movn, "movn")                                                                                \
    X(Syscall, "syscall")                                                                          \
    X(Break, "break")                                                                              \
    X(Sync, "sync")                                                                                \
    X(Mfhi, "mfhi")                                                                                \
    X(Mthi, "mthi")                                                                                \
    X(Mflo, "mflo")                                                                                \
    X(Mtlo, "mtlo")                                                                                \
    X(Dsllv, "dsllv")                                                                              \
    X(Dsrlv, "dsrlv")                                                                              \
    X(Dsrav, "dsrav")                                                                              \
    X(Mult, "mult")                                                                                \
    X(Multu, "multu")                                                                              \
    X(Div, "div")                                                                                  \
    X(Divu, "divu")                                                                                \
    X(Add, "add")                                                                                  \
    X(Addu, "addu")                                                                                \
    X(Sub, "sub")                                                                                  \
    X(Subu, "subu")                                                                                \
    X(And, "and")                                                                                  \
    X(Or, "or")                                                                                    \
    X(Xor, "xor")                                                                                  \
    X(Nor, "nor")                                                                                  \
    X(Mfsa, "mfsa")                                                                                \
    X(Mtsa, "mtsa")                                                                                \
    X(Slt, "slt")                                                                                  \
    X(Sltu, "sltu")                                                                                \
    X(Dadd, "dadd")                                                                                \
    X(Daddu, "daddu")                                                                              \
    X(Dsub, "dsub")                                                                                \
    X(Dsubu, "dsubu")                                                                              \
    X(Tge, "tge")                                                                                  \
    X(Tgeu, "tgeu")                                                                                \
    X(Tlt, "tlt")                                                                                  \
    X(Tltu, "tltu")                                                                                \
    X(Teq, "teq")                                                                                  \
    X(Tne, "tne")                                                                                  \
    X(Dsll, "dsll")                                                                                \
    X(Dsrl, "dsrl")                                                                                \
    X(Dsra, "dsra")                                                                                \
    X(Dsll32, "dsll32")                                                                            \
    X(Dsrl32, "dsrl32")                                                                            \
    X(Dsra32, "dsra32")                                                                            \
    X(Bltz, "bltz")                                                                                \
    X(Bgez, "bgez")                                                                                \
    X(Bltzl, "bltzl")                                                                              \
    X(Bgezl, "bgezl")                                                                              \
    X(Tgei, "tgei")                                                                                \
    X(Tgeiu, "tgeiu")                                                                              \
    X(Tlti, "tlti")                                                                                \
    X(Tltiu, "tltiu")                                                                              \
    X(Teqi, "teqi")                                                                                \
    X(Tnei, "tnei")                                                                                \
    X(Bltzal, "bltzal")                                                                            \
    X(Bgezal, "bgezal")                                                                            \
    X(Bltzall, "bltzall")                                                                          \
    X(Bgezall, "bgezall")                                                                          \
    X(Mtsab, "mtsab")                                                                              \
    X(Mtsah, "mtsah")                                                                              \
    X(J, "j")                                                                                      \
    X(Jal, "jal")                                                                                  \
    X(Beq, "beq")                                                                                  \
    X(Bne, "bne")                                                                                  \
    X(Blez, "blez")                                                                                \
    X(Bgtz, "bgtz")                                                                                \
    X(Addi, "addi")                                                                                \
    X(Addiu, "addiu")                                                                              \
    X(Slti, "slti")                                                                                \
    X(Sltiu, "sltiu")                                                                              \
    X(Andi, "andi")                                                                                \
    X(Ori, "ori")                                                                                  \
    X(Xori, "xori")                                                                                \
    X(Lui, "lui")                                                                                  \
    X(Beql, "beql")                                                                                \
    X(Bnel, "bnel")                                                                                \
    X(Blezl, "blezl")                                                                              \
    X(Bgtzl, "bgtzl")                                                                              \
    X(Daddi, "daddi")                                                                              \
    X(Daddiu, "daddiu")                                                                            \
    X(Ldl, "ldl")                                                                                  \
    X(Ldr, "ldr")                                                                                  \
    X(Lq, "lq")                                                                                    \
    X(Sq, "sq")                                                                                    \
    X(Lb, "lb")                                                                                    \
    X(Lh, "lh")                                                                                    \
    X(Lwl, "lwl")                                                                                  \
    X(Lw, "lw")                                                                                    \
    X(Lbu, "lbu")                                                                                  \
    X(Lhu, "lhu")                                                                                  \
    X(Lwr, "lwr")                                                                                  \
    X(Lwu, "lwu")                                                                                  \
    X(Sb, "sb")                                                                                    \
    X(Sh, "sh")                                                                                    \
    X(Swl, "swl")                                                                                  \
    X(Sw, "sw")                                                                                    \
    X(Sdl, "sdl")                                                                                  \
    X(Sdr, "sdr")                                                                                  \
    X(Swr, "swr")                                                                                  \
    X(Cache, "cache")                                                                              \
    X(Pref, "pref")                                                                                \
    X(Ld, "ld")                                                                                    \
    X(Sd, "sd")                                                                                    \
    X(Mfc0, "mfc0")                                                                                \
    X(Mtc0, "mtc0")                                                                                \
    X(Bc0f, "bc0f")                                                                                \
    X(Bc0t, "bc0t")                                                                                \
    X(Bc0fl, "bc0fl")                                                                              \
    X(Bc0tl, "bc0tl")                                                                              \
    X(Tlbr, "tlbr")                                                                                \
    X(Tlbwi, "tlbwi")                                                                              \
    X(Tlbwr, "tlbwr")                                                                              \
    X(Tlbp, "tlbp")                                                                                \
    X(Eret, "eret")                                                                                \
    X(Ei, "ei")                                                                                    \
    X(Di, "di")                                                                                    \
    X(Lwc1, "lwc1")                                                                                \
    X(Swc1, "swc1")                                                                                \
    X(Bc1f, "bc1f")                                                                                \
    X(Bc1t, "bc1t")                                                                                \
    X(Bc1fl, "bc1fl")                                                                              \
    X(Bc1tl, "bc1tl")                                                                              \
    X(Lqc2, "lqc2")                                                                                \
    X(Sqc2, "sqc2")                                                                                \
    X(Qmfc2, "qmfc2")                                                                              \
    X(Cfc2, "cfc2")                                                                                \
    X(Qmtc2, "qmtc2")                                                                              \
    X(Ctc2, "ctc2")                                                                                \
    X(Bc2f, "bc2f")                                                                                \
    X(Bc2t, "bc2t")                                                                                \
    X(Bc2fl, "bc2fl")                                                                              \
    X(Bc2tl, "bc2tl")                                                                              \
    X(Cop2Macro, "cop2macro")                                                                      \
    X(Reserved, "reserved")                                                                        \
    X(Unimplemented, "unimplemented")

#define EE_MMI_OPS(X)                                                                              \
    X(Madd, "madd")                                                                                \
    X(Maddu, "maddu")                                                                              \
    X(Plzcw, "plzcw")                                                                              \
    X(Mfhi1, "mfhi1")                                                                              \
    X(Mthi1, "mthi1")                                                                              \
    X(Mflo1, "mflo1")                                                                              \
    X(Mtlo1, "mtlo1")                                                                              \
    X(Mult1, "mult1")                                                                              \
    X(Multu1, "multu1")                                                                            \
    X(Div1, "div1")                                                                                \
    X(Divu1, "divu1")                                                                              \
    X(Madd1, "madd1")                                                                              \
    X(Maddu1, "maddu1")                                                                            \
    X(Psllh, "psllh")                                                                              \
    X(Psrlh, "psrlh")                                                                              \
    X(Psrah, "psrah")                                                                              \
    X(Psllw, "psllw")                                                                              \
    X(Psrlw, "psrlw")                                                                              \
    X(Psraw, "psraw")                                                                              \
    X(Paddw, "paddw")                                                                              \
    X(Psubw, "psubw")                                                                              \
    X(Pcgtw, "pcgtw")                                                                              \
    X(Pmaxw, "pmaxw")                                                                              \
    X(Paddh, "paddh")                                                                              \
    X(Psubh, "psubh")                                                                              \
    X(Pcgth, "pcgth")                                                                              \
    X(Pmaxh, "pmaxh")                                                                              \
    X(Paddb, "paddb")                                                                              \
    X(Psubb, "psubb")                                                                              \
    X(Pcgtb, "pcgtb")                                                                              \
    X(Paddsw, "paddsw")                                                                            \
    X(Psubsw, "psubsw")                                                                            \
    X(Pextlw, "pextlw")                                                                            \
    X(Ppacw, "ppacw")                                                                              \
    X(Paddsh, "paddsh")                                                                            \
    X(Psubsh, "psubsh")                                                                            \
    X(Pextlh, "pextlh")                                                                            \
    X(Ppach, "ppach")                                                                              \
    X(Paddsb, "paddsb")                                                                            \
    X(Psubsb, "psubsb")                                                                            \
    X(Pextlb, "pextlb")                                                                            \
    X(Ppacb, "ppacb")                                                                              \
    X(Pext5, "pext5")                                                                              \
    X(Ppac5, "ppac5")                                                                              \
    X(Pabsw, "pabsw")                                                                              \
    X(Pceqw, "pceqw")                                                                              \
    X(Pminw, "pminw")                                                                              \
    X(Padsbh, "padsbh")                                                                            \
    X(Pabsh, "pabsh")                                                                              \
    X(Pceqh, "pceqh")                                                                              \
    X(Pminh, "pminh")                                                                              \
    X(Pceqb, "pceqb")                                                                              \
    X(Padduw, "padduw")                                                                            \
    X(Psubuw, "psubuw")                                                                            \
    X(Pextuw, "pextuw")                                                                            \
    X(Padduh, "padduh")                                                                            \
    X(Psubuh, "psubuh")                                                                            \
    X(Pextuh, "pextuh")                                                                            \
    X(Paddub, "paddub")                                                                            \
    X(Psubub, "psubub")                                                                            \
    X(Pextub, "pextub")                                                                            \
    X(Qfsrv, "qfsrv")                                                                              \
    X(Pmaddw, "pmaddw")                                                                            \
    X(Psllvw, "psllvw")                                                                            \
    X(Psrlvw, "psrlvw")                                                                            \
    X(Pmsubw, "pmsubw")                                                                            \
    X(Pmfhi, "pmfhi")                                                                              \
    X(Pmflo, "pmflo")                                                                              \
    X(Pinth, "pinth")                                                                              \
    X(Pmultw, "pmultw")                                                                            \
    X(Pdivw, "pdivw")                                                                              \
    X(Pcpyld, "pcpyld")                                                                            \
    X(Pmaddh, "pmaddh")                                                                            \
    X(Phmadh, "phmadh")                                                                            \
    X(Pand, "pand")                                                                                \
    X(Pxor, "pxor")                                                                                \
    X(Pmsubh, "pmsubh")                                                                            \
    X(Phmsbh, "phmsbh")                                                                            \
    X(Pexeh, "pexeh")                                                                              \
    X(Prevh, "prevh")                                                                              \
    X(Pmulth, "pmulth")                                                                            \
    X(Pdivbw, "pdivbw")                                                                            \
    X(Pexew, "pexew")                                                                              \
    X(Prot3w, "prot3w")                                                                            \
    X(Pmadduw, "pmadduw")                                                                          \
    X(Psravw, "psravw")                                                                            \
    X(Pmthi, "pmthi")                                                                              \
    X(Pmtlo, "pmtlo")                                                                              \
    X(Pinteh, "pinteh")                                                                            \
    X(Pmultuw, "pmultuw")                                                                          \
    X(Pdivuw, "pdivuw")                                                                            \
    X(Pcpyud, "pcpyud")                                                                            \
    X(Por, "por")                                                                                  \
    X(Pnor, "pnor")                                                                                \
    X(Pexch, "pexch")                                                                              \
    X(Pcpyh, "pcpyh")                                                                              \
    X(Pexcw, "pexcw")                                                                              \
    X(PmfhlLw, "pmfhl.lw")                                                                         \
    X(PmfhlUw, "pmfhl.uw")                                                                         \
    X(PmfhlSlw, "pmfhl.slw")                                                                       \
    X(PmfhlLh, "pmfhl.lh")                                                                         \
    X(PmfhlSh, "pmfhl.sh")                                                                         \
    X(PmthlLw, "pmthl.lw")

#define EE_FPU_OPS(X)                                                                              \
    X(Mfc1, "mfc1")                                                                                \
    X(Cfc1, "cfc1")                                                                                \
    X(Mtc1, "mtc1")                                                                                \
    X(Ctc1, "ctc1")                                                                                \
    X(AddS, "add.s")                                                                               \
    X(SubS, "sub.s")                                                                               \
    X(MulS, "mul.s")                                                                               \
    X(DivS, "div.s")                                                                               \
    X(SqrtS, "sqrt.s")                                                                             \
    X(AbsS, "abs.s")                                                                               \
    X(MovS, "mov.s")                                                                               \
    X(NegS, "neg.s")                                                                               \
    X(RsqrtS, "rsqrt.s")                                                                           \
    X(AddaS, "adda.s")                                                                             \
    X(SubaS, "suba.s")                                                                             \
    X(MulaS, "mula.s")                                                                             \
    X(MaddS, "madd.s")                                                                             \
    X(MsubS, "msub.s")                                                                             \
    X(MaddaS, "madda.s")                                                                           \
    X(MsubaS, "msuba.s")                                                                           \
    X(CvtWS, "cvt.w.s")                                                                            \
    X(MaxS, "max.s")                                                                               \
    X(MinS, "min.s")                                                                               \
    X(CFS, "c.f.s")                                                                                \
    X(CEqS, "c.eq.s")                                                                              \
    X(CLtS, "c.lt.s")                                                                              \
    X(CLeS, "c.le.s")                                                                              \
    X(CvtSW, "cvt.s.w")

#define EE_OPS(X)                                                                                  \
    EE_CORE_OPS(X)                                                                                 \
    EE_MMI_OPS(X)                                                                                  \
    EE_FPU_OPS(X)

enum class EeOp : u16 {
#define X(op, name) op,
    EE_OPS(X)
#undef X
};

// Whether an instruction loads from memory, or stores to it, at its base register plus its
// offset. The coprocessors' are included.
constexpr bool ee_op_loads(EeOp op) {
    // clang-format off
    switch (op) {
    case EeOp::Lb: case EeOp::Lbu: case EeOp::Lh: case EeOp::Lhu: case EeOp::Lw: case EeOp::Lwu:
    case EeOp::Ld: case EeOp::Lwl: case EeOp::Lwr: case EeOp::Ldl: case EeOp::Ldr: case EeOp::Lq:
    case EeOp::Lwc1: case EeOp::Lqc2:
        return true;
    default:
        return false;
    }
    // clang-format on
}
constexpr bool ee_op_stores(EeOp op) {
    // clang-format off
    switch (op) {
    case EeOp::Sb: case EeOp::Sh: case EeOp::Sw: case EeOp::Sd: case EeOp::Swl: case EeOp::Swr:
    case EeOp::Sdl: case EeOp::Sdr: case EeOp::Sq: case EeOp::Swc1: case EeOp::Sqc2:
        return true;
    default:
        return false;
    }
    // clang-format on
}

// Whether an instruction is a branch or a jump: anything with a delay slot.
constexpr bool ee_op_branches(EeOp op) {
    // clang-format off
    switch (op) {
    case EeOp::Jr: case EeOp::Jalr: case EeOp::J: case EeOp::Jal:
    case EeOp::Bltz: case EeOp::Bgez: case EeOp::Bltzl: case EeOp::Bgezl:
    case EeOp::Bltzal: case EeOp::Bgezal: case EeOp::Bltzall: case EeOp::Bgezall:
    case EeOp::Beq: case EeOp::Bne: case EeOp::Blez: case EeOp::Bgtz:
    case EeOp::Beql: case EeOp::Bnel: case EeOp::Blezl: case EeOp::Bgtzl:
    case EeOp::Bc0f: case EeOp::Bc0t: case EeOp::Bc0fl: case EeOp::Bc0tl:
    case EeOp::Bc1f: case EeOp::Bc1t: case EeOp::Bc1fl: case EeOp::Bc1tl:
    case EeOp::Bc2f: case EeOp::Bc2t: case EeOp::Bc2fl: case EeOp::Bc2tl:
        return true;
    default: return false;
    }
    // clang-format on
}

std::string_view ee_op_name(EeOp op);

// The fields of an instruction word, with bit positions from the manual.
struct EeInstruction {
    u32 raw;

    constexpr u32 opcode() const { return bits(raw, 31, 26); }
    constexpr u32 rs() const { return bits(raw, 25, 21); }
    constexpr u32 rt() const { return bits(raw, 20, 16); }
    constexpr u32 rd() const { return bits(raw, 15, 11); }
    constexpr u32 sa() const { return bits(raw, 10, 6); }
    constexpr u32 funct() const { return bits(raw, 5, 0); }
    constexpr u32 immediate() const { return bits(raw, 15, 0); }
    constexpr s32 signed_immediate() const { return sign_extend<16>(immediate()); }
    constexpr u32 target() const { return bits(raw, 25, 0); }
};

EeOp decode_ee(EeInstruction instruction);
