#include "jit/ir_x64.h"

#include <asmjit/x86.h>

#include <algorithm>
#include <limits>

namespace ir {

namespace {

using namespace asmjit;
using x86::Gp;

// Where a value is: in a register, in a spill slot, a constant not yet in either, or nowhere.
struct Home {
    enum class Kind : u8 { none, reg, slot, constant } kind = Kind::none;
    u32 index = 0; // Of the register in the pool, or of the slot
};

bool fits_imm32(u64 value) {
    const auto s = static_cast<s64>(value);
    return s >= std::numeric_limits<s32>::min() && s <= std::numeric_limits<s32>::max();
}

class Compiler {
public:
    Compiler(const Block& block, const X64Runtime& runtime, CodeHolder& code, const u8* at)
        : ops_{block.operations}, rt_{runtime}, code_{code} {
        code_.reset(ResetPolicy::kSoft);
        code_.init(Environment::host(), reinterpret_cast<std::uint64_t>(at));
        code_.attach(&a_);
        stop_ = a_.newLabel();
    }

    std::optional<X64Backend::Placed> compile(std::span<u8> into) {
        analyse();
        a_.mov(x86::r14d, 0); // Nothing reported yet
        const std::size_t linked_entry = a_.offset();
        for (u32 i = 0; i < ops_.size(); ++i) {
            if (!emit(i)) {
                return std::nullopt;
            }
            release(i);
        }
        if (stop_used_) {
            a_.bind(stop_);
            a_.xor_(x86::eax, x86::eax);
            a_.jmp(Imm(reinterpret_cast<std::uint64_t>(rt_.exit)));
        }
        if (code_.flatten() != kErrorOk || code_.resolveUnresolvedLinks() != kErrorOk ||
            code_.relocateToBase(code_.baseAddress()) != kErrorOk) {
            return std::nullopt;
        }
        const std::size_t size = code_.codeSize();
        if (size > into.size()) {
            return std::nullopt;
        }
        code_.copyFlattenedData(into.data(), size);
        return X64Backend::Placed{size, linked_entry};
    }

private:
    // The registers values live in. RCX is kept free for shift counts and addresses' pages, and
    // R12 and R13 for exits' targets.
    static constexpr std::array<x86::Gp, 8> pool{x86::rax, x86::rdx, x86::rsi, x86::rdi,
                                                 x86::r8,  x86::r9,  x86::r10, x86::r11};

    // Where each value is last used, and which outlive a call, as values in the pool don't.
    void analyse() {
        const auto count = static_cast<u32>(ops_.size());
        last_use_.resize(count);
        for (u32 v = 0; v < count; ++v) {
            last_use_[v] = v; // Unused, it's free as soon as it's made
        }
        homes_.assign(count, {});
        std::vector<u32> calls;
        std::vector<u32> begins;
        for (u32 i = 0; i < count; ++i) {
            const Operation& o = ops_[i];
            for (const Value v : {o.a, o.b, o.c}) {
                if (v != none) {
                    last_use_[v] = std::max(last_use_[v], i);
                }
            }
            if (o.op == Op::Begin) {
                begins.push_back(i);
            }
            if (o.op == Op::End) {
                // The fallback, at the group's end, stores the PC the group began with.
                const Operation& begin = ops_[begins.back()];
                if (begin.a != none) {
                    last_use_[begin.a] = std::max(last_use_[begin.a], i);
                }
                begins.pop_back();
                calls.push_back(i);
            }
            if (o.op == Op::Interpret || o.op == Op::Call) {
                calls.push_back(i);
            }
        }
        // A compare whose only use is a guard, a conditional exit or a select straight after it,
        // constants aside, sets the flags that one tests, rather than a value.
        fused_.assign(count, false);
        fused_into_.assign(count, none);
        for (u32 i = 0; i < count; ++i) {
            if (!is_compare(ops_[i].op)) {
                continue;
            }
            u32 j = i + 1;
            while (j < count && ops_[j].op == Op::Const) {
                ++j;
            }
            if (j >= count || last_use_[i] != j) {
                continue;
            }
            const Operation& user = ops_[j];
            const bool tests = (user.op == Op::Guard && user.a == i) ||
                               (user.op == Op::ExitIf && user.b == i) ||
                               (user.op == Op::Select && user.a == i && user.b != i && user.c != i);
            if (tests) {
                fused_[i] = true;
                fused_into_[j] = i;
                for (const Value v : {ops_[i].a, ops_[i].b}) {
                    last_use_[v] = std::max(last_use_[v], j);
                }
            }
        }

        // A value outlives a call if the first call after it comes before its last use.
        spilled_.assign(count, false);
        u32 next_call = std::numeric_limits<u32>::max();
        auto call = calls.rbegin();
        for (u32 v = count; v-- > 0;) {
            while (call != calls.rend() && *call > v) {
                next_call = *call;
                ++call;
            }
            spilled_[v] = next_call < last_use_[v];
        }
    }

    // Frees what op `i` last used, and its own result if nothing uses it.
    void release(u32 i) {
        const Operation& o = ops_[i];
        const auto free = [&](Value v) {
            if (homes_[v].kind == Home::Kind::reg) {
                busy_[homes_[v].index] = false;
            } else if (homes_[v].kind == Home::Kind::slot) {
                slot_busy_[homes_[v].index] = false;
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
    }

    std::optional<u32> free_register() {
        for (u32 r = 0; r < pool.size(); ++r) {
            if (!busy_[r]) {
                busy_[r] = true;
                return r;
            }
        }
        return std::nullopt;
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
    static x86::Mem slot_mem(u32 slot) {
        return x86::qword_ptr(x86::rsp, static_cast<s32>(slot * 8));
    }

    // A register for this operation alone.
    std::optional<Gp> temp() {
        const auto r = free_register();
        if (!r) {
            return std::nullopt;
        }
        temps_.push_back(*r);
        return pool[*r];
    }

    bool is_constant(Value v) const { return ops_[v].op == Op::Const; }

    static bool is_compare(Op op) {
        return op == Op::Lt || op == Op::Ltu || op == Op::Gtu || op == Op::Eq || op == Op::Ne ||
               op == Op::Ge || op == Op::Overflow32;
    }

    // Sets the flags as fused compare `i` would test them, and says which condition is true.
    std::optional<x86::CondCode> flags_of(u32 i) {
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
            a_.mov(x86::ecx, a->r32());
            a_.add(x86::ecx, b->r32());
            return x86::CondCode::kO;
        }
        if (is_constant(o.b) && fits_imm32(constant_of(o.b))) {
            a_.cmp(*a, Imm(static_cast<s64>(constant_of(o.b))));
        } else {
            const auto b = in_reg(o.b);
            if (!b) {
                return std::nullopt;
            }
            a_.cmp(*a, *b);
        }
        switch (o.op) {
        case Op::Lt: return x86::CondCode::kL;
        case Op::Ltu: return x86::CondCode::kB;
        case Op::Gtu: return x86::CondCode::kA;
        case Op::Eq: return x86::CondCode::kE;
        case Op::Ne: return x86::CondCode::kNE;
        default: return x86::CondCode::kGE;
        }
    }
    u64 constant_of(Value v) const { return ops_[v].imm; }

    void move_constant(const Gp& dst, u64 value) {
        if (value <= 0xFFFFFFFF) {
            a_.mov(dst.r32(), Imm(static_cast<u32>(value)));
        } else if (fits_imm32(value)) {
            a_.mov(dst, Imm(static_cast<s64>(value)));
        } else {
            a_.movabs(dst, Imm(value));
        }
    }

    // The value in a register, loading it from a slot or as a constant into one for this
    // operation if it isn't in one.
    std::optional<Gp> in_reg(Value v) {
        if (homes_[v].kind == Home::Kind::reg) {
            return pool[homes_[v].index];
        }
        const auto t = temp();
        if (!t) {
            return std::nullopt;
        }
        if (is_constant(v)) {
            move_constant(*t, constant_of(v));
        } else {
            a_.mov(*t, slot_mem(homes_[v].index));
        }
        return t;
    }

    // A register holding `v` that this operation may overwrite for its result `i`: v's own if this
    // is its last use, or a fresh one with a copy.
    std::optional<Gp> take(Value v, u32 i) {
        const Operation& o = ops_[i];
        int uses = (o.a == v) + (o.b == v) + (o.c == v);
        if (fused_into_[i] != none) {
            const Operation& test = ops_[fused_into_[i]];
            uses += (test.a == v) + (test.b == v);
        }
        if (homes_[v].kind == Home::Kind::reg && last_use_[v] == i && uses == 1) {
            const u32 r = homes_[v].index;
            homes_[v].kind = Home::Kind::none;
            homes_[i] = {Home::Kind::reg, r};
            return pool[r];
        }
        const auto dst = result(i);
        if (!dst) {
            return std::nullopt;
        }
        if (homes_[v].kind == Home::Kind::reg) {
            a_.mov(*dst, pool[homes_[v].index]);
        } else if (is_constant(v)) {
            move_constant(*dst, constant_of(v));
        } else {
            a_.mov(*dst, slot_mem(homes_[v].index));
        }
        return dst;
    }

    // A register for result `i`.
    std::optional<Gp> result(u32 i) {
        const auto r = free_register();
        if (!r) {
            return std::nullopt;
        }
        homes_[i] = {Home::Kind::reg, *r};
        return pool[*r];
    }

    // Once result `i` is computed: a value that outlives a call goes to a slot.
    bool settle(u32 i) {
        if (!spilled_[i] || homes_[i].kind != Home::Kind::reg) {
            return true;
        }
        const auto slot = free_slot();
        if (!slot) {
            return false;
        }
        a_.mov(slot_mem(*slot), pool[homes_[i].index]);
        busy_[homes_[i].index] = false;
        homes_[i] = {Home::Kind::slot, *slot};
        return true;
    }

    void store_pc_fixed(u32 address) {
        a_.mov(x86::dword_ptr(x86::rbx, rt_.pc_offset), Imm(address));
        a_.mov(x86::dword_ptr(x86::rbx, rt_.next_pc_offset), Imm(address + 4));
    }
    bool store_pc(const Operation& o) {
        if (o.a == none) {
            store_pc_fixed(static_cast<u32>(o.imm));
            return true;
        }
        const auto target = in_reg(o.a);
        if (!target) {
            return false;
        }
        a_.mov(x86::r12d, target->r32());
        a_.mov(x86::dword_ptr(x86::rbx, rt_.pc_offset), x86::r12d);
        a_.lea(x86::r13d, x86::ptr(x86::r12, 4));
        a_.mov(x86::dword_ptr(x86::rbx, rt_.next_pc_offset), x86::r13d);
        return true;
    }

    void unreported(const Gp& dst, u32 counted) {
        a_.mov(dst.r32(), Imm(counted));
        a_.sub(dst.r32(), x86::r14d);
    }

    // A call of the guest's code with constant, state, JIT and unreported arguments.
    void call(const Operation& o, u32 counted) {
        static constexpr std::array<x86::Gp, 6> args{x86::rdi, x86::rsi, x86::rdx,
                                                     x86::rcx, x86::r8,  x86::r9};
        for (std::size_t n = 0; n < o.call_args.size(); ++n) {
            const Arg& arg = o.call_args[n];
            switch (arg.kind) {
            case Arg::Kind::state: a_.mov(args[n], x86::rbx); break;
            case Arg::Kind::jit: a_.mov(args[n], x86::rbp); break;
            case Arg::Kind::unreported: unreported(args[n], counted); break;
            default: move_constant(args[n], arg.constant); break;
            }
        }
        a_.mov(x86::rax, Imm(reinterpret_cast<std::uint64_t>(o.call)));
        a_.call(x86::rax);
    }

    // A call out to the interpreter: the block stops if it says so, and otherwise the run has
    // been told of every cycle through `counted`.
    bool call_out(const Operation& o) {
        if (!store_pc(o)) {
            return false;
        }
        call(o, o.counted);
        a_.test(x86::rax, x86::rax);
        a_.jz(stop_);
        stop_used_ = true;
        a_.mov(x86::r14d, Imm(o.counted));
        return true;
    }

    // Leaves for the next block: straight on if the link holds, or through the guest JIT's
    // shared routine. The link check can change EDX, so it's set again for that.
    void leave(bool dynamic, u32 counted) {
        const Label unlinked = a_.newLabel();
        a_.mov(x86::rcx, Imm(rt_.new_link()));
        a_.mov(x86::edx, Imm(counted));
        a_.call(Imm(reinterpret_cast<std::uint64_t>(rt_.link_checks[dynamic ? 1 : 0])));
        a_.test(x86::rax, x86::rax);
        a_.jz(unlinked);
        a_.jmp(x86::rax);
        a_.bind(unlinked);
        a_.mov(x86::edx, Imm(counted));
        a_.jmp(Imm(reinterpret_cast<std::uint64_t>(rt_.unlinked)));
    }

    // A two-operand operation, into a register holding a.
    template <typename Emit> bool binary(u32 i, const Operation& o, Emit emit) {
        const auto dst = take(o.a, i);
        if (!dst) {
            return false;
        }
        if (is_constant(o.b) && fits_imm32(constant_of(o.b))) {
            emit(*dst, Imm(static_cast<s64>(constant_of(o.b))));
        } else {
            const auto b = in_reg(o.b);
            if (!b) {
                return false;
            }
            emit(*dst, *b);
        }
        return settle(i);
    }

    template <typename Set> bool compare(u32 i, const Operation& o, Set set) {
        const auto a = in_reg(o.a);
        if (!a) {
            return false;
        }
        if (is_constant(o.b) && fits_imm32(constant_of(o.b))) {
            a_.cmp(*a, Imm(static_cast<s64>(constant_of(o.b))));
        } else {
            const auto b = in_reg(o.b);
            if (!b) {
                return false;
            }
            a_.cmp(*a, *b);
        }
        const auto dst = result(i);
        if (!dst) {
            return false;
        }
        set(dst->r8());
        a_.movzx(dst->r32(), dst->r8());
        return settle(i);
    }

    template <typename Shift> bool shift(u32 i, const Operation& o, bool word, Shift emit) {
        const auto dst = take(o.a, i);
        if (!dst) {
            return false;
        }
        const Gp target = word ? dst->r32() : *dst;
        if (is_constant(o.b)) {
            emit(target, Imm(constant_of(o.b) & (word ? 31 : 63)));
        } else {
            const auto amount = in_reg(o.b);
            if (!amount) {
                return false;
            }
            a_.mov(x86::ecx, amount->r32());
            emit(target, x86::cl);
        }
        if (word) {
            a_.movsxd(*dst, dst->r32());
        }
        return settle(i);
    }

    bool emit(u32 i) {
        const Operation& o = ops_[i];
        if (fused_[i]) {
            return true; // Its user sets and tests the flags
        }
        switch (o.op) {
        case Op::Const: homes_[i] = {Home::Kind::constant, 0}; return true;
        case Op::StateAddr: {
            const auto dst = result(i);
            if (!dst) {
                return false;
            }
            a_.lea(*dst, x86::ptr(x86::rbx, static_cast<s32>(o.imm)));
            return settle(i);
        }
        case Op::Load: {
            const auto dst = result(i);
            if (!dst) {
                return false;
            }
            const auto offset = static_cast<s32>(o.imm);
            switch (o.size) {
            case 8: a_.mov(*dst, x86::qword_ptr(x86::rbx, offset)); break;
            case 4:
                if (o.sign) {
                    a_.movsxd(*dst, x86::dword_ptr(x86::rbx, offset));
                } else {
                    a_.mov(dst->r32(), x86::dword_ptr(x86::rbx, offset));
                }
                break;
            case 2:
                if (o.sign) {
                    a_.movsx(*dst, x86::word_ptr(x86::rbx, offset));
                } else {
                    a_.movzx(dst->r32(), x86::word_ptr(x86::rbx, offset));
                }
                break;
            default:
                if (o.sign) {
                    a_.movsx(*dst, x86::byte_ptr(x86::rbx, offset));
                } else {
                    a_.movzx(dst->r32(), x86::byte_ptr(x86::rbx, offset));
                }
                break;
            }
            return settle(i);
        }
        case Op::Store: {
            const auto offset = static_cast<s32>(o.imm);
            if (is_constant(o.a) && fits_imm32(constant_of(o.a)) && o.size >= 4) {
                const auto value = static_cast<s64>(constant_of(o.a));
                if (o.size == 8) {
                    a_.mov(x86::qword_ptr(x86::rbx, offset), Imm(value));
                } else {
                    a_.mov(x86::dword_ptr(x86::rbx, offset), Imm(static_cast<u32>(value)));
                }
                return true;
            }
            const auto value = in_reg(o.a);
            if (!value) {
                return false;
            }
            switch (o.size) {
            case 8: a_.mov(x86::qword_ptr(x86::rbx, offset), *value); break;
            case 4: a_.mov(x86::dword_ptr(x86::rbx, offset), value->r32()); break;
            case 2: a_.mov(x86::word_ptr(x86::rbx, offset), value->r16()); break;
            default: a_.mov(x86::byte_ptr(x86::rbx, offset), value->r8()); break;
            }
            return true;
        }
        case Op::Add: return binary(i, o, [&](const Gp& d, const auto& b) { a_.add(d, b); });
        case Op::Sub: return binary(i, o, [&](const Gp& d, const auto& b) { a_.sub(d, b); });
        case Op::And: return binary(i, o, [&](const Gp& d, const auto& b) { a_.and_(d, b); });
        case Op::Or: return binary(i, o, [&](const Gp& d, const auto& b) { a_.or_(d, b); });
        case Op::Xor: return binary(i, o, [&](const Gp& d, const auto& b) { a_.xor_(d, b); });
        case Op::Mul: {
            const auto dst = take(o.a, i);
            const auto b = dst ? in_reg(o.b) : std::nullopt;
            if (!b) {
                return false;
            }
            a_.imul(*dst, *b);
            return settle(i);
        }
        case Op::Add32:
        case Op::Sub32: {
            const bool add = o.op == Op::Add32;
            const auto word = [&](const Gp& d, const auto& b) {
                if constexpr (std::is_same_v<std::decay_t<decltype(b)>, Imm>) {
                    const Imm low{static_cast<s32>(b.value())};
                    add ? a_.add(d.r32(), low) : a_.sub(d.r32(), low);
                } else {
                    add ? a_.add(d.r32(), b.r32()) : a_.sub(d.r32(), b.r32());
                }
                a_.movsxd(d, d.r32());
            };
            return binary(i, o, word);
        }
        case Op::Not:
        case Op::Sext32:
        case Op::Zext32: {
            const auto dst = take(o.a, i);
            if (!dst) {
                return false;
            }
            if (o.op == Op::Not) {
                a_.not_(*dst);
            } else if (o.op == Op::Sext32) {
                a_.movsxd(*dst, dst->r32());
            } else {
                a_.mov(dst->r32(), dst->r32());
            }
            return settle(i);
        }
        case Op::Shl: return shift(i, o, false, [&](const Gp& d, const auto& n) { a_.shl(d, n); });
        case Op::Shr: return shift(i, o, false, [&](const Gp& d, const auto& n) { a_.shr(d, n); });
        case Op::Sar: return shift(i, o, false, [&](const Gp& d, const auto& n) { a_.sar(d, n); });
        case Op::Shl32: return shift(i, o, true, [&](const Gp& d, const auto& n) { a_.shl(d, n); });
        case Op::Shr32: return shift(i, o, true, [&](const Gp& d, const auto& n) { a_.shr(d, n); });
        case Op::Sar32: return shift(i, o, true, [&](const Gp& d, const auto& n) { a_.sar(d, n); });
        case Op::Lt: return compare(i, o, [&](const Gp& d) { a_.setl(d); });
        case Op::Ltu: return compare(i, o, [&](const Gp& d) { a_.setb(d); });
        case Op::Gtu: return compare(i, o, [&](const Gp& d) { a_.seta(d); });
        case Op::Eq: return compare(i, o, [&](const Gp& d) { a_.sete(d); });
        case Op::Ne: return compare(i, o, [&](const Gp& d) { a_.setne(d); });
        case Op::Ge: return compare(i, o, [&](const Gp& d) { a_.setge(d); });
        case Op::Select: {
            if (fused_into_[i] != none) {
                const auto chosen = in_reg(o.b);
                const auto dst = chosen ? take(o.c, i) : std::nullopt;
                const auto condition = dst ? flags_of(o.a) : std::nullopt;
                if (!condition) {
                    return false;
                }
                a_.cmov(*condition, *dst, *chosen);
                return settle(i);
            }
            const auto test = in_reg(o.a);
            const auto chosen = test ? in_reg(o.b) : std::nullopt;
            const auto dst = chosen ? take(o.c, i) : std::nullopt;
            if (!dst) {
                return false;
            }
            a_.test(*test, *test);
            a_.cmovne(*dst, *chosen);
            return settle(i);
        }
        case Op::Overflow32: {
            const auto a = in_reg(o.a);
            const auto b = a ? in_reg(o.b) : std::nullopt;
            const auto dst = b ? result(i) : std::nullopt;
            if (!dst) {
                return false;
            }
            a_.mov(x86::ecx, a->r32());
            a_.add(x86::ecx, b->r32());
            a_.seto(dst->r8());
            a_.movzx(dst->r32(), dst->r8());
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
            if (fused_into_[i] != none) {
                const auto condition = flags_of(o.a);
                if (!condition) {
                    return false;
                }
                a_.j(*condition, groups_.back().fallback);
                return true;
            }
            const auto condition = in_reg(o.a);
            if (!condition) {
                return false;
            }
            a_.test(*condition, *condition);
            a_.jnz(groups_.back().fallback);
            return true;
        }
        case Op::End: {
            const Group group = groups_.back();
            groups_.pop_back();
            ended_begin_ = group.begin;
            a_.jmp(group.done);
            a_.bind(group.fallback);
            if (!call_out(ops_[group.begin])) {
                return false;
            }
            a_.bind(group.done);
            return true;
        }
        case Op::Interpret: return call_out(o);
        case Op::HostAddr: {
            const auto dst = take(o.a, i);
            const auto entry = dst ? temp() : std::nullopt;
            if (!entry) {
                return false;
            }
            const Label& fallback = groups_.back().fallback;
            a_.mov(dst->r32(), dst->r32()); // The low word, the guest address
            if (o.size == 2 || o.size == 4 || o.size == 8) {
                a_.test(dst->r32(), Imm(o.size - 1));
                a_.jnz(fallback);
            }
            // The page's entry, at R15 + table + (page % entries) * 16, must name this page.
            const s32 table = o.sign ? rt_.store_table_offset : rt_.load_table_offset;
            a_.mov(x86::ecx, dst->r32());
            a_.shr(x86::ecx, Imm(rt_.page_bits));
            a_.mov(entry->r32(), x86::ecx);
            a_.and_(entry->r32(), Imm(rt_.page_entries - 1));
            a_.shl(*entry, Imm(4));
            a_.cmp(x86::dword_ptr(x86::r15, *entry, 0, table), x86::ecx);
            a_.jne(fallback);
            a_.mov(*entry, x86::qword_ptr(x86::r15, *entry, 0, table + 8));
            a_.and_(dst->r32(), Imm((1u << rt_.page_bits) - 1));
            a_.add(*dst, *entry);
            return settle(i);
        }
        case Op::LoadHost: {
            const auto dst = take(o.a, i);
            if (!dst) {
                return false;
            }
            switch (o.size) {
            case 8: a_.mov(*dst, x86::qword_ptr(*dst)); break;
            case 4:
                o.sign ? a_.movsxd(*dst, x86::dword_ptr(*dst))
                       : a_.mov(dst->r32(), x86::dword_ptr(*dst));
                break;
            case 2:
                o.sign ? a_.movsx(*dst, x86::word_ptr(*dst))
                       : a_.movzx(dst->r32(), x86::word_ptr(*dst));
                break;
            default:
                o.sign ? a_.movsx(*dst, x86::byte_ptr(*dst))
                       : a_.movzx(dst->r32(), x86::byte_ptr(*dst));
                break;
            }
            return settle(i);
        }
        case Op::StoreHost: {
            const auto at = in_reg(o.a);
            const auto value = at ? in_reg(o.b) : std::nullopt;
            if (!value) {
                return false;
            }
            switch (o.size) {
            case 8: a_.mov(x86::qword_ptr(*at), *value); break;
            case 4: a_.mov(x86::dword_ptr(*at), value->r32()); break;
            case 2: a_.mov(x86::word_ptr(*at), value->r16()); break;
            default: a_.mov(x86::byte_ptr(*at), value->r8()); break;
            }
            return true;
        }
        case Op::Copy16: {
            const auto from = in_reg(o.a);
            const auto to = from ? in_reg(o.b) : std::nullopt;
            if (!to) {
                return false;
            }
            for (const s32 half : {0, 8}) {
                a_.mov(x86::rcx, x86::qword_ptr(*from, half));
                a_.mov(x86::qword_ptr(*to, half), x86::rcx);
            }
            return true;
        }
        case Op::Call: {
            call(o, o.counted);
            if (o.size != 0) {
                // Nothing in the pool outlives a call, so RAX is free for the result.
                const auto r = static_cast<u32>(0);
                busy_[r] = true;
                homes_[i] = {Home::Kind::reg, r};
                return settle(i);
            }
            return true;
        }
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
                a_.j(x86::negateCond(*condition), on);
            } else {
                const auto condition = in_reg(o.b);
                if (!condition) {
                    return false;
                }
                a_.test(*condition, *condition);
                a_.jz(on);
            }
            store_pc_fixed(static_cast<u32>(o.imm));
            leave(false, o.counted);
            a_.bind(on);
            return true;
        }
        case Op::Stop:
            a_.xor_(x86::eax, x86::eax);
            a_.jmp(Imm(reinterpret_cast<std::uint64_t>(rt_.exit)));
            return true;
        }
        return false;
    }

    struct Group {
        Label fallback;
        Label done;
        u32 begin;
    };

    const std::vector<Operation>& ops_;
    const X64Runtime& rt_;
    CodeHolder& code_;
    x86::Assembler a_;
    Label stop_;
    bool stop_used_ = false;
    std::vector<u32> last_use_;
    std::vector<bool> spilled_;
    std::vector<bool> fused_;       // A compare its user makes
    std::vector<Value> fused_into_; // For a user, the compare it makes
    std::vector<Home> homes_;
    std::array<bool, pool.size()> busy_{};
    std::array<bool, spill_slots> slot_busy_{};
    std::vector<u32> temps_;
    std::vector<Group> groups_;
    u32 ended_begin_ = 0;
};

} // namespace

struct X64Backend::Buffers {
    CodeHolder code;
};

X64Backend::X64Backend() : buffers_{std::make_unique<Buffers>()} {}
X64Backend::~X64Backend() = default;

std::optional<X64Backend::Placed> X64Backend::compile(const Block& block, const X64Runtime& runtime,
                                                      std::span<u8> into) {
    return Compiler{block, runtime, buffers_->code, into.data()}.compile(into);
}

} // namespace ir
