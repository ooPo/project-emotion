#pragma once

#include "common/bits.h"
#include "common/types.h"
#include "jit/ir.h"
#include "vu/vector_unit.h"
#include "vu/vu_arithmetic.h"

#include <array>
#include <cstddef>
#include <optional>
#include <type_traits>
#include <utility>
#include <vector>

// What compiles a vector unit's work into the JIT's IR, shared by VU blocks (vu_jit.cpp) and the
// EE's blocks, which run VU0's macro instructions: the registers' places, the constants the
// arithmetic reads, and the arithmetic itself, as vu_arithmetic.cpp's fast floats do it.
namespace vu_ir {

using ir::Op;
using ir::Value;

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
// The one copy for code that doesn't keep its own, as the EE's blocks don't.
inline constexpr Constants shared_constants = initial_constants;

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

// A block's IR, with what its parts share: in a VU block, the state is the unit's registers and
// the JIT the core, and the cycle stays in the registers, where every call finds it. Given
// `registers`, as the EE's blocks give VU0's, the registers are at that host address instead, and
// each operation is stamped with `counted`, the cycles the EE's block has counted by then.
class Builder {
public:
    Builder(ir::Block& block, const Constants& pool, VuRegisters* registers = nullptr,
            u32 counted = 0)
        : block_{block}, constants{pool}, registers_{reinterpret_cast<u8*>(registers)},
          counted_{counted} {}

    Value add(ir::Operation o) {
        o.counted = counted_;
        return block_.add(o);
    }
    Value constant(u64 value) { return add({.op = Op::Const, .imm = value}); }
    Value pointer(const void* at) { return constant(reinterpret_cast<u64>(at)); }
    Value load(s32 offset, u8 size, bool sign = false) {
        if (registers_ != nullptr) {
            return load_at(pointer(registers_ + offset), size, sign);
        }
        return add({.op = Op::Load, .size = size, .sign = sign, .imm = static_cast<u64>(offset)});
    }
    void store(s32 offset, Value value, u8 size) {
        if (registers_ != nullptr) {
            store_at(pointer(registers_ + offset), value, size);
            return;
        }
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

    Value vload(s32 offset) {
        if (registers_ != nullptr) {
            return vload_at(pointer(registers_ + offset));
        }
        return add({.op = Op::VLoad, .imm = static_cast<u64>(offset)});
    }
    void vstore(s32 offset, Value value) {
        if (registers_ != nullptr) {
            vstore_at(pointer(registers_ + offset), value);
            return;
        }
        add({.op = Op::VStore, .a = value, .imm = static_cast<u64>(offset)});
    }
    Value vload_at(Value at) { return add({.op = Op::VLoadHost, .a = at}); }
    void vstore_at(Value at, Value value) { add({.op = Op::VStoreHost, .a = at, .b = value}); }
    // A constant vector, loaded once until a label, a group or a call, where values can't reach.
    Value vconstant(const VuVector& value) {
        for (const auto& [at, held] : constants_held_) {
            if (at == value.data()) {
                return held;
            }
        }
        const Value loaded = vload_at(pointer(value.data()));
        constants_held_.emplace_back(value.data(), loaded);
        return loaded;
    }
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

    // A place Branch goes to, which nothing made before it outlives, the cycle read included.
    void label(u64 name) {
        write_status();
        add({.op = Op::Label, .imm = name});
        cycle_ = ir::none;
        constants_held_.clear();
    }

    // Anything called may read the status, so it's written first.
    void call(const void* function, ir::Args args) {
        write_status();
        add({.op = Op::Call, .size = 0, .call = function, .call_args = args});
        cycle_ = ir::none;
        constants_held_.clear();
    }
    // A group whose fallback calls `function` with `args` and goes on. What's read inside it
    // isn't there after it on the fallback's way, which may also move the cycle. Unless
    // `status_unseen`, the fallback may read the status, so it's written first.
    void begin(const void* function, ir::Args args, bool status_unseen = false) {
        if (!status_unseen) {
            write_status();
        }
        add({.op = Op::Begin, .call = function, .call_args = args});
        constants_held_.clear();
    }

    // With the status deferred, an arithmetic instruction's flags write MAC, and the status
    // only where something can see it (write_status()): its flags are the latest MAC's, and
    // its sticky ones every MAC's since, ORed, as they'd have been instruction by instruction.
    // A VU program's blocks defer it; the EE's, which may read it after any instruction, don't.
    void defer_status() { status_deferred_ = true; }
    // The realtime machine's lazy flags (use_lazy_vu_flags()): whether the arithmetic compiled
    // next makes its flags at all, which the VU's JIT says pair by pair.
    void want_flags(bool wanted) { flags_wanted_ = wanted; }
    bool flags_wanted() const { return flags_wanted_; }

    // MAC, and the status: its flags now, and the sticky ones with these and a multiply-add's
    // product's.
    void note_flags(Value mac, Value product_mac) {
        if (mac == ir::none) {
            return; // Not wanted
        }
        store(mac_offset, mac, 4);
        const Value seen = product_mac == ir::none ? mac : binary(Op::Or, mac, product_mac);
        sticky_ = sticky_ == ir::none ? seen : binary(Op::Or, sticky_, seen);
        latest_mac_ = mac;
        if (!status_deferred_) {
            write_status();
        }
    }
    void write_status() {
        if (sticky_ == ir::none) {
            return;
        }
        const Value any = any_flags(latest_mac_);
        const Value sticky = any_flags(sticky_);
        sticky_ = ir::none;
        latest_mac_ = ir::none;
        const Value kept = binary(Op::And, load(status_offset, 4), constant(~u64{0xF}));
        const Value status =
            binary(Op::Or, binary(Op::Or, kept, any), binary(Op::Shl, sticky, constant(6)));
        store(status_offset, status, 4);
    }
    // Status bits Z, S, U and O for whether each of MAC's nibbles has any bit: each nibble's
    // bits ORed into its lowest, which a multiply then gathers into bits 12 to 15.
    Value any_flags(Value mac) {
        const auto op = [&](Op o, Value a, u64 b) { return binary(o, a, constant(b)); };
        Value folded = binary(Op::Or, mac, op(Op::Shr, mac, 1));
        folded = binary(Op::Or, folded, op(Op::Shr, folded, 2));
        return op(Op::And, op(Op::Shr, op(Op::Mul, op(Op::And, folded, 0x1111), 0x1248), 12), 0xF);
    }
    void guard(Value condition) { add({.op = Op::Guard, .a = condition}); }
    void end() {
        add({.op = Op::End});
        cycle_ = ir::none;
        constants_held_.clear();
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
    u8* registers_;
    u32 counted_;
    Value cycle_ = ir::none;
    std::vector<std::pair<const void*, Value>> constants_held_; // vconstant()'s, while they last
    bool status_deferred_ = false;
    Value sticky_ = ir::none;     // The MACs ORed since the status was last written
    Value latest_mac_ = ir::none; // The latest of them
    bool flags_wanted_ = true;
};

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

        Value product_mac = ir::none; // A multiply-add's product's, for the sticky flags alone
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
            product_mac = mac_of(product, product_underflows, dest);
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
        b_.note_flags(mac_of(result, underflows, dest), product_mac);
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
            if (code == 0x2FE && fast_outer_products()) {
                outer_product(ft, fs, 0, true);
                return true;
            }
            return false;
        }
        if (funct == 0x2E && fast_outer_products()) {
            outer_product(ft, fs, fd, false);
            return true;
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

    Value k(const VuVector& value) { return b_.vconstant(value); }
    Value v(Op op, Value a, Value b) { return b_.binary(op, a, b); }

    // Keys that order `src` as ps2_float::ordered_less() does: the bits, with a negative one's
    // magnitude inverted, compared as signed.
    Value ordered_key(Value src) {
        return v(Op::VXor, v(Op::VAnd, b_.vsar(src, 31), k(constants.magnitude)), src);
    }

    // OPMULA and OPMSUB with the host's floats, as vu_arithmetic.cpp's outer_product_fast does
    // them, for the realtime machine's licence (use_fast_outer_products()).
    void outer_product(u32 ft, u32 fs, u32 fd, bool to_accumulator) {
        constexpr u32 xyz = 0xE;
        const Value a = b_.shuffle(to_host_input(b_.vload(vf_offset(fs))), 0xC9); // y, z, x
        const Value b = b_.shuffle(to_host_input(b_.vload(vf_offset(ft))), 0xD2); // z, x, y
        const Value product_underflows = both_nonzero(a, b);
        const Value product = b_.binary(Op::VMulF, a, b);
        if (to_accumulator) {
            b_.vstore(acc_offset, b_.blend(product, b_.vload(acc_offset), xyz));
            b_.note_flags(mac_of(product, product_underflows, xyz), ir::none);
            return;
        }
        const Value product_mac = mac_of(product, product_underflows, xyz);
        const Value accumulator = to_host_input(b_.vload(acc_offset));
        const Value term = negate(product);
        const Value underflows = could_underflow(accumulator, term);
        const Value result = b_.binary(Op::VAddF, accumulator, term);
        if (fd != 0) {
            b_.vstore(vf_offset(fd), b_.blend(result, b_.vload(vf_offset(fd)), xyz));
        }
        b_.note_flags(mac_of(result, underflows, xyz), product_mac);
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
        // A lane over the largest has the excess taken off its magnitude, which leaves its sign.
        const Value largest = k(constants.largest);
        const Value magnitude = v(Op::VAnd, x, k(constants.magnitude));
        const Value huge = v(Op::VGt32, magnitude, largest);
        return v(Op::VSub32, x, v(Op::VAnd, v(Op::VSub32, magnitude, largest), huge));
    }

    Value negate(Value x) { return v(Op::VSubF, k(constants.zero), x); }

    // The lanes where a and b are both non-zero.
    Value both_nonzero(Value a, Value b) {
        if (!b_.flags_wanted()) {
            return ir::none;
        }
        const Value zero = k(constants.zero);
        return v(Op::VAnd, v(Op::VNeF, a, zero), v(Op::VNeF, b, zero));
    }

    // The lanes where a + b could only be zero by underflowing: both non-zero, and not
    // cancelling exactly.
    Value could_underflow(Value a, Value b) {
        if (!b_.flags_wanted()) {
            return ir::none;
        }
        const Value cancelling = v(Op::VEqF, a, negate(b));
        return v(Op::VAndNot, both_nonzero(a, b), cancelling);
    }

    // MAC's bits for `value`: zero, sign, underflow and overflow, a nibble each, X as 8, for the
    // lanes in DEST alone. Each flag's lanes have their signs set; narrowed, they keep them.
    Value mac_of(Value value, Value underflows, u32 dest) {
        if (!b_.flags_wanted()) {
            return ir::none;
        }
        const Value zero =
            v(Op::VEq32, v(Op::VAnd, value, k(constants.exponent)), k(constants.zero));
        const Value overflow =
            v(Op::VEq32, v(Op::VAnd, value, k(constants.magnitude)), k(constants.largest));
        const Value mac = v(Op::VMaskNibbles, v(Op::VNarrow, zero, value),
                            v(Op::VNarrow, v(Op::VAnd, zero, underflows), overflow));
        return dest == 0xF ? mac : b_.binary(Op::And, mac, b_.constant(dest * 0x1111u));
    }
};

} // namespace vu_ir
