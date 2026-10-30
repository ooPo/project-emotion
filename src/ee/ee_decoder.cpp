#include "ee/ee_decoder.h"

namespace {

EeOp decode_special(EeInstruction in) {
    switch (in.funct()) {
    case 0x00: return EeOp::Sll;
    case 0x02: return EeOp::Srl;
    case 0x03: return EeOp::Sra;
    case 0x04: return EeOp::Sllv;
    case 0x06: return EeOp::Srlv;
    case 0x07: return EeOp::Srav;
    case 0x08: return EeOp::Jr;
    case 0x09: return EeOp::Jalr;
    case 0x0A: return EeOp::Movz;
    case 0x0B: return EeOp::Movn;
    case 0x0C: return EeOp::Syscall;
    case 0x0D: return EeOp::Break;
    case 0x0F: return EeOp::Sync;
    case 0x10: return EeOp::Mfhi;
    case 0x11: return EeOp::Mthi;
    case 0x12: return EeOp::Mflo;
    case 0x13: return EeOp::Mtlo;
    case 0x14: return EeOp::Dsllv;
    case 0x16: return EeOp::Dsrlv;
    case 0x17: return EeOp::Dsrav;
    case 0x18: return EeOp::Mult;
    case 0x19: return EeOp::Multu;
    case 0x1A: return EeOp::Div;
    case 0x1B: return EeOp::Divu;
    case 0x20: return EeOp::Add;
    case 0x21: return EeOp::Addu;
    case 0x22: return EeOp::Sub;
    case 0x23: return EeOp::Subu;
    case 0x24: return EeOp::And;
    case 0x25: return EeOp::Or;
    case 0x26: return EeOp::Xor;
    case 0x27: return EeOp::Nor;
    case 0x28: return EeOp::Mfsa;
    case 0x29: return EeOp::Mtsa;
    case 0x2A: return EeOp::Slt;
    case 0x2B: return EeOp::Sltu;
    case 0x2C: return EeOp::Dadd;
    case 0x2D: return EeOp::Daddu;
    case 0x2E: return EeOp::Dsub;
    case 0x2F: return EeOp::Dsubu;
    case 0x30: return EeOp::Tge;
    case 0x31: return EeOp::Tgeu;
    case 0x32: return EeOp::Tlt;
    case 0x33: return EeOp::Tltu;
    case 0x34: return EeOp::Teq;
    case 0x36: return EeOp::Tne;
    case 0x38: return EeOp::Dsll;
    case 0x3A: return EeOp::Dsrl;
    case 0x3B: return EeOp::Dsra;
    case 0x3C: return EeOp::Dsll32;
    case 0x3E: return EeOp::Dsrl32;
    case 0x3F: return EeOp::Dsra32;
    default: return EeOp::Unknown;
    }
}

EeOp decode_regimm(EeInstruction in) {
    switch (in.rt()) {
    case 0x00: return EeOp::Bltz;
    case 0x01: return EeOp::Bgez;
    case 0x02: return EeOp::Bltzl;
    case 0x03: return EeOp::Bgezl;
    case 0x08: return EeOp::Tgei;
    case 0x09: return EeOp::Tgeiu;
    case 0x0A: return EeOp::Tlti;
    case 0x0B: return EeOp::Tltiu;
    case 0x0C: return EeOp::Teqi;
    case 0x0E: return EeOp::Tnei;
    case 0x10: return EeOp::Bltzal;
    case 0x11: return EeOp::Bgezal;
    case 0x12: return EeOp::Bltzall;
    case 0x13: return EeOp::Bgezall;
    case 0x18: return EeOp::Mtsab;
    case 0x19: return EeOp::Mtsah;
    default: return EeOp::Unknown;
    }
}

EeOp decode_mmi(EeInstruction in) {
    constexpr u32 mmi2 = 0x09;
    constexpr u32 pcpyld = 0x0E;

    if (in.funct() == mmi2 && in.sa() == pcpyld) {
        return EeOp::Pcpyld;
    }
    return EeOp::Unknown;
}

} // namespace

std::string_view ee_op_name(EeOp op) {
    switch (op) {
#define X(op, name)                                                                                \
    case EeOp::op: return name;
        EE_OPS(X)
#undef X
    }
    return "unknown";
}

EeOp decode_ee(EeInstruction in) {
    switch (in.opcode()) {
    case 0x00: return decode_special(in);
    case 0x01: return decode_regimm(in);
    case 0x02: return EeOp::J;
    case 0x03: return EeOp::Jal;
    case 0x04: return EeOp::Beq;
    case 0x05: return EeOp::Bne;
    case 0x06: return EeOp::Blez;
    case 0x07: return EeOp::Bgtz;
    case 0x08: return EeOp::Addi;
    case 0x09: return EeOp::Addiu;
    case 0x0A: return EeOp::Slti;
    case 0x0B: return EeOp::Sltiu;
    case 0x0C: return EeOp::Andi;
    case 0x0D: return EeOp::Ori;
    case 0x0E: return EeOp::Xori;
    case 0x0F: return EeOp::Lui;
    case 0x14: return EeOp::Beql;
    case 0x15: return EeOp::Bnel;
    case 0x16: return EeOp::Blezl;
    case 0x17: return EeOp::Bgtzl;
    case 0x18: return EeOp::Daddi;
    case 0x19: return EeOp::Daddiu;
    case 0x1A: return EeOp::Ldl;
    case 0x1B: return EeOp::Ldr;
    case 0x1C: return decode_mmi(in);
    case 0x1E: return EeOp::Lq;
    case 0x1F: return EeOp::Sq;
    case 0x20: return EeOp::Lb;
    case 0x21: return EeOp::Lh;
    case 0x22: return EeOp::Lwl;
    case 0x23: return EeOp::Lw;
    case 0x24: return EeOp::Lbu;
    case 0x25: return EeOp::Lhu;
    case 0x26: return EeOp::Lwr;
    case 0x27: return EeOp::Lwu;
    case 0x28: return EeOp::Sb;
    case 0x29: return EeOp::Sh;
    case 0x2A: return EeOp::Swl;
    case 0x2B: return EeOp::Sw;
    case 0x2C: return EeOp::Sdl;
    case 0x2D: return EeOp::Sdr;
    case 0x2E: return EeOp::Swr;
    case 0x2F: return EeOp::Cache;
    case 0x33: return EeOp::Pref;
    case 0x37: return EeOp::Ld;
    case 0x3F: return EeOp::Sd;
    default: return EeOp::Unknown;
    }
}
