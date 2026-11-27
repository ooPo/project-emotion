#pragma once

#include "common/types.h"

#include <algorithm>
#include <array>
#include <initializer_list>
#include <string>
#include <vector>

// The JIT's intermediate representation (docs/jit-ir.md): what a front end makes of a stretch of
// guest code, and a back end turns into host code. It knows no guest: guest registers are state
// at offsets from the state pointer, and what only a guest's interpreter can do is a call out.
//
// A block is a list of operations. Each that produces something produces one value, named by its
// index: 64 bits, where a 32-bit operation sign-extends its result, as MIPS does, or, for the
// vector operations, 128 bits as four 32-bit lanes, X lowest. Operations run in order, except that
// a guard jumps to its group's fallback and an exit leaves the block.
namespace ir {

using Value = u32;
inline constexpr Value none = 0xFFFFFFFF;

enum class Op : u8 {
    // Values.
    Const,      // imm
    StateAddr,  // The host address of the state at offset imm
    Load,       // From the state at offset imm, `size` bytes, sign-extended if `sign`
    Store,      // a to the state at offset imm, `size` bytes
    Add,        // a + b
    Sub,        // a - b
    And,        // a & b
    Or,         // a | b
    Xor,        // a ^ b
    Not,        // ~a
    Shl,        // a << (b & 63)
    Shr,        // a >> (b & 63), logical
    Sar,        // a >> (b & 63), arithmetic
    Add32,      // The low words added, sign-extended
    Sub32,      // The low words subtracted, sign-extended
    Shl32,      // The low word shifted left by b & 31, sign-extended
    Shr32,      // The low word shifted right by b & 31, logically, sign-extended
    Sar32,      // The low word shifted right by b & 31, arithmetically, sign-extended
    Sext32,     // The low word, sign-extended
    Zext32,     // The low word, zero-extended
    Mul,        // The low 64 bits of a * b
    Lt,         // 1 if a < b as signed, else 0
    Ltu,        // 1 if a < b as unsigned, else 0
    Gtu,        // 1 if a > b as unsigned, else 0
    Eq,         // 1 if a == b, else 0
    Ne,         // 1 if a != b, else 0
    Ge,         // 1 if a >= b as signed, else 0
    Select,     // b if a != 0, else c
    Overflow32, // 1 if the low words of a + b overflow as signed, else 0
    Unreported, // The cycles counted through this operation that the run hasn't been told of

    // Instruction groups: an instruction compiled with its interpreter behind it. The group's
    // guards jump to its fallback, which hands the instruction to the guest's interpreter, after
    // which the block carries on or stops.
    Begin,     // Starts a group: `call` is its fallback, `call_args` what it's told
    Guard,     // To the fallback if a != 0
    End,       // Ends the group
    Interpret, // An instruction for the interpreter alone: a group that's all fallback

    // Memory, through the fast-page tables: the host address of guest address a for `size`
    // bytes, loading or, with `sign` set, storing. A misaligned access, or one whose page isn't in
    // the tables, goes to the group's fallback.
    HostAddr,
    LoadHost,  // From host address a, `size` bytes, sign-extended if `sign`
    StoreHost, // b to host address a, `size` bytes
    Copy16,    // 16 bytes from host address a to host address b

    // A direct call of `call` with `call_args`, returning a value, or none if `size` is 0.
    Call,

    // Leaving the block, for the next guest address: imm, or a if a isn't none. `counted` is
    // what the block has cost by then.
    Exit,
    ExitIf, // The same if b != 0, else on
    Stop,   // The interpreter left everything as it should be: back to the run, reported
    Return, // Back to the run with the value a, for a guest whose blocks are functions
    Repeat, // Back to the block's first operation if a != 0, which no value outlives
    // On to the host code at b if a != 0, leaving as Return does but into another block's code,
    // as the run would have entered it, else on
    JumpIf,
    // A place in the block that Branch goes to, named by imm. No value made before a label is
    // used after it, so nothing is held in a register there, whichever way it's reached.
    Label,
    Branch, // To the label named imm, if a is none or a != 0, else on
    // The cycles counted through imm become reported, less themselves: what follows counts its
    // own cycles from zero again with those carried, as a link carries them into the next block.
    // A trace of blocks joins them with it.
    Rebase,

    // Vectors: four 32-bit lanes. The float operations run in the host's float mode, which the
    // guest's JIT sets, and are given no infinities or NaNs, on which the hosts differ.
    VLoad,      // 16 bytes from the state at offset imm
    VStore,     // a to the state at offset imm
    VLoadHost,  // 16 bytes from host address a
    VStoreHost, // b to host address a
    VSplat,     // The low word of a, in every lane
    VShuffle,   // Lane n is a's lane (imm >> 2n) & 3
    VAnd,       // a & b
    VOr,        // a | b
    VXor,       // a ^ b
    VAndNot,    // a & ~b
    VAddF,      // a + b, as floats
    VSubF,      // a - b, as floats
    VMulF,      // a * b, as floats
    VEqF,       // All ones in each lane where a == b as floats, else zero
    VNeF,       // All ones where a != b as floats
    VEq32,      // All ones where a == b as integers
    VGt32,      // All ones where a > b as signed integers
    VSub32,     // a - b, as integers
    VSar32,     // a >> (imm & 31), arithmetic, in each lane
    VToInt,     // a's floats as integers, truncated, and limited to the integers' range
    VFromInt,   // a's integers as floats
    VMask,      // Each lane's sign as a bit, X as 8, Y 4, Z 2 and W 1, as a 64-bit value
    VNarrow,    // a's and b's lanes, each saturated to 16 bits, as eight 16-bit lanes, a's first
    // The signs of a's and b's eight 16-bit lanes as 16 bits, four nibbles in turn, each X as 8:
    // a's first four lanes give bits 3 to 0, its next four 7 to 4, b's 11 to 8 and 15 to 12
    VMaskNibbles,
};

// Whether an operation's value is a vector.
inline bool is_vector(Op op) {
    return op >= Op::VLoad && op != Op::VStore && op != Op::VStoreHost && op != Op::VMask &&
           op != Op::VMaskNibbles;
}

// An argument to a call: a value, a constant, or the state or the JIT.
struct Arg {
    enum class Kind : u8 { value, constant, state, jit, unreported } kind = Kind::constant;
    u64 constant = 0; // Or the value's index
};

// A call's arguments, up to six, without allocating.
class Args {
public:
    Args() = default;
    Args(std::initializer_list<Arg> list) : count_{static_cast<u8>(list.size())} {
        std::copy(list.begin(), list.end(), items_.begin());
    }
    std::size_t size() const { return count_; }
    const Arg& operator[](std::size_t n) const { return items_[n]; }

private:
    std::array<Arg, 6> items_{};
    u8 count_ = 0;
};

struct Operation {
    Op op{};
    u8 size = 8;
    bool sign = false;
    Value a = none;
    Value b = none;
    Value c = none;
    u64 imm = 0;
    u32 counted = 0; // The block's cycles through this operation, by its costs
    const void* call = nullptr;
    Args call_args{};
};

struct Block {
    std::vector<Operation> operations;

    Value add(Operation operation) {
        operations.push_back(std::move(operation));
        return static_cast<Value>(operations.size() - 1);
    }
};

// The block, one operation a line, for tests and logs.
std::string describe(const Block& block);

} // namespace ir
