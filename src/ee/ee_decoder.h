#pragma once

#include "common/bits.h"
#include "common/types.h"

#include <string_view>

// Every instruction the decoder recognises, with its assembler mnemonic.
#define EE_OPS(X)                                                                                  \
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
    X(Pcpyld, "pcpyld")                                                                            \
    X(Unknown, "unknown")

enum class EeOp : u16 {
#define X(op, name) op,
    EE_OPS(X)
#undef X
};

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
