#include "jit/ir_x64.h"
#include "jit/ir_allocator.h"

#include <asmjit/x86.h>

#include <algorithm>
#include <limits>
#include <stdexcept>

namespace ir {

namespace {

using namespace asmjit;
using x86::Gp;
using Vec = x86::Xmm;

bool fits_imm32(u64 value) {
    const auto s = static_cast<s64>(value);
    return s >= std::numeric_limits<s32>::min() && s <= std::numeric_limits<s32>::max();
}

// The pools' sizes, which the allocator's arrays need before the class is complete.
constexpr std::size_t gp_pool_size = 8;
constexpr std::size_t vec_pool_size = 14;

class Compiler : private Allocator<Compiler, x86::Gp, x86::Xmm, gp_pool_size, vec_pool_size> {
    friend class Allocator<Compiler, x86::Gp, x86::Xmm, gp_pool_size, vec_pool_size>;

public:
    Compiler(const Block& block, const Runtime& runtime, CodeHolder& code, const u8* at)
        : Allocator{block}, block_{block}, rt_{runtime}, code_{code} {
        code_.reset(ResetPolicy::kSoft);
        code_.init(Environment{Arch::kX64}, reinterpret_cast<std::uint64_t>(at));
        code_.attach(&a_);
        stop_ = a_.newLabel();
    }

    std::optional<Placed> compile(std::span<u8> into) {
        analyse(block_, true, false);
        a_.mov(x86::r14d, 0); // Nothing reported yet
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
        for (const Group& group : out_of_line_) {
            a_.bind(group.fallback);
            if (!fall_back(group)) {
                return std::nullopt;
            }
            a_.jmp(group.done);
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
        Placed placed{size, linked_entry};
        for (const Label& label : labels_) {
            placed.labels.push_back(code_.isLabelBound(label) ? code_.labelOffsetFromBase(label)
                                                              : Placed::no_label);
        }
        return placed;
    }

private:
    // The registers values live in. RCX is kept free for shift counts and addresses' pages, and
    // R12 and R13 for exits' targets.
    static constexpr std::array<x86::Gp, 8> pool{x86::rax, x86::rdx, x86::rsi, x86::rdi,
                                                 x86::r8,  x86::r9,  x86::r10, x86::r11};
    // Vectors' registers; XMM14 and XMM15 are kept free for working.
    static constexpr std::array<x86::Xmm, 14> vpool{
        x86::xmm0, x86::xmm1, x86::xmm2,  x86::xmm3,  x86::xmm4,  x86::xmm5,  x86::xmm6,
        x86::xmm7, x86::xmm8, x86::xmm9, x86::xmm10, x86::xmm11, x86::xmm12, x86::xmm13};

    // A constant address the code can reach relative to RIP, as it can data within 2 GB of it,
    // rather than moving the address into a register first.
    std::optional<x86::Mem> near_address(Value v, u32 size) const {
        if (!is_constant(v)) {
            return std::nullopt;
        }
        const auto distance =
            static_cast<s64>(constant_of(v) - code_.baseAddress());
        if (distance < -(s64{1} << 30) || distance > (s64{1} << 30)) {
            return std::nullopt;
        }
        return x86::ptr(constant_of(v), size);
    }

    // The memory at address value `v`, for `size` bytes: near, from a register plus a folded
    // displacement, or from the register holding it.
    std::optional<x86::Mem> memory_at(Value v, u32 size) {
        if (const auto near = near_address(v, size)) {
            return near;
        }
        if (folded_[v]) {
            const auto base = in_reg(ops_[v].a);
            if (!base) {
                return std::nullopt;
            }
            return x86::ptr(*base, static_cast<s32>(constant_of(ops_[v].b)), size);
        }
        const auto at = in_reg(v);
        if (!at) {
            return std::nullopt;
        }
        return x86::ptr(*at, 0, size);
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

    void move_constant(const Gp& dst, u64 value) {
        if (value <= 0xFFFFFFFF) {
            a_.mov(dst.r32(), Imm(static_cast<u32>(value)));
        } else if (fits_imm32(value)) {
            a_.mov(dst, Imm(static_cast<s64>(value)));
        } else {
            a_.movabs(dst, Imm(value));
        }
    }

    // The allocator's hooks.
    static x86::Gp gp(u32 index) { return pool[index]; }
    static x86::Xmm vec(u32 index) { return vpool[index]; }
    void copy(const x86::Gp& dst, const x86::Gp& src) { a_.mov(dst, src); }
    void copy(const x86::Xmm& dst, const x86::Xmm& src) { a_.movaps(dst, src); }
    void spill(const x86::Gp& reg, u32 slot) { a_.mov(slot_mem(slot), reg); }
    void reload(const x86::Gp& reg, u32 slot) { a_.mov(reg, slot_mem(slot)); }
    void spill(const x86::Xmm& reg, u32 slot) { a_.movdqu(vslot_mem(slot), reg); }
    void reload(const x86::Xmm& reg, u32 slot) { a_.movdqu(reg, vslot_mem(slot)); }
    static x86::Mem slot_mem(u32 slot) {
        return x86::qword_ptr(x86::rsp, static_cast<s32>(slot * 8));
    }
    static x86::Mem vslot_mem(u32 slot) {
        return x86::xmmword_ptr(x86::rsp, static_cast<s32>(spill_slots * 8 + slot * 16));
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
        if (rt_.pc_offset >= 0 && !store_pc(o)) {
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
        if (fused_[i] || folded_[i]) {
            return true; // Its user sets and tests the flags, or makes the address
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
                // The flags first, as taking c's register may give it to the result; what take()
                // moves after leaves them be.
                const auto chosen = in_reg(o.b);
                const auto condition = chosen ? flags_of(o.a) : std::nullopt;
                const auto dst = condition ? take(o.c, i, o.b != o.c) : std::nullopt;
                if (!dst) {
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
        case Op::Begin:
            groups_.push_back({a_.newLabel(), a_.newLabel(), i, {}});
            begin_group(i);
            return true;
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
            Group group = groups_.back();
            groups_.pop_back();
            ended_begin_ = group.begin;
            const auto kept = end_group(group.begin, i);
            if (!kept) {
                return false;
            }
            group.kept = *kept;
            if (ops_[group.begin].a == none) {
                // Its call needs nothing in a register, so it goes after the block, out of the way.
                a_.bind(group.done);
                out_of_line_.push_back(group);
                return true;
            }
            a_.jmp(group.done);
            a_.bind(group.fallback);
            if (!fall_back(group)) {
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
            const bool direct = near_address(o.a, o.size) || folded_[o.a];
            const auto dst = direct ? result(i) : take(o.a, i);
            const auto at = dst ? (direct ? memory_at(o.a, o.size)
                                          : std::optional<x86::Mem>{x86::ptr(*dst, 0, o.size)})
                                : std::nullopt;
            if (!at) {
                return false;
            }
            const x86::Mem from = *at;
            switch (o.size) {
            case 8: a_.mov(*dst, from); break;
            case 4: o.sign ? a_.movsxd(*dst, from) : a_.mov(dst->r32(), from); break;
            case 2: o.sign ? a_.movsx(*dst, from) : a_.movzx(dst->r32(), from); break;
            default: o.sign ? a_.movsx(*dst, from) : a_.movzx(dst->r32(), from); break;
            }
            return settle(i);
        }
        case Op::StoreHost: {
            const auto at = memory_at(o.a, o.size);
            const auto value = at ? in_reg(o.b) : std::nullopt;
            if (!value) {
                return false;
            }
            const x86::Mem to = *at;
            switch (o.size) {
            case 8: a_.mov(to, *value); break;
            case 4: a_.mov(to, value->r32()); break;
            case 2: a_.mov(to, value->r16()); break;
            default: a_.mov(to, value->r8()); break;
            }
            return true;
        }
        case Op::Copy16: {
            const auto from = memory_at(o.a, 16);
            const auto to = from ? memory_at(o.b, 16) : std::nullopt;
            if (!to) {
                return false;
            }
            a_.movdqu(x86::xmm15, *from);
            a_.movdqu(*to, x86::xmm15);
            return true;
        }
        case Op::Call: {
            call(o, o.counted);
            if (o.size != 0) {
                // Nothing in the pool outlives a call, so RAX is free for the result.
                result_in(i, 0);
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
        case Op::Return: {
            const auto value = in_reg(o.a);
            if (!value) {
                return false;
            }
            a_.mov(x86::rax, *value);
            a_.jmp(Imm(reinterpret_cast<std::uint64_t>(rt_.exit)));
            return true;
        }
        case Op::Repeat: {
            const auto again = in_reg(o.a);
            if (!again) {
                return false;
            }
            a_.test(*again, *again);
            a_.jnz(top_);
            return true;
        }
        case Op::JumpIf: {
            const auto taken = in_reg(o.a);
            const auto code = taken ? in_reg(o.b) : std::nullopt;
            if (!code) {
                return false;
            }
            const Label on = a_.newLabel();
            a_.test(*taken, *taken);
            a_.jz(on);
            a_.jmp(*code);
            a_.bind(on);
            return true;
        }
        case Op::Label:
            // A value held here would be wrong on the ways that branch in.
            if (!nothing_held()) {
                return false;
            }
            a_.bind(label(o.imm));
            return true;
        case Op::Branch: {
            if (o.a == none) {
                a_.jmp(label(o.imm));
                return true;
            }
            const auto taken = in_reg(o.a);
            if (!taken) {
                return false;
            }
            a_.test(*taken, *taken);
            a_.jnz(label(o.imm));
            return true;
        }
        default: return vector(i, o);
        }
        return false;
    }

    // A two-operand vector operation, into a register holding a.
    template <typename Emit> bool vbinary(u32 i, const Operation& o, Emit emit) {
        const auto dst = vtake(o.a, i);
        const auto b = dst ? in_vreg(o.b) : std::nullopt;
        if (!b) {
            return false;
        }
        emit(*dst, *b);
        return settle(i);
    }

    bool vector(u32 i, const Operation& o) {
        switch (o.op) {
        case Op::VLoad: {
            const auto dst = vresult(i);
            if (!dst) {
                return false;
            }
            a_.movdqu(*dst, x86::xmmword_ptr(x86::rbx, static_cast<s32>(o.imm)));
            return settle(i);
        }
        case Op::VStore: {
            const auto value = in_vreg(o.a);
            if (!value) {
                return false;
            }
            a_.movdqu(x86::xmmword_ptr(x86::rbx, static_cast<s32>(o.imm)), *value);
            return true;
        }
        case Op::VLoadHost: {
            const auto at = memory_at(o.a, 16);
            const auto dst = at ? vresult(i) : std::nullopt;
            if (!dst) {
                return false;
            }
            a_.movdqu(*dst, *at);
            return settle(i);
        }
        case Op::VStoreHost: {
            const auto at = memory_at(o.a, 16);
            const auto value = at ? in_vreg(o.b) : std::nullopt;
            if (!value) {
                return false;
            }
            a_.movdqu(*at, *value);
            return true;
        }
        case Op::VSplat: {
            const auto value = in_reg(o.a);
            const auto dst = value ? vresult(i) : std::nullopt;
            if (!dst) {
                return false;
            }
            a_.movd(*dst, value->r32());
            a_.pshufd(*dst, *dst, Imm(0));
            return settle(i);
        }
        case Op::VShuffle: {
            const auto from = in_vreg(o.a);
            const auto dst = from ? vresult(i) : std::nullopt;
            if (!dst) {
                return false;
            }
            a_.pshufd(*dst, *from, Imm(o.imm & 0xFF));
            return settle(i);
        }
        case Op::VAnd: return vbinary(i, o, [&](const Vec& d, const Vec& b) { a_.pand(d, b); });
        case Op::VOr: return vbinary(i, o, [&](const Vec& d, const Vec& b) { a_.por(d, b); });
        case Op::VXor: return vbinary(i, o, [&](const Vec& d, const Vec& b) { a_.pxor(d, b); });
        case Op::VAndNot: {
            // PANDN inverts its destination: ~b & a.
            const auto a = in_vreg(o.a);
            const auto b = a ? in_vreg(o.b) : std::nullopt;
            const auto dst = b ? vresult(i) : std::nullopt;
            if (!dst) {
                return false;
            }
            a_.movaps(*dst, *b);
            a_.pandn(*dst, *a);
            return settle(i);
        }
        case Op::VAddF: return vbinary(i, o, [&](const Vec& d, const Vec& b) { a_.addps(d, b); });
        case Op::VSubF: return vbinary(i, o, [&](const Vec& d, const Vec& b) { a_.subps(d, b); });
        case Op::VMulF: return vbinary(i, o, [&](const Vec& d, const Vec& b) { a_.mulps(d, b); });
        case Op::VEqF:
            return vbinary(i, o, [&](const Vec& d, const Vec& b) { a_.cmpps(d, b, Imm(0)); });
        case Op::VNeF:
            return vbinary(i, o, [&](const Vec& d, const Vec& b) { a_.cmpps(d, b, Imm(4)); });
        case Op::VEq32:
            return vbinary(i, o, [&](const Vec& d, const Vec& b) { a_.pcmpeqd(d, b); });
        case Op::VGt32:
            return vbinary(i, o, [&](const Vec& d, const Vec& b) { a_.pcmpgtd(d, b); });
        case Op::VSub32: return vbinary(i, o, [&](const Vec& d, const Vec& b) { a_.psubd(d, b); });
        case Op::VNarrow:
            return vbinary(i, o, [&](const Vec& d, const Vec& b) { a_.packssdw(d, b); });
        case Op::VMaskNibbles: {
            const auto a = in_vreg(o.a);
            const auto b = a ? in_vreg(o.b) : std::nullopt;
            const auto dst = b ? result(i) : std::nullopt;
            if (!dst) {
                return false;
            }
            // Each four 16-bit lanes reversed, so that PMOVMSKB gives each X as 8.
            a_.pshuflw(x86::xmm15, *a, Imm(0x1B));
            a_.pshufhw(x86::xmm15, x86::xmm15, Imm(0x1B));
            a_.pshuflw(x86::xmm14, *b, Imm(0x1B));
            a_.pshufhw(x86::xmm14, x86::xmm14, Imm(0x1B));
            a_.packsswb(x86::xmm15, x86::xmm14);
            a_.pmovmskb(dst->r32(), x86::xmm15);
            return settle(i);
        }
        case Op::VSar32: {
            const auto dst = vtake(o.a, i);
            if (!dst) {
                return false;
            }
            a_.psrad(*dst, Imm(o.imm & 31));
            return settle(i);
        }
        case Op::VToInt: {
            // CVTTPS2DQ gives 0x80000000 for any lane out of range; a positive one becomes the
            // largest integer.
            const auto from = in_vreg(o.a);
            const auto dst = from ? vresult(i) : std::nullopt;
            if (!dst) {
                return false;
            }
            a_.cvttps2dq(*dst, *from);
            a_.pcmpeqd(x86::xmm15, x86::xmm15);
            a_.pslld(x86::xmm15, Imm(31));
            a_.pcmpeqd(x86::xmm15, *dst); // Out of range
            a_.movaps(x86::xmm14, *from);
            a_.psrad(x86::xmm14, Imm(31)); // Negative
            a_.pandn(x86::xmm14, x86::xmm15);
            a_.pxor(*dst, x86::xmm14);
            return settle(i);
        }
        case Op::VFromInt: {
            const auto from = in_vreg(o.a);
            const auto dst = from ? vresult(i) : std::nullopt;
            if (!dst) {
                return false;
            }
            a_.cvtdq2ps(*dst, *from);
            return settle(i);
        }
        case Op::VMask: {
            const auto from = in_vreg(o.a);
            const auto dst = from ? result(i) : std::nullopt;
            if (!dst) {
                return false;
            }
            // With the lanes reversed, MOVMSKPS gives X as 8.
            a_.pshufd(x86::xmm15, *from, Imm(0x1B));
            a_.movmskps(dst->r32(), x86::xmm15);
            return settle(i);
        }
        default: return false;
        }
    }

    struct Group {
        Label fallback;
        Label done;
        u32 begin;
        std::vector<Kept> kept;
    };

    // A group's fallback: its call, with what lives past the group kept round it.
    bool fall_back(const Group& group) {
        keep(group.kept);
        if (!call_out(ops_[group.begin])) {
            return false;
        }
        restore(group.kept);
        return true;
    }

    const Block& block_;
    const Runtime& rt_;
    CodeHolder& code_;
    x86::Assembler a_;
    Label stop_;
    Label top_; // The first operation, where a Repeat goes
    std::vector<Label> labels_; // By name, made when first named
    Label label(u64 name) {
        while (labels_.size() <= name) {
            labels_.push_back(a_.newLabel());
        }
        return labels_[name];
    }
    bool stop_used_ = false;
    std::vector<Group> groups_;
    std::vector<Group> out_of_line_; // Fallbacks after the block
};

} // namespace

struct X64Backend::Buffers {
    CodeHolder code;
};

X64Backend::X64Backend() : buffers_{std::make_unique<Buffers>()} {}
X64Backend::~X64Backend() = default;

Routines assemble_function_routines_x64(std::span<u8> into) {
    CodeHolder code;
    code.init(Environment{Arch::kX64}, reinterpret_cast<std::uint64_t>(into.data()));
    x86::Assembler a{&code};
    Routines at{};
    at.enter = a.offset();
    for (const Gp& saved : {x86::rbx, x86::rbp, x86::r12, x86::r13, x86::r14, x86::r15}) {
        a.push(saved);
    }
    a.sub(x86::rsp, Imm(8 + frame_bytes)); // Calls from blocks stay 16-byte aligned
    a.mov(x86::rbx, x86::rdi);
    a.mov(x86::rbp, x86::rsi);
    a.mov(x86::r15, x86::rcx); // The fast-page tables, for a guest that has them
    a.jmp(x86::rdx);
    at.exit = a.offset();
    a.add(x86::rsp, Imm(8 + frame_bytes));
    for (const Gp& saved : {x86::r15, x86::r14, x86::r13, x86::r12, x86::rbp, x86::rbx}) {
        a.pop(saved);
    }
    a.ret();
    if (code.flatten() != kErrorOk || code.codeSize() > into.size()) {
        throw std::runtime_error{"AsmJit couldn't assemble the function routines"};
    }
    code.copyFlattenedData(into.data(), code.codeSize());
    at.size = code.codeSize();
    return at;
}

std::optional<Placed> X64Backend::compile(const Block& block, const Runtime& runtime,
                                                      std::span<u8> into) {
    return Compiler{block, runtime, buffers_->code, into.data()}.compile(into);
}

} // namespace ir
