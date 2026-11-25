#include "vu/vu_jit.h"

#include "common/bits.h"
#include "common/perf_map.h"
#include "jit/ir.h"
#include "vu/vector_unit.h"
#include "vu/vu_core.h"
#include "vu/vu_hazards.h"
#include "vu/vu_lower.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstring>
#include <new>
#include <optional>
#include <type_traits>

namespace {

using ir::Op;
using ir::Value;

constexpr std::size_t code_size = 16 * 1024 * 1024;
constexpr std::size_t largest_block_code = 64 * 1024;
constexpr u32 longest_block = 64; // Pairs
constexpr std::size_t programs_kept = 8; // Blocks kept for each start, from different programs

static_assert(std::is_standard_layout_v<VuRegisters>);
constexpr auto q_offset = static_cast<s32>(offsetof(VuRegisters, q));
constexpr auto i_offset = static_cast<s32>(offsetof(VuRegisters, i));
constexpr auto p_offset = static_cast<s32>(offsetof(VuRegisters, p));
constexpr auto acc_offset = static_cast<s32>(offsetof(VuRegisters, acc));
constexpr auto mac_offset = static_cast<s32>(offsetof(VuRegisters, mac));
constexpr auto status_offset = static_cast<s32>(offsetof(VuRegisters, status));
constexpr auto clipping_offset = static_cast<s32>(offsetof(VuRegisters, clipping));
constexpr auto cycle_offset = static_cast<s32>(offsetof(VuRegisters, cycle));
constexpr auto history_offset = static_cast<s32>(offsetof(VuRegisters, flag_history));
static_assert(offsetof(VuRegisters::FlagSnapshot, mac) == 8 &&
              offsetof(VuRegisters::FlagSnapshot, status) == 12 &&
              offsetof(VuRegisters::FlagSnapshot, clipping) == 16 &&
              sizeof(VuRegisters::FlagSnapshot) == 32);
constexpr s32 vf_offset(u32 reg) {
    return static_cast<s32>(offsetof(VuRegisters, vf) + reg * sizeof(VuVector));
}
constexpr s32 vf_ready_offset(u32 reg, u32 lane) {
    return static_cast<s32>(offsetof(VuRegisters, vf_ready) + (reg * 4 + lane) * sizeof(u64));
}
constexpr s32 vi_ready_offset(u32 reg) {
    return static_cast<s32>(offsetof(VuRegisters, vi_ready) + reg * sizeof(u64));
}
constexpr s32 vi_offset(u32 reg) {
    return static_cast<s32>(offsetof(VuRegisters, vi) + reg * sizeof(u16));
}

// What the compiled arithmetic reads.
struct alignas(16) Constants {
    VuVector exponent;
    VuVector sign;
    VuVector largest;
    VuVector magnitude;
    VuVector zero;
    std::array<VuVector, 16> dest;      // The lanes each DEST selects
    std::array<VuVector, 4> scale_up;   // 2^0, 2^4, 2^12 and 2^15, for FTOI
    std::array<VuVector, 4> scale_down; // Their inverses, for ITOF
    // CLIP's six new flags, from the lanes above the limit, X as 4, Y 2 and Z 1, and those below
    // its negative, three bits up.
    std::array<u8, 64> clip_flags;
};

constexpr Constants make_constants() {
    Constants c{};
    c.exponent = {0x7F800000, 0x7F800000, 0x7F800000, 0x7F800000};
    c.sign = {0x80000000, 0x80000000, 0x80000000, 0x80000000};
    c.largest = {0x7F7FFFFF, 0x7F7FFFFF, 0x7F7FFFFF, 0x7F7FFFFF};
    c.magnitude = {0x7FFFFFFF, 0x7FFFFFFF, 0x7FFFFFFF, 0x7FFFFFFF};
    for (u32 dest = 0; dest < 16; ++dest) {
        for (u32 lane = 0; lane < 4; ++lane) {
            c.dest[dest][lane] = ((dest >> (3 - lane)) & 1) != 0 ? 0xFFFFFFFF : 0;
        }
    }
    constexpr std::array<u32, 4> fractions = {0, 4, 12, 15};
    for (u32 i = 0; i < 4; ++i) {
        for (u32 lane = 0; lane < 4; ++lane) {
            c.scale_up[i][lane] = (127 + fractions[i]) << 23;
            c.scale_down[i][lane] = (127 - fractions[i]) << 23;
        }
    }
    // Lane X (0), Y (1) and Z (2) set flag bits 2 * lane above and 2 * lane + 1 below.
    for (u32 index = 0; index < 64; ++index) {
        u32 flags = 0;
        for (u32 lane = 0; lane < 3; ++lane) {
            flags |= ((index >> (2 - lane)) & 1) << (lane * 2);
            flags |= ((index >> (5 - lane)) & 1) << (lane * 2 + 1);
        }
        c.clip_flags[index] = static_cast<u8>(flags);
    }
    return c;
}

constexpr Constants initial_constants = make_constants();
constexpr std::size_t data_page = 4096; // The frame and the constants, before the routines
static_assert(sizeof(Constants) + sizeof(VuJit::Frame) <= data_page);

u32 word_at(std::span<const u8> code, u32 address) {
    u32 value;
    std::memcpy(&value, code.data() + (address & (code.size() - 1)), sizeof(value));
    return value;
}

// Whether the interpreter must run a pair, rather than a block: anything that changes the flow,
// waits, or ends the program.
bool ends_block(u32 lower, u32 upper) {
    if ((upper & vu_upper_end) != 0) {
        return true;
    }
    if ((upper & 0x7FF) != vu_upper_nop && decode_vu_upper(upper).run == nullptr) {
        return true; // Unknown, which the interpreter warns about
    }
    if (!vu_pair_has_lower(lower, upper)) {
        return false;
    }
    // Branches and jumps, and XGKICK, which may wait for PATH1.
    const VuLowerOp op = decode_vu_lower(lower);
    return vu_lower_branches(op) || op == VuLowerOp::Xgkick;
}

bool is_branch(u32 lower, u32 upper) {
    return vu_pair_has_lower(lower, upper) && vu_lower_branches(decode_vu_lower(lower));
}

// Which lanes of each register, and of ACC, hold what the fast arithmetic itself left there in
// this block, as DEST: X is 8. In the PS2's host mode, which rounds toward zero and flushes
// denormals, arithmetic never makes an exponent of 255 or a denormal, so such a lane is in host
// form already, and needn't be converted again. VF0 always is.
struct HostForm {
    static constexpr u32 accumulator = 32;
    std::array<u8, 33> lanes{};

    HostForm() { forget(); }
    void forget() {
        lanes.fill(0);
        lanes[0] = 0xF;
    }
    bool has(u32 reg, u32 dest) const { return (lanes[reg] & dest) == dest; }
};

// The calls a block makes that its group's fallback needs to go on afterwards.
u64 settle_then_go(VuCore* core) {
    VuJitCalls::settle(core);
    return 1;
}
u64 lower_then_go(VuCore* core, u64 raw, u64 op, u64 next_pc) {
    VuJitCalls::lower(core, static_cast<u32>(raw), static_cast<u32>(op), static_cast<u32>(next_pc));
    return 1;
}
// VU0's accesses to VU1's registers, at quadword VI[base] + offset.
u64 read_window_then_go(VuCore* core, VuRegisters* registers, u64 base, u64 offset, u32* into) {
    VuJitCalls::read_window(core, registers->vi[base] + static_cast<u32>(offset), into);
    return 1;
}
u64 write_vector_then_go(VuCore* core, VuRegisters* registers, u64 base, u64 offset, u64 dest,
                         u64 fs) {
    VuJitCalls::write_window_vector(core, registers->vi[base] + static_cast<u32>(offset),
                                    static_cast<u32>(dest), static_cast<u32>(fs));
    return 1;
}
u64 write_integer_then_go(VuCore* core, VuRegisters* registers, u64 base, u64 offset, u64 dest,
                          u64 it) {
    VuJitCalls::write_window_integer(core, registers->vi[base] + static_cast<u32>(offset),
                                     static_cast<u32>(dest), static_cast<u32>(it));
    return 1;
}

// A block's IR, with what its parts share: the state is the unit's registers and the JIT the
// core, and the cycle stays in the registers, where every call finds it.
class Builder {
public:
    Builder(ir::Block& block, const Constants& pool) : block_{block}, constants{pool} {}

    Value add(ir::Operation o) { return block_.add(o); }
    Value constant(u64 value) { return add({.op = Op::Const, .imm = value}); }
    Value pointer(const void* at) { return constant(reinterpret_cast<u64>(at)); }
    Value load(s32 offset, u8 size, bool sign = false) {
        return add({.op = Op::Load, .size = size, .sign = sign, .imm = static_cast<u64>(offset)});
    }
    void store(s32 offset, Value value, u8 size) {
        add({.op = Op::Store, .size = size, .a = value, .imm = static_cast<u64>(offset)});
    }
    Value load_at(Value at, u8 size, bool sign = false) {
        return add({.op = Op::LoadHost, .size = size, .sign = sign, .a = at});
    }
    void store_at(Value at, Value value, u8 size) {
        add({.op = Op::StoreHost, .size = size, .a = at, .b = value});
    }
    Value binary(Op op, Value a, Value b) { return add({.op = op, .a = a, .b = b}); }
    Value unary(Op op, Value a) { return add({.op = op, .a = a}); }

    Value vload(s32 offset) { return add({.op = Op::VLoad, .imm = static_cast<u64>(offset)}); }
    void vstore(s32 offset, Value value) {
        add({.op = Op::VStore, .a = value, .imm = static_cast<u64>(offset)});
    }
    Value vload_at(Value at) { return add({.op = Op::VLoadHost, .a = at}); }
    void vstore_at(Value at, Value value) { add({.op = Op::VStoreHost, .a = at, .b = value}); }
    Value vconstant(const VuVector& value) { return vload_at(pointer(value.data())); }
    Value splat(Value scalar) { return add({.op = Op::VSplat, .a = scalar}); }
    Value shuffle(Value v, u32 order) { return add({.op = Op::VShuffle, .a = v, .imm = order}); }
    Value vsar(Value v, u32 bits) { return add({.op = Op::VSar32, .a = v, .imm = bits}); }

    Value vi(u32 reg) { return load(vi_offset(reg), 2); }
    void set_vi(u32 reg, Value value) { store(vi_offset(reg), value, 2); }
    // The cycle, read once until something it calls may move it.
    Value cycle() {
        if (cycle_ == ir::none) {
            cycle_ = load(cycle_offset, 8);
        }
        return cycle_;
    }
    void set_cycle(Value value) {
        store(cycle_offset, value, 8);
        cycle_ = value;
    }

    void call(const void* function, ir::Args args) {
        add({.op = Op::Call, .size = 0, .call = function, .call_args = args});
        cycle_ = ir::none;
    }
    // A group whose fallback calls `function` with `args` and goes on. What's read inside it
    // isn't there after it on the fallback's way, which may also move the cycle.
    void begin(const void* function, ir::Args args) {
        add({.op = Op::Begin, .call = function, .call_args = args});
    }
    void guard(Value condition) { add({.op = Op::Guard, .a = condition}); }
    void end() {
        add({.op = Op::End});
        cycle_ = ir::none;
    }

    // `taken` in the lanes DEST selects, and `kept` in the rest.
    Value blend(Value taken, Value kept, u32 dest) {
        const Value mask = vconstant(constants.dest[dest]);
        return binary(Op::VOr, binary(Op::VAnd, taken, mask), binary(Op::VAndNot, kept, mask));
    }
    // VF[target]'s lanes in DEST become `value`, unless it's VF0.
    void write_lanes(u32 target, u32 dest, Value value) {
        if (target == 0) {
            return;
        }
        if (dest == 0xF) {
            vstore(vf_offset(target), value);
        } else {
            vstore(vf_offset(target), blend(value, vload(vf_offset(target)), dest));
        }
    }

private:
    ir::Block& block_;
    const Constants& constants;
    Value cycle_ = ir::none;
};

using ArgKind = ir::Arg::Kind;

// The fast arithmetic, as vu_arithmetic.cpp's arithmetic_fast does it, operation for operation,
// so that both give the same bits.
class ArithmeticCompiler {
public:
    ArithmeticCompiler(Builder& b, const Constants& pool) : b_{b}, constants{pool} {}

    // Records the lanes it writes in `host_form`, and converts only what isn't in host form.
    void compile(const VuArithmetic& op, HostForm& host_form) {
        using enum VuOperation;
        const VuFields& f = op.fields;
        const u32 dest = f.dest;

        // Lanes outside DEST reach neither the result nor the flags.
        Value a = b_.vload(vf_offset(f.fs));
        if (!host_form.has(f.fs, dest)) {
            a = to_host_input(a);
        }
        Value second = ir::none;
        bool second_in_host_form = false;
        switch (op.second) {
        case VuSecond::Register:
            second = b_.vload(vf_offset(f.ft));
            second_in_host_form = host_form.has(f.ft, dest);
            break;
        case VuSecond::Broadcast:
            second = b_.splat(b_.load(vf_offset(f.ft) + static_cast<s32>(f.broadcast * 4), 4));
            second_in_host_form = host_form.has(f.ft, 8u >> f.broadcast);
            break;
        case VuSecond::I: second = b_.splat(b_.load(i_offset, 4)); break;
        case VuSecond::Q: second = b_.splat(b_.load(q_offset, 4)); break;
        }
        if (!second_in_host_form) {
            second = to_host_input(second);
        }

        Value sticky = b_.constant(0); // From a multiply-add's product
        Value result = ir::none;
        Value underflows = ir::none; // The lanes whose zero means an underflow
        switch (op.operation) {
        case Add:
            underflows = could_underflow(a, second);
            result = b_.binary(Op::VAddF, a, second);
            break;
        case Subtract: {
            const Value negative = negate(second);
            underflows = could_underflow(a, negative);
            result = b_.binary(Op::VAddF, a, negative);
            break;
        }
        case Multiply:
            underflows = both_nonzero(a, second);
            result = b_.binary(Op::VMulF, a, second);
            break;
        case MultiplyAdd:
        case MultiplySubtract: {
            // The product's flags reach only the sticky ones.
            const Value product_underflows = both_nonzero(a, second);
            const Value product = b_.binary(Op::VMulF, a, second);
            sticky = any_flags(lane_flags(product, product_underflows, dest));
            Value accumulator = b_.vload(acc_offset);
            if (!host_form.has(HostForm::accumulator, dest)) {
                accumulator = to_host_input(accumulator);
            }
            const Value term = op.operation == MultiplySubtract ? negate(product) : product;
            underflows = could_underflow(accumulator, term);
            result = b_.binary(Op::VAddF, accumulator, term);
            break;
        }
        }

        // All four lanes go straight in; fewer are blended with what was there.
        if (op.to_accumulator || f.fd != 0) {
            const s32 target = op.to_accumulator ? acc_offset : vf_offset(f.fd);
            if (dest == 0xF) {
                b_.vstore(target, result);
            } else {
                b_.vstore(target, b_.blend(result, b_.vload(target), dest));
            }
            host_form.lanes[op.to_accumulator ? HostForm::accumulator : f.fd] |=
                static_cast<u8>(dest);
        }
        store_flags(lane_flags(result, underflows, dest), sticky);
    }

    // The other upper instructions VU1 spends its time on, as the interpreter does them, with
    // fast floats: MAX and MINI, FTOI and ITOF, and CLIP. Returns false for anything else.
    bool compile_other(u32 raw) {
        const u32 dest = bits(raw, 24, 21);
        const u32 ft = bits(raw, 20, 16);
        const u32 fs = bits(raw, 15, 11);
        const u32 fd = bits(raw, 10, 6);
        const u32 low = raw & 3;
        const u32 funct = raw & 0x3F;
        if (funct >= 0x3C) {
            const u32 code = raw & 0x7FF;
            if ((code & ~3u) == 0x13C) {
                integer_to_float(ft, fs, dest, low);
                return true;
            }
            if ((code & ~3u) == 0x17C) {
                float_to_integer(ft, fs, dest, low);
                return true;
            }
            if (code == 0x1FF) {
                clip(ft, fs);
                return true;
            }
            return false;
        }
        if ((funct & ~3u) == 0x10 || (funct & ~3u) == 0x14) {
            maximum(fd, fs, dest, (funct & ~3u) == 0x10,
                    b_.shuffle(b_.vload(vf_offset(ft)), low * 0x55));
            return true;
        }
        if (funct == 0x1D || funct == 0x1F) {
            maximum(fd, fs, dest, funct == 0x1D, b_.splat(b_.load(i_offset, 4)));
            return true;
        }
        if (funct == 0x2B || funct == 0x2F) {
            maximum(fd, fs, dest, funct == 0x2B, b_.vload(vf_offset(ft)));
            return true;
        }
        return false;
    }

private:
    Builder& b_;
    const Constants& constants;

    struct Flags {
        Value zero, sign, underflow, overflow; // Four bits each, X as 8, for the lanes in DEST
    };

    Value k(const VuVector& value) { return b_.vconstant(value); }
    Value v(Op op, Value a, Value b) { return b_.binary(op, a, b); }

    // Keys that order `src` as ps2_float::ordered_less() does: the bits, with a negative one's
    // magnitude inverted, compared as signed.
    Value ordered_key(Value src) {
        return v(Op::VXor, v(Op::VAnd, b_.vsar(src, 31), k(constants.magnitude)), src);
    }

    // MAX or MINI of VF[fs] and `other`, into VF[fd].
    void maximum(u32 fd, u32 fs, u32 dest, bool want_larger, Value other) {
        Value mine = b_.vload(vf_offset(fs));
        const Value smaller = v(Op::VGt32, ordered_key(other), ordered_key(mine)); // VF[fs]'s
        if (!want_larger) {
            std::swap(mine, other);
        }
        b_.write_lanes(fd, dest,
                       v(Op::VOr, v(Op::VAnd, other, smaller), v(Op::VAndNot, mine, smaller)));
    }

    // FTOI: scaled by a power of two, truncated, and limited, a positive overflow to the
    // largest integer.
    void float_to_integer(u32 ft, u32 fs, u32 dest, u32 fraction) {
        Value value = to_host(b_.vload(vf_offset(fs)));
        if (fraction != 0) {
            value = v(Op::VMulF, value, k(constants.scale_up[fraction]));
        }
        b_.write_lanes(ft, dest, b_.unary(Op::VToInt, value));
    }

    // ITOF: converted, rounding toward zero as the PS2 mode does, then scaled down.
    void integer_to_float(u32 ft, u32 fs, u32 dest, u32 fraction) {
        Value value = b_.unary(Op::VFromInt, b_.vload(vf_offset(fs)));
        if (fraction != 0) {
            value = v(Op::VMulF, value, k(constants.scale_down[fraction]));
        }
        b_.write_lanes(ft, dest, value);
    }

    // Keys that order `src` as ps2_float::less() does: every zero the same, and a negative
    // one's magnitude negated.
    Value comparison_key(Value src) {
        const Value magnitude = v(Op::VAnd, src, k(constants.magnitude));
        const Value negated = v(Op::VSub32, k(constants.zero), magnitude);
        const Value negative = b_.vsar(src, 31);
        const Value signed_key =
            v(Op::VOr, v(Op::VAnd, negated, negative), v(Op::VAndNot, magnitude, negative));
        const Value is_zero =
            v(Op::VEq32, v(Op::VAnd, src, k(constants.exponent)), k(constants.zero));
        return v(Op::VAndNot, signed_key, is_zero);
    }

    // CLIP: X, Y and Z against W of VF[ft], made positive, six new flags on the old ones.
    void clip(u32 ft, u32 fs) {
        const Value value = b_.vload(vf_offset(fs));
        const Value limit =
            v(Op::VAnd, b_.splat(b_.load(vf_offset(ft) + 12, 4)), k(constants.magnitude));
        const Value value_key = comparison_key(value);
        const Value limit_key = comparison_key(limit);
        const Value negative_limit = v(Op::VSub32, k(constants.zero), limit_key);
        // Masks of X, Y and Z, as 4, 2 and 1, W dropped.
        const auto xyz = [&](Value lanes) {
            return b_.binary(Op::Shr, b_.unary(Op::VMask, lanes), b_.constant(1));
        };
        const Value above = xyz(v(Op::VGt32, value_key, limit_key));
        const Value below = xyz(v(Op::VGt32, negative_limit, value_key));
        const Value index = b_.binary(Op::Or, above, b_.binary(Op::Shl, below, b_.constant(3)));
        const Value flags =
            b_.load_at(b_.binary(Op::Add, b_.pointer(constants.clip_flags.data()), index), 1);
        const Value old = b_.binary(Op::Shl, b_.load(clipping_offset, 4), b_.constant(6));
        b_.store(clipping_offset,
                 b_.binary(Op::And, b_.binary(Op::Or, old, flags), b_.constant(0xFFFFFF)), 4);
    }

    // PS2 floats in host form: exponent 0 is zero, and 255 the largest host value.
    Value to_host(Value x) {
        const Value exponent = v(Op::VAnd, x, k(constants.exponent));
        const Value zero = v(Op::VEq32, exponent, k(constants.zero));
        const Value huge = v(Op::VEq32, exponent, k(constants.exponent));
        const Value sign = v(Op::VAnd, x, k(constants.sign));
        const Value kept = v(Op::VOr, v(Op::VAndNot, x, zero), v(Op::VAnd, zero, sign));
        const Value largest = v(Op::VAnd, v(Op::VOr, sign, k(constants.largest)), huge);
        return v(Op::VOr, v(Op::VAndNot, kept, huge), largest);
    }

    // An arithmetic instruction's operand in host form, as to_host() leaves it, but for the
    // exponent of 255 alone, as the largest value with its sign. An exponent of 0 needs nothing:
    // the PS2's host mode treats denormal operands as zero, keeping their sign, as to_host() does.
    Value to_host_input(Value x) {
        const Value huge =
            v(Op::VGt32, v(Op::VAnd, x, k(constants.magnitude)), k(constants.largest));
        const Value largest = v(Op::VOr, v(Op::VAnd, x, k(constants.sign)), k(constants.largest));
        return v(Op::VXor, x, v(Op::VAnd, v(Op::VXor, largest, x), huge));
    }

    Value negate(Value x) { return v(Op::VSubF, k(constants.zero), x); }

    // The lanes where a and b are both non-zero.
    Value both_nonzero(Value a, Value b) {
        const Value zero = k(constants.zero);
        return v(Op::VAnd, v(Op::VNeF, a, zero), v(Op::VNeF, b, zero));
    }

    // The lanes where a + b could only be zero by underflowing: both non-zero, and not
    // cancelling exactly.
    Value could_underflow(Value a, Value b) {
        const Value cancelling = v(Op::VEqF, a, negate(b));
        return v(Op::VAndNot, both_nonzero(a, b), cancelling);
    }

    Flags lane_flags(Value value, Value underflows, u32 dest) {
        const Value zero =
            v(Op::VEq32, v(Op::VAnd, value, k(constants.exponent)), k(constants.zero));
        const Value overflow =
            v(Op::VEq32, v(Op::VAnd, value, k(constants.magnitude)), k(constants.largest));
        const auto in_dest = [&](Value lanes) {
            return b_.binary(Op::And, b_.unary(Op::VMask, lanes), b_.constant(dest));
        };
        return {in_dest(zero), in_dest(value), in_dest(v(Op::VAnd, zero, underflows)),
                in_dest(overflow)};
    }

    // Status bits Z, S, U and O for whether any lane has each. (x + 15) >> 4 is 1 for any
    // four-bit x but 0.
    Value any_flags(const Flags& flags) {
        Value any = ir::none;
        u32 bit = 0;
        for (const Value lanes : {flags.zero, flags.sign, flags.underflow, flags.overflow}) {
            const Value one = b_.binary(Op::Shr, b_.binary(Op::Add, lanes, b_.constant(15)),
                                        b_.constant(4));
            const Value placed = bit == 0 ? one : b_.binary(Op::Shl, one, b_.constant(bit));
            any = any == ir::none ? placed : b_.binary(Op::Or, any, placed);
            ++bit;
        }
        return any;
    }

    // MAC from the flags, and the status: its flags now, and the sticky ones with `sticky`'s.
    void store_flags(const Flags& flags, Value sticky) {
        const auto shifted = [&](Value lanes, u32 by) {
            return b_.binary(Op::Shl, lanes, b_.constant(by));
        };
        const Value mac = b_.binary(
            Op::Or, b_.binary(Op::Or, flags.zero, shifted(flags.sign, 4)),
            b_.binary(Op::Or, shifted(flags.underflow, 8), shifted(flags.overflow, 12)));
        b_.store(mac_offset, mac, 4);

        const Value any = any_flags(flags);
        const Value kept = b_.binary(Op::And, b_.load(status_offset, 4), b_.constant(~u64{0xF}));
        const Value status = b_.binary(
            Op::Or, b_.binary(Op::Or, kept, any),
            b_.binary(Op::Shl, b_.binary(Op::Or, any, sticky), b_.constant(6)));
        b_.store(status_offset, status, 4);
    }
};

// The lower instructions that microprograms use most, compiled: integer arithmetic on VI, and
// quadword loads and stores straight to data memory, except where VU0's has VU1's registers. A
// load's result waits in the frame until after the upper instruction, as step() defers it.
// Anything else goes to the interpreter.
class LowerCompiler {
public:
    LowerCompiler(Builder& b, std::span<u8> data, bool vu1_window, VuJit::Frame& frame)
        : b_{b}, data_{data}, vu1_window_{vu1_window}, frame_{frame} {}

    // Before the upper instruction. Returns false to leave it to the interpreter.
    bool compile(u32 raw) {
        deferred_ = false;
        const u32 dest = bits(raw, 24, 21);
        const u32 ft = bits(raw, 20, 16); // Also IT
        const u32 fs = bits(raw, 15, 11); // Also IS
        const u32 id = bits(raw, 10, 6);
        const auto imm11 = static_cast<u32>(sign_extend<11>(raw & 0x7FF));
        const u32 imm15 = (bits(raw, 24, 21) << 11) | (raw & 0x7FF);

        using LowerOp = VuLowerOp;
        switch (decode_vu_lower(raw)) {
        case LowerOp::Lq: return load_quadword(ft, fs, imm11, dest, false);
        case LowerOp::Sq: return store_quadword(fs, ft, imm11, dest, false);
        case LowerOp::Ilw: return load_integer(ft, fs, imm11, dest);
        case LowerOp::Isw: return store_integer(ft, fs, imm11, dest);
        case LowerOp::Iaddiu: integer_immediate(ft, fs, imm15); return true;
        case LowerOp::Isubiu: integer_immediate(ft, fs, 0u - imm15); return true;
        case LowerOp::Iadd: integer(id, fs, ft, Op::Add); return true;
        case LowerOp::Isub: integer(id, fs, ft, Op::Sub); return true;
        case LowerOp::Iaddi:
            integer_immediate(ft, fs, static_cast<u32>(sign_extend<5>(id)));
            return true;
        case LowerOp::Iand: integer(id, fs, ft, Op::And); return true;
        case LowerOp::Ior: integer(id, fs, ft, Op::Or); return true;
        case LowerOp::Ilwr: return load_integer(ft, fs, 0, dest);
        case LowerOp::Iswr: return store_integer(ft, fs, 0, dest);
        case LowerOp::Lqi: return load_quadword(ft, fs, 0, dest, true);
        case LowerOp::Sqi: return store_quadword(fs, ft, 0, dest, true);
        case LowerOp::Move: defer(b_.vload(vf_offset(fs)), ft, dest); return true;
        case LowerOp::Mr32: defer(b_.shuffle(b_.vload(vf_offset(fs)), 0x39), ft, dest); return true;
        case LowerOp::Mtir:
            if (ft != 0) {
                b_.set_vi(ft, b_.load(vf_offset(fs) + static_cast<s32>(bits(raw, 22, 21) * 4), 2));
            }
            return true;
        case LowerOp::Mfir: defer(b_.splat(b_.load(vi_offset(fs), 2, true)), ft, dest); return true;
        case LowerOp::Mfp: defer(b_.splat(b_.load(p_offset, 4)), ft, dest); return true;
        default: return false;
        }
    }

    // After the upper instruction, which wrote `upper_destination`: a load's result lands,
    // unless the upper instruction wrote the same register.
    void finish(u32 upper_destination) {
        if (!deferred_ || deferred_register_ == 0 || deferred_register_ == upper_destination) {
            return;
        }
        b_.write_lanes(deferred_register_, deferred_dest_, b_.vload_at(deferred_at()));
    }

private:
    Value deferred_at() { return b_.pointer(frame_.deferred.data()); }

    // VI[target] = VI[source] op VI[other], as a 16-bit value. VI0 can't change.
    void integer(u32 target, u32 source, u32 other, Op op) {
        if (target != 0) {
            b_.set_vi(target, b_.binary(op, b_.vi(source), b_.vi(other)));
        }
    }

    void integer_immediate(u32 target, u32 source, u32 value) {
        if (target != 0) {
            b_.set_vi(target, b_.binary(Op::Add32, b_.vi(source), b_.constant(value)));
        }
    }

    // The quadword at VI[base] + offset: `direct` with its host address in data memory, wrapped
    // to the memory, or, in VU0's, if it's in VU1's registers' window, a group whose fallback
    // calls `windowed` with `window_args` instead.
    template <typename Direct>
    void access(u32 base, u32 offset, Direct direct, const void* windowed,
                ir::Args window_args) {
        const Value quadword =
            offset == 0 ? b_.vi(base) : b_.binary(Op::Add32, b_.vi(base), b_.constant(offset));
        if (vu1_window_) {
            b_.begin(windowed, window_args);
            const Value into_window = b_.binary(
                Op::Sub32, quadword, b_.constant(static_cast<u32>(vu0_window_start)));
            b_.guard(b_.binary(Op::Ltu, b_.unary(Op::Zext32, into_window),
                               b_.constant(vu0_window_size)));
        }
        const Value at = b_.binary(
            Op::Add, b_.pointer(data_.data()),
            b_.binary(Op::And, b_.binary(Op::Shl, quadword, b_.constant(4)),
                      b_.constant(data_.size() - 1)));
        direct(at);
        if (vu1_window_) {
            b_.end();
        }
    }

    ir::Args window(const void* into_or_dest, u32 base, u32 offset) {
        return {{ArgKind::jit, 0},
                {ArgKind::state, 0},
                {ArgKind::constant, base},
                {ArgKind::constant, offset},
                {ArgKind::constant, reinterpret_cast<u64>(into_or_dest)}};
    }

    void step_after(u32 reg) {
        if (reg != 0) {
            integer_immediate(reg, reg, 1);
        }
    }

    bool load_quadword(u32 ft, u32 base, u32 offset, u32 dest, bool increment) {
        access(
            base, offset,
            [&](Value at) { add_copy(at, deferred_at()); },
            reinterpret_cast<const void*>(&read_window_then_go),
            window(frame_.deferred.data(), base, offset));
        deferred_ = true;
        deferred_register_ = ft;
        deferred_dest_ = dest;
        if (increment) {
            step_after(base);
        }
        return true;
    }

    void add_copy(Value from, Value to) { b_.add({.op = Op::Copy16, .a = from, .b = to}); }

    // `value` lands in VF[reg]'s lanes in DEST after the upper instruction, as a load's does.
    void defer(Value value, u32 reg, u32 dest) {
        b_.vstore_at(deferred_at(), value);
        deferred_ = true;
        deferred_register_ = reg;
        deferred_dest_ = dest;
    }

    // ILW and ILWR, as the interpreter does them: the fields vu_integer_load_fields() takes from
    // the quadword at VI[base] + offset, read once, ORed.
    bool load_integer(u32 it, u32 base, u32 offset, u32 dest) {
        const u32 fields = vu_integer_load_fields(dest);
        if (it == 0 || fields == 0) {
            return true;
        }
        // The quadword goes to the frame first, from data memory or from the window.
        access(
            base, offset, [&](Value at) { add_copy(at, deferred_at()); },
            reinterpret_cast<const void*>(&read_window_then_go),
            window(frame_.deferred.data(), base, offset));
        Value value = ir::none;
        for (u32 lane = 0; lane < 4; ++lane) {
            if (((fields >> (3 - lane)) & 1) == 0) {
                continue;
            }
            const Value field =
                b_.load_at(b_.pointer(reinterpret_cast<const u8*>(frame_.deferred.data()) + lane * 4), 2);
            value = value == ir::none ? field : b_.binary(Op::Or, value, field);
        }
        b_.set_vi(it, value);
        return true;
    }

    // ISW: VI[it], zero-extended, into each lane in DEST.
    bool store_integer(u32 it, u32 base, u32 offset, u32 dest) {
        ir::Args args = window(nullptr, base, offset);
        args = {args[0], args[1], args[2], args[3], {ArgKind::constant, dest},
                {ArgKind::constant, it}};
        access(
            base, offset,
            [&](Value at) {
                const Value value = b_.vi(it);
                for (u32 lane = 0; lane < 4; ++lane) {
                    if (((dest >> (3 - lane)) & 1) != 0) {
                        b_.store_at(b_.binary(Op::Add, at, b_.constant(lane * 4)), value, 4);
                    }
                }
            },
            reinterpret_cast<const void*>(&write_integer_then_go), args);
        return true;
    }

    bool store_quadword(u32 fs, u32 base, u32 offset, u32 dest, bool increment) {
        ir::Args args = window(nullptr, base, offset);
        args = {args[0], args[1], args[2], args[3], {ArgKind::constant, dest},
                {ArgKind::constant, fs}};
        access(
            base, offset,
            [&](Value at) {
                b_.vstore_at(at, b_.blend(b_.vload(vf_offset(fs)), b_.vload_at(at), dest));
            },
            reinterpret_cast<const void*>(&write_vector_then_go), args);
        if (increment) {
            step_after(base);
        }
        return true;
    }

    Builder& b_;
    std::span<u8> data_;
    bool vu1_window_;
    VuJit::Frame& frame_;
    bool deferred_ = false;
    u32 deferred_register_ = 0;
    u32 deferred_dest_ = 0;
};

// Works out where a branch goes, into the frame's next PC, and writes a link if it has one. The
// block started at the frame's start, and the branch is `offset` bytes into it. Targets count
// from that start, as step() counts from PC, which needn't be inside the code memory.
void compile_branch(Builder& b, VuJit::Frame& frame, u32 raw, u32 offset) {
    const u32 is = bits(raw, 15, 11);
    const u32 it = bits(raw, 20, 16);
    const auto relative =
        static_cast<s32>(sign_extend<11>(raw & 0x7FF)) * static_cast<s32>(vu_pair_size);
    const s32 after_delay = static_cast<s32>(offset + 2 * vu_pair_size);
    const s32 target = static_cast<s32>(offset + vu_pair_size) + relative;

    const Value start = b.load_at(b.pointer(&frame.start), 4);
    const auto from_start = [&](s32 delta) {
        return b.unary(Op::Zext32,
                       b.binary(Op::Add32, start, b.constant(static_cast<u64>(static_cast<s64>(delta)))));
    };
    const auto link = [&] {
        if (it != 0) {
            b.set_vi(it, b.binary(Op::Shr, from_start(after_delay), b.constant(3)));
        }
    };

    using LowerOp = VuLowerOp;
    const LowerOp op = decode_vu_lower(raw);
    Value next = ir::none;
    switch (op) {
    case LowerOp::B:
    case LowerOp::Bal:
        next = from_start(target);
        if (op == LowerOp::Bal) {
            link();
        }
        break;
    case LowerOp::Jr:
    case LowerOp::Jalr:
        next = b.binary(Op::Shl, b.vi(is), b.constant(3));
        if (op == LowerOp::Jalr) {
            link();
        }
        break;
    default: {
        // The rest are conditional: taken, or on past the delay slot.
        Value taken = ir::none;
        if (op == LowerOp::Ibeq || op == LowerOp::Ibne) {
            taken = b.binary(op == LowerOp::Ibeq ? Op::Eq : Op::Ne, b.vi(is), b.vi(it));
        } else {
            const Value value = b.load(vi_offset(is), 2, true);
            switch (op) {
            case LowerOp::Ibltz: taken = b.binary(Op::Lt, value, b.constant(0)); break;
            case LowerOp::Ibgtz: taken = b.binary(Op::Lt, b.constant(0), value); break;
            case LowerOp::Iblez: taken = b.binary(Op::Lt, value, b.constant(1)); break;
            default: taken = b.binary(Op::Ge, value, b.constant(0)); break; // IBGEZ
            }
        }
        const Value on = from_start(after_delay);
        const Value there = from_start(target);
        next = b.add({.op = Op::Select, .a = taken, .b = there, .c = on});
        break;
    }
    }
    b.store_at(b.pointer(&frame.next), next, 4);
}

// The lower instructions with latency or a delay, called directly rather than through the
// interpreter's dispatch, and the flag tests inline when the flags of four cycles ago are in the
// history as they usually are, with the interpreter's way for the rest. Returns false for others.
bool compile_timed(Builder& b, std::deque<VuUpperOp>& upper_ops, u32 raw, u32 next_pc) {
    using LowerOp = VuLowerOp;
    const LowerOp op = decode_vu_lower(raw);
    if (op == LowerOp::Waitq || op == LowerOp::Waitp) {
        b.call(reinterpret_cast<const void*>(op == LowerOp::Waitq ? &VuJitCalls::wait_q
                                                                  : &VuJitCalls::wait_p),
               {{ArgKind::jit, 0}});
        return true;
    }
    if (vu_lower_divides(op)) {
        const VuUpperOp& decoded = upper_ops.emplace_back(decode_vu_upper(raw));
        b.call(reinterpret_cast<const void*>(&VuJitCalls::divide),
               {{ArgKind::jit, 0},
                {ArgKind::constant, reinterpret_cast<u64>(&decoded)},
                {ArgKind::constant, vu_division_latency(op)}});
        return true;
    }

    // Which flags each test reads, at what offset into a history entry, and where it writes.
    s32 field = 0;
    switch (op) {
    case LowerOp::Fceq: case LowerOp::Fcand: case LowerOp::Fcor: case LowerOp::Fcget: field = 16; break;
    case LowerOp::Fseq: case LowerOp::Fsand: case LowerOp::Fsor: field = 12; break;
    case LowerOp::Fmeq: case LowerOp::Fmand: case LowerOp::Fmor: field = 8; break;
    default: return false;
    }
    const u32 it = bits(raw, 20, 16);
    const u32 is = bits(raw, 15, 11);
    const u32 imm12 = (bit(raw, 21) ? 0x800u : 0) | (raw & 0x7FF);
    const u32 imm24 = raw & 0xFFFFFF;
    const bool clipping_test = op == LowerOp::Fceq || op == LowerOp::Fcand || op == LowerOp::Fcor;
    const u32 target = clipping_test ? 1 : it;

    // The entry stamped with this cycle less three is the one VuCore::visible_flags() picks;
    // too early, or not there, the interpreter's way finds it.
    b.begin(reinterpret_cast<const void*>(&lower_then_go),
            {{ArgKind::jit, 0},
             {ArgKind::constant, raw},
             {ArgKind::constant, static_cast<u64>(op)},
             {ArgKind::constant, next_pc}});
    const Value stamp = b.binary(Op::Sub, b.cycle(), b.constant(3));
    b.guard(b.binary(Op::Lt, stamp, b.constant(1)));
    const Value entry =
        b.binary(Op::Add, b.add({.op = Op::StateAddr, .imm = static_cast<u64>(history_offset)}),
                 b.binary(Op::Shl, b.binary(Op::And, stamp, b.constant(7)), b.constant(5)));
    b.guard(b.binary(Op::Ne, b.load_at(entry, 8), stamp));
    const Value flags = b.load_at(b.binary(Op::Add, entry, b.constant(static_cast<u64>(field))), 4);
    const auto c = [&](u64 value) { return b.constant(value); };
    const auto masked = [&](u64 mask) { return b.binary(Op::And, flags, c(mask)); };
    Value result = ir::none;
    switch (op) {
    case LowerOp::Fceq: result = b.binary(Op::Eq, masked(0xFFFFFF), c(imm24)); break;
    case LowerOp::Fcand: result = b.binary(Op::Ne, masked(imm24), c(0)); break;
    case LowerOp::Fcor:
        result = b.binary(Op::Eq, b.binary(Op::And, b.binary(Op::Or, flags, c(imm24)), c(0xFFFFFF)),
                          c(0xFFFFFF));
        break;
    case LowerOp::Fcget: result = masked(0xFFF); break;
    case LowerOp::Fseq: result = b.binary(Op::Eq, masked(0xFFF), c(imm12)); break;
    case LowerOp::Fsand: result = masked(0xFFF & imm12); break;
    case LowerOp::Fsor: result = b.binary(Op::Or, masked(0xFFF), c(imm12)); break;
    case LowerOp::Fmeq: result = b.binary(Op::Eq, masked(0xFFFF), b.vi(is)); break;
    case LowerOp::Fmand: result = b.binary(Op::And, flags, b.vi(is)); break;
    default: result = b.binary(Op::Or, masked(0xFFFF), b.vi(is)); break; // FMOR
    }
    if (target != 0) {
        b.set_vi(target, result);
    }
    b.end();
    return true;
}

} // namespace

VuJit::VuJit(std::span<u8> data, const u64* settle_at, bool vu1_window, const u64* code_writes)
    : data_{data}, vu1_window_{vu1_window}, settle_at_{settle_at}, buffer_{code_size},
      code_writes_{code_writes} {
    constants_ = new (buffer_.data()) Constants{initial_constants};
    frame_ = new (buffer_.data() + sizeof(Constants)) Frame{};
    const ir::Routines at = ir::assemble_function_routines(buffer_.all().subspan(data_page));
    enter_ = reinterpret_cast<u64 (*)(VuRegisters*, VuCore*, const u8*)>(buffer_.data() +
                                                                         data_page + at.enter);
    buffer_.start_blocks(data_page + at.size);
    runtime_.exit = buffer_.data() + data_page + at.exit; // Blocks return; nothing else is needed
}

VuJit::~VuJit() = default;

void VuJit::forget() {
    blocks_.clear();
    links_.fill({});
    upper_ops_.clear();
    buffer_.forget();
}

const VuJit::Block* VuJit::block_at(u32 pc, std::span<const u8> code) {
    const Block* found = find_or_compile(pc, code);
    // What a block's end checks before going on into the block here.
    links_[pc / vu_pair_size] = {found != nullptr ? found->code : nullptr,
                                 code_writes_ != nullptr ? *code_writes_ : 0};
    return found;
}

const VuJit::Block* VuJit::find_or_compile(u32 pc, std::span<const u8> code) {
    // Games load the same microprograms again and again, so each start keeps the blocks of
    // the last few programs it held, the latest first.
    std::vector<std::unique_ptr<Block>>& held = blocks_[pc];
    for (auto it = held.begin(); it != held.end(); ++it) {
        const Block& block = **it;
        if (block.pairs * vu_pair_size <= code.size() - pc &&
            std::memcmp(block.words.data(), code.data() + pc, block.words.size()) == 0) {
            std::rotate(held.begin(), it, it + 1);
            return block.pairs != 0 ? &block : nullptr;
        }
    }
    if (!buffer_.fits(largest_block_code)) {
        forget();
    }
    std::unique_ptr<Block> block = compile(pc, code);
    const Block* result = block->pairs != 0 ? block.get() : nullptr;
    std::vector<std::unique_ptr<Block>>& kept = blocks_[pc]; // forget() may have cleared it
    kept.insert(kept.begin(), std::move(block));
    if (kept.size() > programs_kept) {
        kept.pop_back();
    }
    return result;
}

u64 VuJit::run(const Block& block, VuCore* core, VuRegisters* registers, u32 pc, u32 budget,
               u64 cycle_limit) {
    frame_->start = pc;
    frame_->budget = budget;
    frame_->executed = 0;
    frame_->cycle_limit = cycle_limit;
    const u64 next = enter_(registers, core, block.code);
    return (u64{frame_->executed} << 32) | static_cast<u32>(next);
}

std::unique_ptr<VuJit::Block> VuJit::compile(u32 pc, std::span<const u8> code) {
    auto block = std::make_unique<Block>(Block{pc, 0, {}, nullptr});

    // Up to a branch and its delay slot, or anything else the interpreter must run.
    u32 pairs = 0;
    bool branches = false;
    const auto fits = [&](u32 count) { return pc + count * vu_pair_size <= code.size(); };
    while (pairs + 1 < longest_block && fits(pairs + 1)) {
        const u32 at = pc + pairs * vu_pair_size;
        const u32 lower = word_at(code, at);
        const u32 upper = word_at(code, at + 4);
        if (is_branch(lower, upper)) {
            const bool upper_ok = ends_block(vu_lower_nop, upper) == false;
            const u32 delay_lower = word_at(code, at + vu_pair_size);
            const u32 delay_upper = word_at(code, at + vu_pair_size + 4);
            if (upper_ok && fits(pairs + 2) && !is_branch(delay_lower, delay_upper) &&
                !ends_block(delay_lower, delay_upper)) {
                pairs += 2;
                branches = true;
            }
            break;
        }
        if (ends_block(lower, upper)) {
            break;
        }
        ++pairs;
    }
    block->words.assign(code.begin() + pc,
                        code.begin() + pc + std::max<u32>(pairs, 1) * vu_pair_size);
    if (pairs == 0) {
        return block;
    }

    ir::Block ir_block;
    const auto& constants = *static_cast<const Constants*>(constants_);
    Builder b{ir_block, constants};
    LowerCompiler lowers{b, data_, vu1_window_, *frame_};
    // What's in host form is known only from the block's start, where a pass goes round too.
    HostForm host_form;

    // Data hazards, as VuCore::step() waits for them, but checked only where a stall can happen:
    // in the first three pairs, which may read what came before the block, and within three
    // pairs of a write in it. Dynamic stalls only lengthen the distances. Likewise a write's ready
    // cycle is recorded only where something could read it too soon: in the last three pairs,
    // which the next block or pass may read, or when a pair within three reads it.
    std::vector<VuAccess> accesses(pairs);
    for (u32 index = 0; index < pairs; ++index) {
        const u32 at = pc + index * vu_pair_size;
        accesses[index] = vu_access(word_at(code, at), word_at(code, at + 4));
    }
    std::array<std::array<s32, 4>, 32> last_write;
    for (auto& lanes : last_write) {
        lanes.fill(-1);
    }
    std::array<s32, 16> last_load;
    last_load.fill(-1);
    const auto reads_soon = [&](u32 index, u32 reg, u32 lanes) {
        for (u32 later = index + 1; later < pairs && later <= index + 3; ++later) {
            const VuAccess& next = accesses[later];
            for (u32 n = 0; n < next.read_count; ++n) {
                if (next.reads[n].reg == reg && (next.reads[n].lanes & lanes) != 0) {
                    return true;
                }
            }
        }
        return false;
    };
    const auto loads_soon = [&](u32 index, u32 reg) {
        for (u32 later = index + 1; later < pairs && later <= index + 3; ++later) {
            if (((accesses[later].vi_reads >> reg) & 1) != 0) {
                return true;
            }
        }
        return false;
    };

    // A test reads the flags of the last pair stamped four or more cycles before it, which, as
    // each pair takes a cycle at least, is one of the four pairs before it. So a pair's flags go
    // into the history only where a test follows within four pairs, or the block ends within
    // four, after which the next block or the interpreter may test them. The others' entries
    // could never be picked.
    std::vector<bool> flags_read(pairs, false);
    for (u32 index = 0; index < pairs; ++index) {
        const u32 lower = word_at(code, pc + index * vu_pair_size);
        const u32 upper = word_at(code, pc + index * vu_pair_size + 4);
        if (vu_pair_has_lower(lower, upper) && vu_lower_reads_flags(decode_vu_lower(lower))) {
            for (u32 before = index >= 4 ? index - 4 : 0; before < index; ++before) {
                flags_read[before] = true;
            }
        }
    }
    for (u32 index = pairs >= 4 ? pairs - 4 : 0; index < pairs; ++index) {
        flags_read[index] = true;
    }

    for (u32 index = 0; index < pairs; ++index) {
        const u32 at = pc + index * vu_pair_size;
        const u32 lower = word_at(code, at);
        const u32 upper = word_at(code, at + 4);
        const bool load_i = (upper & vu_upper_load_i) != 0;
        const bool branch = branches && index == pairs - 2;
        bool has_lower = !load_i && lower != vu_lower_nop && !branch;
        const VuAccess& access = accesses[index];
        const auto could_stall = [&](s32 writer) {
            return writer < 0 ? index < 3 : static_cast<s32>(index) - writer < 4;
        };
        std::vector<s32> waits; // Offsets of ready cycles to wait for
        for (u32 n = 0; n < access.read_count; ++n) {
            const VuAccess::Fields& fields = access.reads[n];
            for (u32 lane = 0; lane < 4; ++lane) {
                if (((fields.lanes >> (3 - lane)) & 1) != 0 &&
                    could_stall(last_write[fields.reg][lane])) {
                    waits.push_back(vf_ready_offset(fields.reg, lane));
                }
            }
        }
        for (u32 reg = 1; reg < 16; ++reg) {
            if (((access.vi_reads >> reg) & 1) != 0 && could_stall(last_load[reg])) {
                waits.push_back(vi_ready_offset(reg));
            }
        }
        if (!waits.empty()) {
            Value now = b.cycle();
            for (const s32 offset : waits) {
                const Value ready = b.load(offset, 8);
                now = b.add({.op = Op::Select,
                             .a = b.binary(Op::Ltu, now, ready),
                             .b = ready,
                             .c = now});
            }
            b.set_cycle(now);
        }
        for (u32 n = 0; n < access.write_count; ++n) {
            const VuAccess::Fields& fields = access.writes[n];
            for (u32 lane = 0; lane < 4; ++lane) {
                if (((fields.lanes >> (3 - lane)) & 1) != 0) {
                    last_write[fields.reg][lane] = static_cast<s32>(index);
                }
            }
        }
        for (u32 reg = 1; reg < 16; ++reg) {
            if (((access.vi_loads >> reg) & 1) != 0) {
                last_load[reg] = static_cast<s32>(index);
            }
        }
        std::vector<s32> results; // Offsets of ready cycles to record
        const bool near_end = index + 3 >= pairs;
        for (u32 n = 0; n < access.write_count; ++n) {
            const VuAccess::Fields& fields = access.writes[n];
            if (near_end || reads_soon(index, fields.reg, fields.lanes)) {
                for (u32 lane = 0; lane < 4; ++lane) {
                    if (((fields.lanes >> (3 - lane)) & 1) != 0) {
                        results.push_back(vf_ready_offset(fields.reg, lane));
                    }
                }
            }
        }
        for (u32 reg = 1; reg < 16; ++reg) {
            if (((access.vi_loads >> reg) & 1) != 0 && (near_end || loads_soon(index, reg))) {
                results.push_back(vi_ready_offset(reg));
            }
        }

        // Q or P whose time has come lands first, as VuCore::step() settles it.
        b.begin(reinterpret_cast<const void*>(&settle_then_go), {{ArgKind::jit, 0}});
        // Due when the cycle is at or past it: cycle + 1 > settle_at, which is never for the
        // largest, meaning nothing is pending.
        const Value settle_at = b.load_at(b.pointer(settle_at_), 8);
        b.guard(b.binary(Op::Gtu, b.binary(Op::Add, b.cycle(), b.constant(1)), settle_at));
        b.end();
        if (branch) {
            compile_branch(b, *frame_, lower, index * vu_pair_size);
        }
        const bool timed = has_lower && compile_timed(b, upper_ops_, lower, at + vu_pair_size);
        const bool native_lower = has_lower && !timed && lowers.compile(lower);
        has_lower = has_lower && !native_lower && !timed;

        if (has_lower) {
            host_form.forget(); // The interpreter's lower instruction may write anything
            b.call(reinterpret_cast<const void*>(&VuJitCalls::lower),
                   {{ArgKind::jit, 0},
                    {ArgKind::constant, lower},
                    {ArgKind::constant, static_cast<u64>(decode_vu_lower(lower))},
                    {ArgKind::constant, at + vu_pair_size}});
        }
        const std::optional<VuArithmetic> arithmetic =
            exact_vu_floats() ? std::nullopt : vu_arithmetic_of(upper);
        // The pair's other writes, its lower instruction's landing after the upper one, aren't in
        // host form, unless the upper instruction writes the same register, which then wins.
        const u32 upper_target =
            arithmetic && (arithmetic->to_accumulator || arithmetic->fields.fd != 0)
                ? (arithmetic->to_accumulator ? HostForm::accumulator : arithmetic->fields.fd)
                : HostForm::accumulator + 1;
        if (arithmetic) {
            ArithmeticCompiler{b, constants}.compile(*arithmetic, host_form);
        } else if (!exact_vu_floats() && ArithmeticCompiler{b, constants}.compile_other(upper)) {
        } else if ((upper & 0x7FF) != vu_upper_nop) {
            host_form.forget(); // The interpreter may write anything, ACC too
            const VuUpperOp& op = upper_ops_.emplace_back(decode_vu_upper(upper));
            b.call(reinterpret_cast<const void*>(&VuJitCalls::upper),
                   {{ArgKind::jit, 0}, {ArgKind::constant, reinterpret_cast<u64>(&op)}});
        }
        if (has_lower) {
            b.call(reinterpret_cast<const void*>(&VuJitCalls::finish),
                   {{ArgKind::jit, 0},
                    {ArgKind::constant, VuJitCalls::upper_destination(upper)}});
        }
        if (native_lower) {
            lowers.finish(VuJitCalls::upper_destination(upper));
        }
        for (u32 n = 0; n < access.write_count; ++n) {
            if (access.writes[n].reg != upper_target) {
                host_form.lanes[access.writes[n].reg] &= static_cast<u8>(~access.writes[n].lanes);
            }
        }
        host_form.lanes[0] = 0xF;
        if (load_i) {
            b.store(i_offset, b.constant(lower), 4);
        }
        if (!results.empty()) {
            const Value ready = b.binary(Op::Add, b.cycle(), b.constant(vu_result_latency));
            for (const s32 offset : results) {
                b.store(offset, ready, 8);
            }
        }
        // Flags are read four cycles late, so each pair's that may be read go into the history,
        // as VuCore::record_flags() does it, stamped with the cycle the pair ends on.
        const Value ended = b.binary(Op::Add, b.cycle(), b.constant(1));
        b.set_cycle(ended);
        if (!flags_read[index]) {
            continue;
        }
        const Value entry =
            b.binary(Op::Add, b.add({.op = Op::StateAddr, .imm = static_cast<u64>(history_offset)}),
                     b.binary(Op::Shl, b.binary(Op::And, ended, b.constant(7)), b.constant(5)));
        b.store_at(entry, ended, 8);
        for (const auto& [from, to] :
             {std::pair{mac_offset, 8}, {status_offset, 12}, {clipping_offset, 16}}) {
            b.store_at(b.binary(Op::Add, entry, b.constant(static_cast<u64>(to))),
                       b.load(from, 4), 4);
        }
    }

    // The pairs run, and where to go next: past the block, or where its branch went. A branch
    // back to the start goes round again while another pass fits the budget.
    const Value executed_at = b.pointer(&frame_->executed);
    const Value executed = b.binary(Op::Add, b.load_at(executed_at, 4), b.constant(pairs));
    b.store_at(executed_at, executed, 4);
    Value next = ir::none;
    if (branches) {
        next = b.load_at(b.pointer(&frame_->next), 4);
        const Value again = b.binary(
            Op::And, b.binary(Op::Eq, next, b.load_at(b.pointer(&frame_->start), 4)),
            b.binary(Op::Xor,
                     b.binary(Op::Ltu, b.load_at(b.pointer(&frame_->budget), 4),
                              b.binary(Op::Add, executed, b.constant(pairs))),
                     b.constant(1)));
        b.add({.op = Op::Repeat, .a = again});
        next = b.load_at(b.pointer(&frame_->next), 4);
    } else {
        next = b.unary(Op::Zext32, b.binary(Op::Add32, b.load_at(b.pointer(&frame_->start), 4),
                                            b.constant(pairs * vu_pair_size)));
    }
    if (code_writes_ != nullptr) {
        // On into the next block, as run_cycles() would go on: while the burst has cycles left,
        // into the block block_at() last found there if the code hasn't been written since,
        // starting there, with the cycles left as its budget, the pairs so far beside them.
        const Value limit = b.load_at(b.pointer(&frame_->cycle_limit), 8);
        const Value cycle = b.cycle();
        const Value link =
            b.binary(Op::Add, b.pointer(links_.data()),
                     b.binary(Op::Shl, b.binary(Op::And, next, b.constant(code.size() - 1)),
                              b.constant(1))); // 16 bytes a Link, 8 a pair
        static_assert(sizeof(Link) == 2 * vu_pair_size);
        const Value target = b.load_at(link, 8);
        const Value current = b.binary(Op::Eq, b.load_at(b.binary(Op::Add, link, b.constant(8)), 8),
                                       b.load_at(b.pointer(code_writes_), 8));
        const Value go =
            b.binary(Op::And, b.binary(Op::And, current, b.binary(Op::Ne, target, b.constant(0))),
                     b.binary(Op::Ltu, cycle, limit));
        b.store_at(b.pointer(&frame_->start), next, 4);
        b.store_at(b.pointer(&frame_->budget),
                   b.binary(Op::Add, executed, b.binary(Op::Sub, limit, cycle)), 4);
        b.add({.op = Op::JumpIf, .a = go, .b = target});
    }
    b.add({.op = Op::Return, .a = next});

    const auto placed =
        backend_.compile(ir_block, runtime_, buffer_.room(largest_block_code));
    if (!placed) {
        block->pairs = 0; // Too big, so the interpreter runs it
        return block;
    }
    block->pairs = pairs;
    block->code = buffer_.place(placed->size);
    note_compiled_code(block->code, placed->size, data_.size() > 4096 ? "vu1" : "vu0", pc);
    return block;
}
