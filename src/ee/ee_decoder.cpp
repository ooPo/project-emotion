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
    default: return EeOp::Reserved;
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
    default: return EeOp::Reserved;
    }
}

EeOp decode_mmi0(EeInstruction in) {
    switch (in.sa()) {
    case 0x00: return EeOp::Paddw;
    case 0x01: return EeOp::Psubw;
    case 0x02: return EeOp::Pcgtw;
    case 0x03: return EeOp::Pmaxw;
    case 0x04: return EeOp::Paddh;
    case 0x05: return EeOp::Psubh;
    case 0x06: return EeOp::Pcgth;
    case 0x07: return EeOp::Pmaxh;
    case 0x08: return EeOp::Paddb;
    case 0x09: return EeOp::Psubb;
    case 0x0A: return EeOp::Pcgtb;
    case 0x10: return EeOp::Paddsw;
    case 0x11: return EeOp::Psubsw;
    case 0x12: return EeOp::Pextlw;
    case 0x13: return EeOp::Ppacw;
    case 0x14: return EeOp::Paddsh;
    case 0x15: return EeOp::Psubsh;
    case 0x16: return EeOp::Pextlh;
    case 0x17: return EeOp::Ppach;
    case 0x18: return EeOp::Paddsb;
    case 0x19: return EeOp::Psubsb;
    case 0x1A: return EeOp::Pextlb;
    case 0x1B: return EeOp::Ppacb;
    case 0x1E: return EeOp::Pext5;
    case 0x1F: return EeOp::Ppac5;
    default: return EeOp::Reserved;
    }
}

EeOp decode_mmi1(EeInstruction in) {
    switch (in.sa()) {
    case 0x01: return EeOp::Pabsw;
    case 0x02: return EeOp::Pceqw;
    case 0x03: return EeOp::Pminw;
    case 0x04: return EeOp::Padsbh;
    case 0x05: return EeOp::Pabsh;
    case 0x06: return EeOp::Pceqh;
    case 0x07: return EeOp::Pminh;
    case 0x0A: return EeOp::Pceqb;
    case 0x10: return EeOp::Padduw;
    case 0x11: return EeOp::Psubuw;
    case 0x12: return EeOp::Pextuw;
    case 0x14: return EeOp::Padduh;
    case 0x15: return EeOp::Psubuh;
    case 0x16: return EeOp::Pextuh;
    case 0x18: return EeOp::Paddub;
    case 0x19: return EeOp::Psubub;
    case 0x1A: return EeOp::Pextub;
    case 0x1B: return EeOp::Qfsrv;
    default: return EeOp::Reserved;
    }
}

EeOp decode_mmi2(EeInstruction in) {
    switch (in.sa()) {
    case 0x00: return EeOp::Pmaddw;
    case 0x02: return EeOp::Psllvw;
    case 0x03: return EeOp::Psrlvw;
    case 0x04: return EeOp::Pmsubw;
    case 0x08: return EeOp::Pmfhi;
    case 0x09: return EeOp::Pmflo;
    case 0x0A: return EeOp::Pinth;
    case 0x0C: return EeOp::Pmultw;
    case 0x0D: return EeOp::Pdivw;
    case 0x0E: return EeOp::Pcpyld;
    case 0x10: return EeOp::Pmaddh;
    case 0x11: return EeOp::Phmadh;
    case 0x12: return EeOp::Pand;
    case 0x13: return EeOp::Pxor;
    case 0x14: return EeOp::Pmsubh;
    case 0x15: return EeOp::Phmsbh;
    case 0x1A: return EeOp::Pexeh;
    case 0x1B: return EeOp::Prevh;
    case 0x1C: return EeOp::Pmulth;
    case 0x1D: return EeOp::Pdivbw;
    case 0x1E: return EeOp::Pexew;
    case 0x1F: return EeOp::Prot3w;
    default: return EeOp::Reserved;
    }
}

EeOp decode_mmi3(EeInstruction in) {
    switch (in.sa()) {
    case 0x00: return EeOp::Pmadduw;
    case 0x03: return EeOp::Psravw;
    case 0x08: return EeOp::Pmthi;
    case 0x09: return EeOp::Pmtlo;
    case 0x0A: return EeOp::Pinteh;
    case 0x0C: return EeOp::Pmultuw;
    case 0x0D: return EeOp::Pdivuw;
    case 0x0E: return EeOp::Pcpyud;
    case 0x12: return EeOp::Por;
    case 0x13: return EeOp::Pnor;
    case 0x1A: return EeOp::Pexch;
    case 0x1B: return EeOp::Pcpyh;
    case 0x1E: return EeOp::Pexcw;
    default: return EeOp::Reserved;
    }
}

EeOp decode_pmfhl(EeInstruction in) {
    switch (in.sa()) {
    case 0x00: return EeOp::PmfhlLw;
    case 0x01: return EeOp::PmfhlUw;
    case 0x02: return EeOp::PmfhlSlw;
    case 0x03: return EeOp::PmfhlLh;
    case 0x04: return EeOp::PmfhlSh;
    default: return EeOp::Reserved;
    }
}

EeOp decode_mmi(EeInstruction in) {
    switch (in.funct()) {
    case 0x00: return EeOp::Madd;
    case 0x01: return EeOp::Maddu;
    case 0x04: return EeOp::Plzcw;
    case 0x10: return EeOp::Mfhi1;
    case 0x11: return EeOp::Mthi1;
    case 0x12: return EeOp::Mflo1;
    case 0x13: return EeOp::Mtlo1;
    case 0x18: return EeOp::Mult1;
    case 0x19: return EeOp::Multu1;
    case 0x1A: return EeOp::Div1;
    case 0x1B: return EeOp::Divu1;
    case 0x20: return EeOp::Madd1;
    case 0x21: return EeOp::Maddu1;
    case 0x34: return EeOp::Psllh;
    case 0x36: return EeOp::Psrlh;
    case 0x37: return EeOp::Psrah;
    case 0x3C: return EeOp::Psllw;
    case 0x3E: return EeOp::Psrlw;
    case 0x3F: return EeOp::Psraw;
    case 0x08: return decode_mmi0(in);
    case 0x09: return decode_mmi2(in);
    case 0x28: return decode_mmi1(in);
    case 0x29: return decode_mmi3(in);
    case 0x30: return decode_pmfhl(in);
    case 0x31: return in.sa() == 0 ? EeOp::PmthlLw : EeOp::Reserved;
    default: return EeOp::Reserved;
    }
}

EeOp decode_cop0(EeInstruction in) {
    switch (in.rs()) {
    case 0x00: return EeOp::Mfc0;
    case 0x04: return EeOp::Mtc0;
    case 0x08:
        switch (in.rt()) {
        case 0x00: return EeOp::Bc0f;
        case 0x01: return EeOp::Bc0t;
        case 0x02: return EeOp::Bc0fl;
        case 0x03: return EeOp::Bc0tl;
        default: return EeOp::Reserved;
        }
    case 0x10:
        switch (in.funct()) {
        case 0x01: return EeOp::Tlbr;
        case 0x02: return EeOp::Tlbwi;
        case 0x06: return EeOp::Tlbwr;
        case 0x08: return EeOp::Tlbp;
        case 0x18: return EeOp::Eret;
        case 0x38: return EeOp::Ei;
        case 0x39: return EeOp::Di;
        default: return EeOp::Reserved;
        }
    default: return EeOp::Reserved;
    }
}

EeOp decode_cop1(EeInstruction in) {
    switch (in.rs()) {
    case 0x00: return EeOp::Mfc1;
    case 0x02: return EeOp::Cfc1;
    case 0x04: return EeOp::Mtc1;
    case 0x06: return EeOp::Ctc1;
    case 0x08:
        switch (in.rt()) {
        case 0x00: return EeOp::Bc1f;
        case 0x01: return EeOp::Bc1t;
        case 0x02: return EeOp::Bc1fl;
        case 0x03: return EeOp::Bc1tl;
        default: return EeOp::Reserved;
        }
    case 0x10:
        switch (in.funct()) {
        case 0x00: return EeOp::AddS;
        case 0x01: return EeOp::SubS;
        case 0x02: return EeOp::MulS;
        case 0x03: return EeOp::DivS;
        case 0x04: return EeOp::SqrtS;
        case 0x05: return EeOp::AbsS;
        case 0x06: return EeOp::MovS;
        case 0x07: return EeOp::NegS;
        case 0x16: return EeOp::RsqrtS;
        case 0x18: return EeOp::AddaS;
        case 0x19: return EeOp::SubaS;
        case 0x1A: return EeOp::MulaS;
        case 0x1C: return EeOp::MaddS;
        case 0x1D: return EeOp::MsubS;
        case 0x1E: return EeOp::MaddaS;
        case 0x1F: return EeOp::MsubaS;
        case 0x24: return EeOp::CvtWS;
        case 0x28: return EeOp::MaxS;
        case 0x29: return EeOp::MinS;
        case 0x30: return EeOp::CFS;
        case 0x32: return EeOp::CEqS;
        case 0x34: return EeOp::CLtS;
        case 0x36: return EeOp::CLeS;
        default: return EeOp::Reserved;
        }
    case 0x14: return in.funct() == 0x20 ? EeOp::CvtSW : EeOp::Reserved;
    default: return EeOp::Reserved;
    }
}

// Instructions with rs of 0x10 and above are VU0 macro instructions, which aren't implemented yet.
EeOp decode_cop2(EeInstruction in) {
    switch (in.rs()) {
    case 0x01: return EeOp::Qmfc2;
    case 0x02: return EeOp::Cfc2;
    case 0x05: return EeOp::Qmtc2;
    case 0x06: return EeOp::Ctc2;
    case 0x08:
        switch (in.rt()) {
        case 0x00: return EeOp::Bc2f;
        case 0x01: return EeOp::Bc2t;
        case 0x02: return EeOp::Bc2fl;
        case 0x03: return EeOp::Bc2tl;
        default: return EeOp::Reserved;
        }
    default: return in.rs() >= 0x10 ? EeOp::Unimplemented : EeOp::Reserved;
    }
}

} // namespace

std::string_view ee_op_name(EeOp op) {
    switch (op) {
#define X(op, name)                                                                                \
    case EeOp::op: return name;
        EE_OPS(X)
#undef X
    }
    return "reserved";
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
    case 0x10: return decode_cop0(in);
    case 0x11: return decode_cop1(in);
    case 0x31: return EeOp::Lwc1;
    case 0x39: return EeOp::Swc1;
    case 0x12: return decode_cop2(in);
    case 0x36: return EeOp::Lqc2;
    case 0x3E: return EeOp::Sqc2;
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
    default: return EeOp::Reserved;
    }
}
