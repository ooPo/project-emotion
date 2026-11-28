#pragma once

#include "common/types.h"
#include "jit/ir.h"
#include "jit/ir_liveness.h"
#include "jit/ir_x64.h"

#include <algorithm>
#include <array>
#include <optional>
#include <vector>

// The registers a back end gives a block's values (docs/jit-ir.md), which the x86-64 and AArch64
// back ends share: where each value lives, what's free, which value gives up its register when
// none is, and what goes to a slot to outlive a call. A back end derives from it, naming its
// registers and how to move, spill and reload them:
//
//   Gp gp(u32 index), Vec vec(u32 index): the pools' registers;
//   void copy(const Gp&, const Gp&), void copy(const Vec&, const Vec&): dst, src;
//   void move_constant(const Gp&, u64);
//   void spill(const Gp&, u32 slot), void reload(const Gp&, u32 slot), and the same for Vec,
//   from and to the frame's eight- and sixteen-byte slots.
namespace ir {

template <class Derived, class Gp, class Vec, std::size_t gp_count, std::size_t vec_count>
class Allocator {
protected:
    // Where a value is: in a register, in a slot, a constant not yet in either, or nowhere. A
    // vector's register and slot are of its own kinds.
    struct Home {
        enum class Kind : u8 { nowhere, reg, slot, constant, vreg, vslot } kind = Kind::nowhere;
        u32 index = 0; // Of the register in its pool, or of the slot
    };

    explicit Allocator(const Block& block) : ops_{block.operations} {}

    // With `fold_addresses`, for a back end that makes an Add of a constant part of the access
    // using it (Liveness::folded).
    void analyse(const Block& block, bool fold_addresses, bool ends_are_calls = true) {
        Liveness l = ir::analyse(block, fold_addresses, ends_are_calls);
        last_use_ = std::move(l.last_use);
        spilled_ = std::move(l.spilled);
        fused_ = std::move(l.fused);
        fused_into_ = std::move(l.fused_into);
        folded_ = std::move(l.folded);
        homes_.assign(ops_.size(), {});
    }

    bool is_constant(Value v) const { return ops_[v].op == Op::Const; }
    u64 constant_of(Value v) const { return ops_[v].imm; }

    // Whether nothing is in a register or a slot, as at a label.
    bool nothing_held() const {
        const auto none_of = [](const auto& busy) {
            return std::ranges::none_of(busy, [](bool b) { return b; });
        };
        return none_of(busy_) && none_of(slot_busy_) && none_of(vbusy_) && none_of(vslot_busy_);
    }

    // Frees what op `i` last used, and its own result if nothing uses it.
    void release(u32 i) {
        const Operation& o = ops_[i];
        const auto free = [&](Value v) {
            switch (homes_[v].kind) {
            case Home::Kind::reg: busy_[homes_[v].index] = false; break;
            case Home::Kind::slot: slot_busy_[homes_[v].index] = false; break;
            case Home::Kind::vreg: vbusy_[homes_[v].index] = false; break;
            case Home::Kind::vslot: vslot_busy_[homes_[v].index] = false; break;
            default: return;
            }
            homes_[v].kind = Home::Kind::nowhere;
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
        for (const Value v : {o.a, o.b}) {
            if (v != none && folded_[v] && last_use_[ops_[v].a] <= i) {
                free(ops_[v].a);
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

    // Whether the current operation reads `v`: itself, through the compare fused into it or an
    // address folded into it, or, at a group's end, as the PC its fallback stores.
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
        for (const Value address : {o.a, o.b}) {
            if (address != none && folded_[address] && ops_[address].a == v) {
                return true;
            }
        }
        return o.op == Op::End && ops_[ended_begin_].a == v; // Set before the fallback's call
    }

    // A free register, or, with none free, one that a value the current operation doesn't use
    // gives up for a slot.
    std::optional<u32> free_register() {
        for (u32 r = 0; r < gp_count; ++r) {
            if (!busy_[r]) {
                busy_[r] = true;
                return r;
            }
        }
        for (u32 v = 0; v < current_; ++v) {
            if (homes_[v].kind != Home::Kind::reg || used_now(v) || pinned(v)) {
                continue;
            }
            const auto slot = free_slot();
            if (!slot) {
                return std::nullopt;
            }
            const u32 r = homes_[v].index;
            host().spill(host().gp(r), *slot);
            homes_[v] = {Home::Kind::slot, *slot};
            return r;
        }
        return std::nullopt;
    }
    std::optional<u32> free_vregister() {
        for (u32 r = 0; r < vec_count; ++r) {
            if (!vbusy_[r]) {
                vbusy_[r] = true;
                return r;
            }
        }
        for (u32 v = 0; v < current_; ++v) {
            if (homes_[v].kind != Home::Kind::vreg || used_now(v) || pinned(v)) {
                continue;
            }
            const auto slot = free_vslot();
            if (!slot) {
                return std::nullopt;
            }
            const u32 r = homes_[v].index;
            host().spill(host().vec(r), *slot);
            homes_[v] = {Home::Kind::vslot, *slot};
            return r;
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
    std::optional<u32> free_vslot() {
        for (u32 s = 0; s < vector_slots; ++s) {
            if (!vslot_busy_[s]) {
                vslot_busy_[s] = true;
                return s;
            }
        }
        return std::nullopt;
    }

    // A group's fallback is a call, which leaves no caller-saved register as it was, but it's
    // rarely taken, so what lives past the group stays in its registers, and the fallback alone
    // keeps them round its call (liveness, ends_are_calls). Inside the group those values aren't
    // given up to others, so both ways reach its end with them in the same places.
    // Before it, on the way both take, enough registers are freed for what's inside it, as
    // other values give theirs up for slots.
    static constexpr u32 group_registers = 5;
    static constexpr u32 group_vregisters = 4;
    void begin_group(u32 begin) {
        const auto free_count = [](const auto& busy) {
            return static_cast<u32>(std::ranges::count(busy, false));
        };
        while (free_count(busy_) < group_registers && evict(false)) {
        }
        while (free_count(vbusy_) < group_vregisters && evict(true)) {
        }
        u32 end = begin + 1;
        while (end < ops_.size() && ops_[end].op != Op::End) {
            ++end; // Groups don't nest
        }
        pinned_before_ = begin;
        pinned_after_ = end;
    }
    // A register the fallback keeps round its call, and the slot it's kept in.
    struct Kept {
        bool vector;
        u32 reg;
        u32 slot;
    };
    // At the group's end, op `end`: what the fallback keeps, in slots free now, which nothing
    // else uses on its way; none if there aren't enough.
    std::optional<std::vector<Kept>> end_group(u32 begin, u32 end) {
        pinned_before_ = 0;
        pinned_after_ = 0;
        std::vector<Kept> kept;
        std::array<bool, spill_slots> taken{};
        std::array<bool, vector_slots> vtaken{};
        for (u32 v = 0; v < begin; ++v) {
            const bool vector = homes_[v].kind == Home::Kind::vreg;
            if (last_use_[v] <= end || (!vector && homes_[v].kind != Home::Kind::reg)) {
                continue;
            }
            std::optional<u32> slot;
            for (u32 s = 0; s < (vector ? vector_slots : spill_slots) && !slot; ++s) {
                const bool free =
                    vector ? !vslot_busy_[s] && !vtaken[s] : !slot_busy_[s] && !taken[s];
                if (free) {
                    slot = s;
                }
            }
            if (!slot) {
                return std::nullopt;
            }
            (vector ? vtaken[*slot] : taken[*slot]) = true;
            kept.push_back({vector, homes_[v].index, *slot});
        }
        return kept;
    }
    // Around the fallback's call.
    void keep(const std::vector<Kept>& kept) {
        for (const Kept& k : kept) {
            k.vector ? host().spill(host().vec(k.reg), k.slot)
                     : host().spill(host().gp(k.reg), k.slot);
        }
    }
    void restore(const std::vector<Kept>& kept) {
        for (const Kept& k : kept) {
            k.vector ? host().reload(host().vec(k.reg), k.slot)
                     : host().reload(host().gp(k.reg), k.slot);
        }
    }

    // The first value in a register of the kind, that the current operation doesn't use, given a
    // slot instead. Returns false if none can be.
    bool evict(bool vector) {
        const auto kind = vector ? Home::Kind::vreg : Home::Kind::reg;
        for (u32 v = 0; v < current_; ++v) {
            if (homes_[v].kind != kind || used_now(v)) {
                continue;
            }
            const auto slot = vector ? free_vslot() : free_slot();
            if (!slot) {
                return false;
            }
            const u32 r = homes_[v].index;
            if (vector) {
                host().spill(host().vec(r), *slot);
                vbusy_[r] = false;
                homes_[v] = {Home::Kind::vslot, *slot};
            } else {
                host().spill(host().gp(r), *slot);
                busy_[r] = false;
                homes_[v] = {Home::Kind::slot, *slot};
            }
            return true;
        }
        return false;
    }

    // A register for this operation alone.
    std::optional<Gp> temp() {
        const auto r = free_register();
        if (!r) {
            return std::nullopt;
        }
        temps_.push_back(*r);
        return host().gp(*r);
    }
    std::optional<Vec> vtemp() {
        const auto r = free_vregister();
        if (!r) {
            return std::nullopt;
        }
        vtemps_.push_back(*r);
        return host().vec(*r);
    }

    // The value in a register, loading it into one for this operation from a slot or as a
    // constant if it isn't in one.
    std::optional<Gp> in_reg(Value v) {
        if (homes_[v].kind == Home::Kind::reg) {
            return host().gp(homes_[v].index);
        }
        const auto t = temp();
        if (t) {
            load_into(*t, v);
        }
        return t;
    }
    std::optional<Vec> in_vreg(Value v) {
        if (homes_[v].kind == Home::Kind::vreg) {
            return host().vec(homes_[v].index);
        }
        const auto t = vtemp();
        if (t) {
            host().reload(*t, homes_[v].index);
        }
        return t;
    }

    // A fresh register for result `i`.
    std::optional<Gp> result(u32 i) {
        const auto r = free_register();
        if (!r) {
            return std::nullopt;
        }
        homes_[i] = {Home::Kind::reg, *r};
        return host().gp(*r);
    }
    std::optional<Vec> vresult(u32 i) {
        const auto r = free_vregister();
        if (!r) {
            return std::nullopt;
        }
        homes_[i] = {Home::Kind::vreg, *r};
        return host().vec(*r);
    }

    // `v`'s register, handed to result `i`, if this is v's last use and its only one here.
    // `before_flags` is for a user whose fused compare reads `v` before the result is written,
    // as a select's does once it has set the flags, so that it may still take v's register.
    std::optional<Gp> steal(Value v, u32 i, bool before_flags = false) {
        if (homes_[v].kind != Home::Kind::reg || last_use_[v] != i ||
            uses_in(v, i, before_flags) != 1) {
            return std::nullopt;
        }
        const u32 r = homes_[v].index;
        homes_[v].kind = Home::Kind::nowhere;
        homes_[i] = {Home::Kind::reg, r};
        return host().gp(r);
    }
    std::optional<Vec> vsteal(Value v, u32 i) {
        if (homes_[v].kind != Home::Kind::vreg || last_use_[v] != i || uses_in(v, i, true) != 1) {
            return std::nullopt;
        }
        const u32 r = homes_[v].index;
        homes_[v].kind = Home::Kind::nowhere;
        homes_[i] = {Home::Kind::vreg, r};
        return host().vec(r);
    }

    // A register holding `v` that result `i` may overwrite, as two-operand instructions want:
    // v's own if it can be stolen, or a fresh one with a copy.
    std::optional<Gp> take(Value v, u32 i, bool before_flags = false) {
        if (const auto r = steal(v, i, before_flags)) {
            return r;
        }
        const auto dst = result(i);
        if (dst) {
            load_into(*dst, v);
        }
        return dst;
    }
    std::optional<Vec> vtake(Value v, u32 i) {
        if (const auto r = vsteal(v, i)) {
            return r;
        }
        const auto dst = vresult(i);
        if (dst) {
            if (homes_[v].kind == Home::Kind::vreg) {
                host().copy(*dst, host().vec(homes_[v].index));
            } else {
                host().reload(*dst, homes_[v].index);
            }
        }
        return dst;
    }

    // Once result `i` is made: a value that outlives a call goes to a slot.
    bool settle(u32 i) {
        if (!spilled_[i]) {
            return true;
        }
        if (homes_[i].kind == Home::Kind::vreg) {
            const auto slot = free_vslot();
            if (!slot) {
                return false;
            }
            host().spill(host().vec(homes_[i].index), *slot);
            vbusy_[homes_[i].index] = false;
            homes_[i] = {Home::Kind::vslot, *slot};
        } else if (homes_[i].kind == Home::Kind::reg) {
            const auto slot = free_slot();
            if (!slot) {
                return false;
            }
            host().spill(host().gp(homes_[i].index), *slot);
            busy_[homes_[i].index] = false;
            homes_[i] = {Home::Kind::slot, *slot};
        }
        return true;
    }

    // A call's result in the pool's register `r`, which nothing else holds across a call.
    void result_in(u32 i, u32 r) {
        busy_[r] = true;
        homes_[i] = {Home::Kind::reg, r};
    }

    // Inside a group (begin_group()): made before it, and used after its end.
    bool pinned(Value v) const { return v < pinned_before_ && last_use_[v] > pinned_after_; }
    u32 pinned_before_ = 0;
    u32 pinned_after_ = 0;

    const std::vector<Operation>& ops_;
    std::vector<u32> last_use_;
    std::vector<bool> spilled_;
    std::vector<bool> fused_;       // A compare its user makes
    std::vector<Value> fused_into_; // For a user, the compare it makes
    std::vector<bool> folded_;      // An address a memory access makes itself
    std::vector<Home> homes_;
    u32 current_ = 0;     // The operation being emitted
    u32 ended_begin_ = 0; // The group the last End closed

private:
    Derived& host() { return static_cast<Derived&>(*this); }

    // A copy of `v` from wherever it is into `dst`.
    void load_into(const Gp& dst, Value v) {
        if (homes_[v].kind == Home::Kind::reg) {
            host().copy(dst, host().gp(homes_[v].index));
        } else if (is_constant(v)) {
            host().move_constant(dst, constant_of(v));
        } else {
            host().reload(dst, homes_[v].index);
        }
    }

    int uses_in(Value v, u32 i, bool before_flags) const {
        const Operation& o = ops_[i];
        int uses = (o.a == v) + (o.b == v) + (o.c == v);
        if (fused_into_[i] != none && !before_flags) {
            const Operation& test = ops_[fused_into_[i]];
            uses += (test.a == v) + (test.b == v);
        }
        return uses;
    }

    std::array<bool, gp_count> busy_{};
    std::array<bool, spill_slots> slot_busy_{};
    std::vector<u32> temps_;
    std::array<bool, vec_count> vbusy_{};
    std::array<bool, vector_slots> vslot_busy_{};
    std::vector<u32> vtemps_;
};

} // namespace ir
