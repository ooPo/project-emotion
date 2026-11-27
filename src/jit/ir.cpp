#include "jit/ir.h"

#include <format>

namespace ir {

namespace {

const char* name_of(Op op) {
    switch (op) {
    case Op::Const: return "const";
    case Op::StateAddr: return "state_addr";
    case Op::Load: return "load";
    case Op::Store: return "store";
    case Op::Add: return "add";
    case Op::Sub: return "sub";
    case Op::And: return "and";
    case Op::Or: return "or";
    case Op::Xor: return "xor";
    case Op::Not: return "not";
    case Op::Shl: return "shl";
    case Op::Shr: return "shr";
    case Op::Sar: return "sar";
    case Op::Add32: return "add32";
    case Op::Sub32: return "sub32";
    case Op::Shl32: return "shl32";
    case Op::Shr32: return "shr32";
    case Op::Sar32: return "sar32";
    case Op::Sext32: return "sext32";
    case Op::Zext32: return "zext32";
    case Op::Mul: return "mul";
    case Op::Lt: return "lt";
    case Op::Ltu: return "ltu";
    case Op::Gtu: return "gtu";
    case Op::Eq: return "eq";
    case Op::Ne: return "ne";
    case Op::Ge: return "ge";
    case Op::Select: return "select";
    case Op::Overflow32: return "overflow32";
    case Op::Unreported: return "unreported";
    case Op::Begin: return "begin";
    case Op::Guard: return "guard";
    case Op::End: return "end";
    case Op::Interpret: return "interpret";
    case Op::HostAddr: return "host_addr";
    case Op::LoadHost: return "load_host";
    case Op::StoreHost: return "store_host";
    case Op::Copy16: return "copy16";
    case Op::Call: return "call";
    case Op::Exit: return "exit";
    case Op::ExitIf: return "exit_if";
    case Op::Stop: return "stop";
    case Op::Return: return "return";
    case Op::Repeat: return "repeat";
    case Op::JumpIf: return "jump-if";
    case Op::Label: return "label";
    case Op::Branch: return "branch";
    case Op::Rebase: return "rebase";
    case Op::VLoad: return "vload";
    case Op::VStore: return "vstore";
    case Op::VLoadHost: return "vload_host";
    case Op::VStoreHost: return "vstore_host";
    case Op::VSplat: return "vsplat";
    case Op::VShuffle: return "vshuffle";
    case Op::VAnd: return "vand";
    case Op::VOr: return "vor";
    case Op::VXor: return "vxor";
    case Op::VAndNot: return "vandnot";
    case Op::VAddF: return "vaddf";
    case Op::VSubF: return "vsubf";
    case Op::VMulF: return "vmulf";
    case Op::VEqF: return "veqf";
    case Op::VNeF: return "vnef";
    case Op::VEq32: return "veq32";
    case Op::VGt32: return "vgt32";
    case Op::VSub32: return "vsub32";
    case Op::VSar32: return "vsar32";
    case Op::VToInt: return "vtoint";
    case Op::VFromInt: return "vfromint";
    case Op::VMask: return "vmask";
    case Op::VNarrow: return "vnarrow";
    case Op::VMaskNibbles: return "vmask-nibbles";
    }
    return "?";
}

} // namespace

std::string describe(const Block& block) {
    std::string out;
    for (std::size_t i = 0; i < block.operations.size(); ++i) {
        const Operation& o = block.operations[i];
        out += std::format("v{} = {}", i, name_of(o.op));
        for (const Value v : {o.a, o.b, o.c}) {
            if (v != none) {
                out += std::format(" v{}", v);
            }
        }
        out += std::format(" imm {:#x} size {}{} counted {}\n", o.imm, o.size,
                           o.sign ? " sign" : "", o.counted);
    }
    return out;
}

} // namespace ir
