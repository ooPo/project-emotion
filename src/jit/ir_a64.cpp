#include "jit/ir_a64.h"

#include "jit/ir_liveness.h"

#include <asmjit/a64.h>

#include <algorithm>
#include <stdexcept>

namespace ir {

namespace {

using namespace asmjit;
using a64::Gp;
using Vec = a64::Vec;

const Gp state = a64::x(ir::a64_reg::state);
const Gp jit = a64::x(ir::a64_reg::jit);
const Gp target = a64::x(ir::a64_reg::target);
const Gp next = a64::x(ir::a64_reg::scratch);
const Gp reported = a64::w(ir::a64_reg::reported);
const Gp pages = a64::x(ir::a64_reg::pages);
const Gp link_reg = a64::x(ir::a64_reg::link);
const Gp counted_reg = a64::w(ir::a64_reg::counted);
const Gp scratch = a64::x16; // Also every call's and long jump's target
const Gp scratch2 = a64::x17;

// Notes any instruction AsmJit can't encode, which it would otherwise skip.
struct Failed : ErrorHandler {
    bool failed = false;
    void handleError(Error, const char*, BaseEmitter*) override { failed = true; }
};

// Where a value is: in a register, in a spill slot, a constant not yet in either, or nowhere. A
// vector's register and slot are of its own kinds.
struct Home {
    enum class Kind : u8 { none, reg, slot, constant, vreg, vslot } kind = Kind::none;
    u32 index = 0;
};

// Immediates ADD, SUB and CMP take: 12 bits, perhaps shifted by 12.
bool arithmetic_immediate(u64 value) {
    return value < 4096 || ((value & 0xFFF) == 0 && value < (u64{1} << 24));
}

class Compiler {
public:
    Compiler(const Block& block, const A64Runtime& runtime, CodeHolder& code, const u8* at)
        : block_{block}, ops_{block.operations}, rt_{runtime}, code_{code} {
        code_.reset(ResetPolicy::kSoft);
        code_.init(Environment{Arch::kAArch64}, reinterpret_cast<std::uint64_t>(at));
        code_.setErrorHandler(&failed_);
        code_.attach(&a_);
        stop_ = a_.newLabel();
    }

    std::optional<A64Backend::Placed> compile(std::span<u8> into) {
        Liveness l = ir::analyse(block_);
        last_use_ = std::move(l.last_use);
        spilled_ = std::move(l.spilled);
        fused_ = std::move(l.fused);
        fused_into_ = std::move(l.fused_into);
        homes_.assign(ops_.size(), {});

        a_.mov(reported, a64::wzr); // Nothing reported yet
        const std::size_t linked_entry = a_.offset();
        top_ = a_.newLabel();
        a_.bind(top_);
        for (u32 i = 0; i < ops_.size(); ++i) {
            current_ = i;
            if (!emit(i)) {
                return std::nullopt;
            }
            release(i);
        }
        if (stop_used_) {
            a_.bind(stop_);
            a_.mov(a64::x0, a64::xzr);
            jump_to(rt_.exit);
        }
        if (failed_.failed || code_.flatten() != kErrorOk ||
            code_.resolveUnresolvedLinks() != kErrorOk ||
            code_.relocateToBase(code_.baseAddress()) != kErrorOk) {
            return std::nullopt;
        }
        const std::size_t size = code_.codeSize();
        if (size > into.size()) {
            return std::nullopt;
        }
        code_.copyFlattenedData(into.data(), size);
        return A64Backend::Placed{size, linked_entry};
    }

private:
    // The registers values live in, all caller-saved. X9 and X10 carry an exit's link and cycles,
    // and X16 and X17 are scratch.
    static constexpr std::array<u32, 14> pool{0, 1, 2, 3, 4, 5, 6, 7, 8, 11, 12, 13, 14, 15};
    static Gp reg(u32 index) { return a64::x(pool[index]); }
    // Vectors' registers, which calls don't keep; V30 and V31 are for working.
    static constexpr u32 vpool_size = 14;
    static Vec vreg(u32 index) { return a64::v(16 + index); }
    static Vec v4(const Vec& v) { return v.s4(); }
    static Vec v16(const Vec& v) { return v.b16(); }
    const Vec work0 = a64::v(30);
    const Vec work1 = a64::v(31);

    void release(u32 i) {
        const Operation& o = ops_[i];
        const auto free = [&](Value v) {
            if (homes_[v].kind == Home::Kind::reg) {
                busy_[homes_[v].index] = false;
            } else if (homes_[v].kind == Home::Kind::slot) {
                slot_busy_[homes_[v].index] = false;
            } else if (homes_[v].kind == Home::Kind::vreg) {
                vbusy_[homes_[v].index] = false;
            } else if (homes_[v].kind == Home::Kind::vslot) {
                vslot_busy_[homes_[v].index] = false;
            } else {
                return;
            }
            homes_[v].kind = Home::Kind::none;
        };
        for (const Value v : {o.a, o.b, o.c}) {
            if (v != none && last_use_[v] <= i) {
                free(v);
            }
        }
        if (fused_into_[i] != none) {
            const Operation& test = ops_[fused_into_[i]];
            for (const Value v : {test.a, test.b}) {
                if (last_use_[v] <= i) {
                    free(v);
                }
            }
        }
        if (o.op == Op::End) {
            const Operation& begin = ops_[ended_begin_];
            if (begin.a != none && last_use_[begin.a] <= i) {
                free(begin.a);
            }
        }
        if (last_use_[i] <= i) {
            free(i);
        }
        for (const u32 temp : temps_) {
            busy_[temp] = false;
        }
        temps_.clear();
        for (const u32 temp : vtemps_) {
            vbusy_[temp] = false;
        }
        vtemps_.clear();
    }

    std::optional<u32> free_vregister() {
        for (u32 r = 0; r < vpool_size; ++r) {
            if (!vbusy_[r]) {
                vbusy_[r] = true;
                return r;
            }
        }
        for (u32 v = 0; v < current_; ++v) {
            if (homes_[v].kind != Home::Kind::vreg || used_now(v)) {
                continue;
            }
            const auto slot = free_vslot();
            if (!slot) {
                return std::nullopt;
            }
            const u32 r = homes_[v].index;
            a_.str(vreg(r).q(), vslot_mem(*slot));
            homes_[v] = {Home::Kind::vslot, *slot};
            return r;
        }
        return std::nullopt;
    }
    std::optional<u32> free_vslot() {
        for (u32 s = 0; s < vector_slots; ++s) {
            if (!vslot_busy_[s]) {
                vslot_busy_[s] = true;
                return s;
            }
        }
        return std::nullopt;
    }
    static a64::Mem vslot_mem(u32 slot) {
        return a64::ptr(a64::sp, static_cast<s32>(spill_slots * 8 + slot * 16));
    }
    std::optional<Vec> vtemp() {
        const auto r = free_vregister();
        if (!r) {
            return std::nullopt;
        }
        vtemps_.push_back(*r);
        return vreg(*r);
    }
    std::optional<Vec> in_vreg(Value v) {
        if (homes_[v].kind == Home::Kind::vreg) {
            return vreg(homes_[v].index);
        }
        const auto t = vtemp();
        if (!t) {
            return std::nullopt;
        }
        a_.ldr(t->q(), vslot_mem(homes_[v].index));
        return t;
    }
    // A register for vector result `i`: `reuse`'s, as for result(), or a fresh one.
    std::optional<Vec> vresult(u32 i, Value reuse = none) {
        if (reuse != none) {
            const Operation& o = ops_[i];
            const int uses = (o.a == reuse) + (o.b == reuse) + (o.c == reuse);
            if (homes_[reuse].kind == Home::Kind::vreg && last_use_[reuse] == i && uses == 1) {
                const u32 r = homes_[reuse].index;
                homes_[reuse].kind = Home::Kind::none;
                homes_[i] = {Home::Kind::vreg, r};
                return vreg(r);
            }
        }
        const auto r = free_vregister();
        if (!r) {
            return std::nullopt;
        }
        homes_[i] = {Home::Kind::vreg, *r};
        return vreg(*r);
    }

    std::optional<u32> free_register() {
        for (u32 r = 0; r < pool.size(); ++r) {
            if (!busy_[r]) {
                busy_[r] = true;
                return r;
            }
        }
        // None is free: a value the current operation doesn't use goes to a slot, and its
        // register is this.
        for (u32 v = 0; v < current_; ++v) {
            if (homes_[v].kind != Home::Kind::reg || used_now(v)) {
                continue;
            }
            const auto slot = free_slot();
            if (!slot) {
                return std::nullopt;
            }
            const u32 r = homes_[v].index;
            a_.str(reg(r), slot_mem(*slot));
            homes_[v] = {Home::Kind::slot, *slot};
            return r;
        }
        return std::nullopt;
    }

    // Whether the current operation reads `v`, itself or through the compare fused into it, or,
    // at a group's end, as the PC its fallback stores.
    bool used_now(Value v) const {
        const Operation& o = ops_[current_];
        if (o.a == v || o.b == v || o.c == v) {
            return true;
        }
        if (fused_into_[current_] != none) {
            const Operation& test = ops_[fused_into_[current_]];
            if (test.a == v || test.b == v) {
                return true;
            }
        }
        return o.op == Op::End && ops_[ended_begin_].a == v; // Set before the fallback's call
    }
    std::optional<u32> free_slot() {
        for (u32 s = 0; s < spill_slots; ++s) {
            if (!slot_busy_[s]) {
                slot_busy_[s] = true;
                return s;
            }
        }
        return std::nullopt;
    }
    static a64::Mem slot_mem(u32 slot) { return a64::ptr(a64::sp, static_cast<s32>(slot * 8)); }

    std::optional<Gp> temp() {
        const auto r = free_register();
        if (!r) {
            return std::nullopt;
        }
        temps_.push_back(*r);
        return reg(*r);
    }

    bool is_constant(Value v) const { return ops_[v].op == Op::Const; }
    u64 constant_of(Value v) const { return ops_[v].imm; }

    void move_constant(const Gp& dst, u64 value) {
        if (value == 0) {
            if (dst.isGpX()) {
                a_.mov(dst, a64::xzr);
            } else {
                a_.mov(dst, a64::wzr);
            }
            return;
        }
        bool first = true;
        for (u32 shift = 0; shift < (dst.isGpX() ? 64u : 32u); shift += 16) {
            const u64 chunk = (value >> shift) & 0xFFFF;
            if (chunk == 0) {
                continue;
            }
            if (first) {
                a_.movz(dst, Imm(chunk), Imm(shift));
            } else {
                a_.movk(dst, Imm(chunk), Imm(shift));
            }
            first = false;
        }
    }

    void jump_to(const void* address) {
        move_constant(scratch, reinterpret_cast<u64>(address));
        a_.br(scratch);
    }
    void call_address(const void* address) {
        move_constant(scratch, reinterpret_cast<u64>(address));
        a_.blr(scratch);
    }

    // The state at `offset`, as an operand of a load or store of `size` bytes: directly, or
    // through X17 where the offset is too far or misaligned to encode.
    a64::Mem state_mem(s32 offset, u32 size) {
        if (offset >= 0 && offset % static_cast<s32>(size) == 0 &&
            offset / static_cast<s32>(size) < 4096) {
            return a64::ptr(state, offset);
        }
        move_constant(scratch2, static_cast<u64>(static_cast<s64>(offset)));
        return a64::ptr(state, scratch2);
    }

    std::optional<Gp> in_reg(Value v) {
        if (homes_[v].kind == Home::Kind::reg) {
            return reg(homes_[v].index);
        }
        const auto t = temp();
        if (!t) {
            return std::nullopt;
        }
        if (is_constant(v)) {
            move_constant(*t, constant_of(v));
        } else {
            a_.ldr(*t, slot_mem(homes_[v].index));
        }
        return t;
    }

    // A register for result `i`: `reuse`'s own if this is its last use and only use here, as
    // three-operand instructions read their operands before writing, or a fresh one.
    std::optional<Gp> result(u32 i, Value reuse = none) {
        if (reuse != none) {
            const Operation& o = ops_[i];
            int uses = (o.a == reuse) + (o.b == reuse) + (o.c == reuse);
            if (fused_into_[i] != none) {
                const Operation& test = ops_[fused_into_[i]];
                uses += (test.a == reuse) + (test.b == reuse);
            }
            if (homes_[reuse].kind == Home::Kind::reg && last_use_[reuse] == i && uses == 1) {
                const u32 r = homes_[reuse].index;
                homes_[reuse].kind = Home::Kind::none;
                homes_[i] = {Home::Kind::reg, r};
                return reg(r);
            }
        }
        const auto r = free_register();
        if (!r) {
            return std::nullopt;
        }
        homes_[i] = {Home::Kind::reg, *r};
        return reg(*r);
    }

    bool settle(u32 i) {
        if (spilled_[i] && homes_[i].kind == Home::Kind::vreg) {
            const auto slot = free_vslot();
            if (!slot) {
                return false;
            }
            a_.str(vreg(homes_[i].index).q(), vslot_mem(*slot));
            vbusy_[homes_[i].index] = false;
            homes_[i] = {Home::Kind::vslot, *slot};
            return true;
        }
        if (!spilled_[i] || homes_[i].kind != Home::Kind::reg) {
            return true;
        }
        const auto slot = free_slot();
        if (!slot) {
            return false;
        }
        a_.str(reg(homes_[i].index), slot_mem(*slot));
        busy_[homes_[i].index] = false;
        homes_[i] = {Home::Kind::slot, *slot};
        return true;
    }

    void store_pc_fixed(u32 address) {
        move_constant(scratch.w(), address);
        a_.str(scratch.w(), state_mem(rt_.pc_offset, 4));
        a_.add(scratch.w(), scratch.w(), Imm(4));
        a_.str(scratch.w(), state_mem(rt_.next_pc_offset, 4));
    }
    bool store_pc(const Operation& o) {
        if (o.a == none) {
            store_pc_fixed(static_cast<u32>(o.imm));
            return true;
        }
        const auto value = in_reg(o.a);
        if (!value) {
            return false;
        }
        a_.mov(target.w(), value->w());
        a_.str(target.w(), state_mem(rt_.pc_offset, 4));
        a_.add(next.w(), target.w(), Imm(4));
        a_.str(next.w(), state_mem(rt_.next_pc_offset, 4));
        return true;
    }

    void unreported(const Gp& dst, u32 counted) {
        move_constant(dst.w(), counted);
        a_.sub(dst.w(), dst.w(), reported);
    }

    void call(const Operation& o, u32 counted) {
        for (std::size_t n = 0; n < o.call_args.size(); ++n) {
            const Arg& arg = o.call_args[n];
            const Gp to = a64::x(static_cast<u32>(n));
            switch (arg.kind) {
            case Arg::Kind::state: a_.mov(to, state); break;
            case Arg::Kind::jit: a_.mov(to, jit); break;
            case Arg::Kind::unreported: unreported(to, counted); break;
            default: move_constant(to, arg.constant); break;
            }
        }
        call_address(o.call);
    }

    bool call_out(const Operation& o) {
        if (rt_.pc_offset >= 0 && !store_pc(o)) {
            return false;
        }
        call(o, o.counted);
        a_.cbz(a64::x0, stop_);
        stop_used_ = true;
        move_constant(reported, o.counted);
        return true;
    }

    void leave(bool dynamic, u32 counted) {
        const Label unlinked = a_.newLabel();
        move_constant(link_reg, rt_.new_link());
        move_constant(counted_reg, counted);
        call_address(rt_.link_checks[dynamic ? 1 : 0]);
        a_.cbz(a64::x0, unlinked);
        a_.br(a64::x0);
        a_.bind(unlinked);
        move_constant(counted_reg, counted);
        jump_to(rt_.unlinked);
    }

    // The second operand: an immediate if `fits` takes it, or a register.
    template <typename Emit>
    bool binary(u32 i, const Operation& o, bool word, auto fits, Emit emit) {
        const auto a = in_reg(o.a);
        if (!a) {
            return false;
        }
        const auto dst = result(i, o.a);
        if (!dst) {
            return false;
        }
        const Gp d = word ? dst->w() : *dst;
        const Gp s = word ? a->w() : *a;
        if (is_constant(o.b) && fits(constant_of(o.b))) {
            emit(d, s, Imm(constant_of(o.b)));
        } else {
            const auto b = in_reg(o.b);
            if (!b) {
                return false;
            }
            emit(d, s, word ? b->w() : *b);
        }
        if (word) {
            a_.sxtw(*dst, d);
        }
        return settle(i);
    }

    // Sets the flags as compare `i` tests them, and says which condition is true.
    std::optional<arm::CondCode> flags_of(u32 i) {
        const Operation& o = ops_[i];
        const auto a = in_reg(o.a);
        if (!a) {
            return std::nullopt;
        }
        if (o.op == Op::Overflow32) {
            const auto b = in_reg(o.b);
            if (!b) {
                return std::nullopt;
            }
            a_.adds(scratch.w(), a->w(), b->w());
            return arm::CondCode::kVS;
        }
        if (is_constant(o.b) && arithmetic_immediate(constant_of(o.b))) {
            a_.cmp(*a, Imm(constant_of(o.b)));
        } else if (is_constant(o.b) && arithmetic_immediate(0 - constant_of(o.b))) {
            a_.cmn(*a, Imm(0 - constant_of(o.b)));
        } else {
            const auto b = in_reg(o.b);
            if (!b) {
                return std::nullopt;
            }
            a_.cmp(*a, *b);
        }
        switch (o.op) {
        case Op::Lt: return arm::CondCode::kLT;
        case Op::Ltu: return arm::CondCode::kLO;
        case Op::Gtu: return arm::CondCode::kHI;
        case Op::Eq: return arm::CondCode::kEQ;
        case Op::Ne: return arm::CondCode::kNE;
        default: return arm::CondCode::kGE;
        }
    }

    a64::Mem at_host(const Gp& address) { return a64::ptr(address); }

    void load(const Gp& dst, const a64::Mem& at, u32 size, bool sign) {
        switch (size) {
        case 8: a_.ldr(dst, at); break;
        case 4: sign ? a_.ldrsw(dst, at) : a_.ldr(dst.w(), at); break;
        case 2: sign ? a_.ldrsh(dst, at) : a_.ldrh(dst.w(), at); break;
        default: sign ? a_.ldrsb(dst, at) : a_.ldrb(dst.w(), at); break;
        }
    }
    void store(const Gp& value, const a64::Mem& at, u32 size) {
        switch (size) {
        case 8: a_.str(value, at); break;
        case 4: a_.str(value.w(), at); break;
        case 2: a_.strh(value.w(), at); break;
        default: a_.strb(value.w(), at); break;
        }
    }

    bool emit(u32 i) {
        const Operation& o = ops_[i];
        if (fused_[i]) {
            return true;
        }
        const auto logical = [](u64 v) { return arm::Utils::isLogicalImm(v, 64); };
        const auto shift_amount = [](u64) { return true; };
        switch (o.op) {
        case Op::Const: homes_[i] = {Home::Kind::constant, 0}; return true;
        case Op::StateAddr: {
            const auto dst = result(i);
            if (!dst) {
                return false;
            }
            move_constant(scratch2, o.imm);
            a_.add(*dst, state, scratch2);
            return settle(i);
        }
        case Op::Load: {
            const auto dst = result(i);
            if (!dst) {
                return false;
            }
            load(*dst, state_mem(static_cast<s32>(o.imm), o.size), o.size, o.sign);
            return settle(i);
        }
        case Op::Store: {
            const a64::Mem at = state_mem(static_cast<s32>(o.imm), o.size);
            if (is_constant(o.a) && constant_of(o.a) == 0) {
                store(a64::xzr, at, o.size);
                return true;
            }
            if (is_constant(o.a)) {
                move_constant(scratch, constant_of(o.a));
                store(scratch, at, o.size);
                return true;
            }
            const auto value = in_reg(o.a);
            if (!value) {
                return false;
            }
            store(*value, at, o.size);
            return true;
        }
        case Op::Add:
            return binary(i, o, false, arithmetic_immediate,
                          [&](const Gp& d, const Gp& a, const auto& b) { a_.add(d, a, b); });
        case Op::Sub:
            return binary(i, o, false, arithmetic_immediate,
                          [&](const Gp& d, const Gp& a, const auto& b) { a_.sub(d, a, b); });
        case Op::And:
            return binary(i, o, false, logical,
                          [&](const Gp& d, const Gp& a, const auto& b) { a_.and_(d, a, b); });
        case Op::Or:
            return binary(i, o, false, logical,
                          [&](const Gp& d, const Gp& a, const auto& b) { a_.orr(d, a, b); });
        case Op::Xor:
            return binary(i, o, false, logical,
                          [&](const Gp& d, const Gp& a, const auto& b) { a_.eor(d, a, b); });
        case Op::Add32:
            return binary(
                i, o, true, [](u64 v) { return arithmetic_immediate(v & 0xFFFFFFFF); },
                [&](const Gp& d, const Gp& a, const auto& b) {
                    if constexpr (std::is_same_v<std::decay_t<decltype(b)>, Imm>) {
                        a_.add(d, a, Imm(b.value() & 0xFFFFFFFF));
                    } else {
                        a_.add(d, a, b);
                    }
                });
        case Op::Sub32:
            return binary(
                i, o, true, [](u64 v) { return arithmetic_immediate(v & 0xFFFFFFFF); },
                [&](const Gp& d, const Gp& a, const auto& b) {
                    if constexpr (std::is_same_v<std::decay_t<decltype(b)>, Imm>) {
                        a_.sub(d, a, Imm(b.value() & 0xFFFFFFFF));
                    } else {
                        a_.sub(d, a, b);
                    }
                });
        case Op::Shl:
        case Op::Shr:
        case Op::Sar:
        case Op::Shl32:
        case Op::Shr32:
        case Op::Sar32: {
            const bool word = o.op == Op::Shl32 || o.op == Op::Shr32 || o.op == Op::Sar32;
            const Op kind =
                word ? static_cast<Op>(static_cast<u8>(o.op) -
                                       (static_cast<u8>(Op::Shl32) - static_cast<u8>(Op::Shl)))
                     : o.op;
            const u64 mask = word ? 31 : 63;
            return binary(i, o, word, shift_amount, [&](const Gp& d, const Gp& a, const auto& b) {
                if constexpr (std::is_same_v<std::decay_t<decltype(b)>, Imm>) {
                    const Imm n{static_cast<u64>(b.value()) & mask};
                    kind == Op::Shl   ? a_.lsl(d, a, n)
                    : kind == Op::Shr ? a_.lsr(d, a, n)
                                      : a_.asr(d, a, n);
                } else {
                    kind == Op::Shl   ? a_.lsl(d, a, b)
                    : kind == Op::Shr ? a_.lsr(d, a, b)
                                      : a_.asr(d, a, b);
                }
            });
        }
        case Op::Mul: {
            const auto a = in_reg(o.a);
            const auto b = a ? in_reg(o.b) : std::nullopt;
            const auto dst = b ? result(i, o.a) : std::nullopt;
            if (!dst) {
                return false;
            }
            a_.mul(*dst, *a, *b);
            return settle(i);
        }
        case Op::Not:
        case Op::Sext32:
        case Op::Zext32: {
            const auto a = in_reg(o.a);
            const auto dst = a ? result(i, o.a) : std::nullopt;
            if (!dst) {
                return false;
            }
            if (o.op == Op::Not) {
                a_.mvn(*dst, *a);
            } else if (o.op == Op::Sext32) {
                a_.sxtw(*dst, a->w());
            } else {
                a_.mov(dst->w(), a->w());
            }
            return settle(i);
        }
        case Op::Lt:
        case Op::Ltu:
        case Op::Gtu:
        case Op::Eq:
        case Op::Ne:
        case Op::Ge:
        case Op::Overflow32: {
            const auto condition = flags_of(i);
            const auto dst = condition ? result(i) : std::nullopt;
            if (!dst) {
                return false;
            }
            a_.cset(*dst, Imm(static_cast<u32>(*condition)));
            return settle(i);
        }
        case Op::Select: {
            const auto chosen = in_reg(o.b);
            const auto kept = chosen ? in_reg(o.c) : std::nullopt;
            if (!kept) {
                return false;
            }
            std::optional<arm::CondCode> condition;
            if (fused_into_[i] != none) {
                condition = flags_of(o.a);
            } else if (const auto test = in_reg(o.a)) {
                a_.cmp(*test, Imm(0));
                condition = arm::CondCode::kNE;
            }
            const auto dst = condition ? result(i, o.c) : std::nullopt;
            if (!dst) {
                return false;
            }
            a_.csel(*dst, *chosen, *kept, Imm(static_cast<u32>(*condition)));
            return settle(i);
        }
        case Op::Unreported: {
            const auto dst = result(i);
            if (!dst) {
                return false;
            }
            unreported(*dst, o.counted);
            return settle(i);
        }
        case Op::Begin: groups_.push_back({a_.newLabel(), a_.newLabel(), i}); return true;
        case Op::Guard: {
            const Label& fallback = groups_.back().fallback;
            if (fused_into_[i] != none) {
                const auto condition = flags_of(o.a);
                if (!condition) {
                    return false;
                }
                a_.b(*condition, fallback);
                return true;
            }
            const auto condition = in_reg(o.a);
            if (!condition) {
                return false;
            }
            a_.cbnz(*condition, fallback);
            return true;
        }
        case Op::End: {
            const Group group = groups_.back();
            groups_.pop_back();
            ended_begin_ = group.begin;
            a_.b(group.done);
            a_.bind(group.fallback);
            if (!call_out(ops_[group.begin])) {
                return false;
            }
            a_.bind(group.done);
            return true;
        }
        case Op::Interpret: return call_out(o);
        case Op::HostAddr: {
            const auto a = in_reg(o.a);
            const auto dst = a ? result(i, o.a) : std::nullopt;
            const auto entry = dst ? temp() : std::nullopt;
            if (!entry) {
                return false;
            }
            const Label& fallback = groups_.back().fallback;
            a_.mov(dst->w(), a->w()); // The low word, the guest address
            if (o.size == 2 || o.size == 4 || o.size == 8) {
                a_.tst(dst->w(), Imm(o.size - 1));
                a_.b_ne(fallback);
            }
            // The page's entry, at the tables + table + (page % entries) * 16, must name it.
            const s32 table = o.sign ? rt_.store_table_offset : rt_.load_table_offset;
            a_.lsr(scratch.w(), dst->w(), Imm(rt_.page_bits));
            a_.and_(scratch2.w(), scratch.w(), Imm(rt_.page_entries - 1));
            a_.add(scratch2, pages, scratch2, a64::lsl(4));
            if (table != 0) {
                move_constant(entry->w(), static_cast<u64>(table));
                a_.add(scratch2, scratch2, *entry);
            }
            a_.ldr(entry->w(), a64::ptr(scratch2));
            a_.cmp(entry->w(), scratch.w());
            a_.b_ne(fallback);
            a_.ldr(*entry, a64::ptr(scratch2, 8));
            a_.and_(dst->w(), dst->w(), Imm((u64{1} << rt_.page_bits) - 1));
            a_.add(*dst, *dst, *entry);
            return settle(i);
        }
        case Op::LoadHost: {
            const auto a = in_reg(o.a);
            const auto dst = a ? result(i, o.a) : std::nullopt;
            if (!dst) {
                return false;
            }
            load(*dst, at_host(*a), o.size, o.sign);
            return settle(i);
        }
        case Op::StoreHost: {
            const auto at = in_reg(o.a);
            const auto value = at ? in_reg(o.b) : std::nullopt;
            if (!value) {
                return false;
            }
            store(*value, at_host(*at), o.size);
            return true;
        }
        case Op::Copy16: {
            const auto from = in_reg(o.a);
            const auto to = from ? in_reg(o.b) : std::nullopt;
            if (!to) {
                return false;
            }
            a_.ldp(scratch, scratch2, a64::ptr(*from));
            a_.stp(scratch, scratch2, a64::ptr(*to));
            return true;
        }
        case Op::Call:
            call(o, o.counted);
            if (o.size != 0) {
                busy_[0] = true; // X0, the result, as nothing in the pool outlives a call
                homes_[i] = {Home::Kind::reg, 0};
                return settle(i);
            }
            return true;
        case Op::Exit:
            if (!store_pc(o)) {
                return false;
            }
            leave(o.a != none, o.counted);
            return true;
        case Op::ExitIf: {
            const Label on = a_.newLabel();
            if (fused_into_[i] != none) {
                const auto condition = flags_of(o.b);
                if (!condition) {
                    return false;
                }
                a_.b(arm::negateCond(*condition), on);
            } else {
                const auto condition = in_reg(o.b);
                if (!condition) {
                    return false;
                }
                a_.cbz(*condition, on);
            }
            store_pc_fixed(static_cast<u32>(o.imm));
            leave(false, o.counted);
            a_.bind(on);
            return true;
        }
        case Op::Stop:
            a_.mov(a64::x0, a64::xzr);
            jump_to(rt_.exit);
            return true;
        case Op::Return: {
            const auto value = in_reg(o.a);
            if (!value) {
                return false;
            }
            a_.mov(a64::x0, *value);
            jump_to(rt_.exit);
            return true;
        }
        case Op::Repeat: {
            const auto again = in_reg(o.a);
            if (!again) {
                return false;
            }
            a_.cbnz(*again, top_);
            return true;
        }
        default: return vector(i, o);
        }
        return false;
    }

    // A two-operand vector operation.
    template <typename Emit> bool vbinary(u32 i, const Operation& o, Emit emit) {
        const auto a = in_vreg(o.a);
        const auto b = a ? in_vreg(o.b) : std::nullopt;
        const auto dst = b ? vresult(i, o.a) : std::nullopt;
        if (!dst) {
            return false;
        }
        emit(*dst, *a, *b);
        return settle(i);
    }
    template <typename Emit> bool vunary(u32 i, const Operation& o, Emit emit) {
        const auto a = in_vreg(o.a);
        const auto dst = a ? vresult(i, o.a) : std::nullopt;
        if (!dst) {
            return false;
        }
        emit(*dst, *a);
        return settle(i);
    }

    bool vector(u32 i, const Operation& o) {
        switch (o.op) {
        case Op::VLoad: {
            const auto dst = vresult(i);
            if (!dst) {
                return false;
            }
            a_.ldr(dst->q(), state_mem(static_cast<s32>(o.imm), 16));
            return settle(i);
        }
        case Op::VStore: {
            const auto value = in_vreg(o.a);
            if (!value) {
                return false;
            }
            a_.str(value->q(), state_mem(static_cast<s32>(o.imm), 16));
            return true;
        }
        case Op::VLoadHost: {
            const auto at = in_reg(o.a);
            const auto dst = at ? vresult(i) : std::nullopt;
            if (!dst) {
                return false;
            }
            a_.ldr(dst->q(), at_host(*at));
            return settle(i);
        }
        case Op::VStoreHost: {
            const auto at = in_reg(o.a);
            const auto value = at ? in_vreg(o.b) : std::nullopt;
            if (!value) {
                return false;
            }
            a_.str(value->q(), at_host(*at));
            return true;
        }
        case Op::VSplat: {
            const auto value = in_reg(o.a);
            const auto dst = value ? vresult(i) : std::nullopt;
            if (!dst) {
                return false;
            }
            a_.dup(v4(*dst), value->w());
            return settle(i);
        }
        case Op::VShuffle: {
            const auto from = in_vreg(o.a);
            const auto dst = from ? vresult(i) : std::nullopt;
            if (!dst) {
                return false;
            }
            const u32 order = static_cast<u32>(o.imm & 0xFF);
            if (order == (order & 3) * 0x55) {
                a_.dup(v4(*dst), v4(*from).at(order & 3)); // One lane in all four
            } else {
                for (u32 n = 0; n < 4; ++n) {
                    a_.ins(v4(work0).at(n), v4(*from).at((order >> (2 * n)) & 3));
                }
                a_.mov(v16(*dst), v16(work0));
            }
            return settle(i);
        }
        case Op::VAnd:
            return vbinary(i, o, [&](const Vec& d, const Vec& a, const Vec& b) {
                a_.and_(v16(d), v16(a), v16(b));
            });
        case Op::VOr:
            return vbinary(i, o, [&](const Vec& d, const Vec& a, const Vec& b) {
                a_.orr(v16(d), v16(a), v16(b));
            });
        case Op::VXor:
            return vbinary(i, o, [&](const Vec& d, const Vec& a, const Vec& b) {
                a_.eor(v16(d), v16(a), v16(b));
            });
        case Op::VAndNot:
            return vbinary(i, o, [&](const Vec& d, const Vec& a, const Vec& b) {
                a_.bic(v16(d), v16(a), v16(b));
            });
        case Op::VAddF:
            return vbinary(i, o, [&](const Vec& d, const Vec& a, const Vec& b) {
                a_.fadd(v4(d), v4(a), v4(b));
            });
        case Op::VSubF:
            return vbinary(i, o, [&](const Vec& d, const Vec& a, const Vec& b) {
                a_.fsub(v4(d), v4(a), v4(b));
            });
        case Op::VMulF:
            return vbinary(i, o, [&](const Vec& d, const Vec& a, const Vec& b) {
                a_.fmul(v4(d), v4(a), v4(b));
            });
        case Op::VEqF:
            return vbinary(i, o, [&](const Vec& d, const Vec& a, const Vec& b) {
                a_.fcmeq(v4(d), v4(a), v4(b));
            });
        case Op::VNeF:
            return vbinary(i, o, [&](const Vec& d, const Vec& a, const Vec& b) {
                a_.fcmeq(v4(d), v4(a), v4(b));
                a_.mvn(v16(d), v16(d));
            });
        case Op::VEq32:
            return vbinary(i, o, [&](const Vec& d, const Vec& a, const Vec& b) {
                a_.cmeq(v4(d), v4(a), v4(b));
            });
        case Op::VGt32:
            return vbinary(i, o, [&](const Vec& d, const Vec& a, const Vec& b) {
                a_.cmgt(v4(d), v4(a), v4(b));
            });
        case Op::VSub32:
            return vbinary(i, o, [&](const Vec& d, const Vec& a, const Vec& b) {
                a_.sub(v4(d), v4(a), v4(b));
            });
        case Op::VSar32: {
            const u32 bits = static_cast<u32>(o.imm & 31);
            return vunary(i, o, [&](const Vec& d, const Vec& a) {
                if (bits == 0) {
                    a_.mov(v16(d), v16(a));
                } else {
                    a_.sshr(v4(d), v4(a), Imm(bits));
                }
            });
        }
        case Op::VToInt:
            // FCVTZS truncates and limits to the integers' range itself.
            return vunary(i, o, [&](const Vec& d, const Vec& a) { a_.fcvtzs(v4(d), v4(a)); });
        case Op::VFromInt:
            return vunary(i, o, [&](const Vec& d, const Vec& a) { a_.scvtf(v4(d), v4(a)); });
        case Op::VMask: {
            // Each lane's sign, all ones or none, picks its bit from {8, 4, 2, 1}, summed.
            const auto from = in_vreg(o.a);
            const auto dst = from ? result(i) : std::nullopt;
            if (!dst) {
                return false;
            }
            move_constant(scratch, (u64{4} << 32) | 8);
            move_constant(scratch2, (u64{1} << 32) | 2);
            a_.ins(work1.d2().at(0), scratch);
            a_.ins(work1.d2().at(1), scratch2);
            a_.sshr(v4(work0), v4(*from), Imm(31));
            a_.and_(v16(work0), v16(work0), v16(work1));
            a_.addv(work0.s(), v4(work0));
            a_.umov(dst->w(), v4(work0).at(0));
            return settle(i);
        }
        default: return false;
        }
    }

    struct Group {
        Label fallback;
        Label done;
        u32 begin;
    };

    const Block& block_;
    const std::vector<Operation>& ops_;
    const A64Runtime& rt_;
    CodeHolder& code_;
    Failed failed_;
    a64::Assembler a_;
    Label stop_;
    Label top_; // The first operation, where a Repeat goes
    bool stop_used_ = false;
    std::vector<u32> last_use_;
    std::vector<bool> spilled_;
    std::vector<bool> fused_;
    std::vector<Value> fused_into_;
    std::vector<Home> homes_;
    std::array<bool, pool.size()> busy_{};
    std::array<bool, spill_slots> slot_busy_{};
    std::vector<u32> temps_;
    std::array<bool, vpool_size> vbusy_{};
    std::array<bool, vector_slots> vslot_busy_{};
    std::vector<u32> vtemps_;
    u32 current_ = 0; // The operation being emitted
    std::vector<Group> groups_;
    u32 ended_begin_ = 0;
};

} // namespace

struct A64Backend::Buffers {
    CodeHolder code;
};

A64Backend::A64Backend() : buffers_{std::make_unique<Buffers>()} {}
A64Backend::~A64Backend() = default;

X64Routines assemble_function_routines_a64(std::span<u8> into) {
    CodeHolder code;
    code.init(Environment{Arch::kAArch64}, reinterpret_cast<std::uint64_t>(into.data()));
    Failed failed;
    code.setErrorHandler(&failed);
    a64::Assembler a{&code};
    X64Routines at{};
    const u32 room = (frame_bytes + 15) & ~15u;
    at.enter = a.offset();
    a.stp(a64::x29, a64::x30, a64::ptr_pre(a64::sp, -64));
    a.stp(a64::x19, a64::x20, a64::ptr(a64::sp, 16));
    a.stp(a64::x21, a64::x22, a64::ptr(a64::sp, 32));
    a.stp(a64::x23, a64::x24, a64::ptr(a64::sp, 48));
    a.sub(a64::sp, a64::sp, Imm(room));
    a.mov(state, a64::x0);
    a.mov(jit, a64::x1);
    a.br(a64::x2);
    at.exit = a.offset();
    a.add(a64::sp, a64::sp, Imm(room));
    a.ldp(a64::x23, a64::x24, a64::ptr(a64::sp, 48));
    a.ldp(a64::x21, a64::x22, a64::ptr(a64::sp, 32));
    a.ldp(a64::x19, a64::x20, a64::ptr(a64::sp, 16));
    a.ldp(a64::x29, a64::x30, a64::ptr_post(a64::sp, 64));
    a.ret(a64::x30);
    if (failed.failed || code.flatten() != kErrorOk || code.codeSize() > into.size()) {
        throw std::runtime_error{"AsmJit couldn't assemble the AArch64 function routines"};
    }
    code.copyFlattenedData(into.data(), code.codeSize());
    at.size = code.codeSize();
    return at;
}

std::optional<A64Backend::Placed> A64Backend::compile(const Block& block, const A64Runtime& runtime,
                                                      std::span<u8> into) {
    return Compiler{block, runtime, buffers_->code, into.data()}.compile(into);
}

} // namespace ir
