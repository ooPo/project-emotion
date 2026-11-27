#include "jit/ir_liveness.h"

#include <algorithm>
#include <limits>

namespace ir {

bool is_compare(Op op) {
    return op == Op::Lt || op == Op::Ltu || op == Op::Gtu || op == Op::Eq || op == Op::Ne ||
           op == Op::Ge || op == Op::Overflow32;
}

Liveness analyse(const Block& block, bool fold_addresses, bool ends_are_calls) {
    const std::vector<Operation>& ops = block.operations;
    const auto count = static_cast<u32>(ops.size());
    Liveness l;
    l.last_use.resize(count);
    for (u32 v = 0; v < count; ++v) {
        l.last_use[v] = v; // Unused, it's free as soon as it's made
    }
    std::vector<u32> calls;
    std::vector<u32> begins;
    for (u32 i = 0; i < count; ++i) {
        const Operation& o = ops[i];
        for (const Value v : {o.a, o.b, o.c}) {
            if (v != none) {
                l.last_use[v] = std::max(l.last_use[v], i);
            }
        }
        if (o.op == Op::Begin) {
            begins.push_back(i);
        }
        if (o.op == Op::End) {
            // The fallback, at the group's end, stores the PC the group began with.
            const Operation& begin = ops[begins.back()];
            if (begin.a != none) {
                l.last_use[begin.a] = std::max(l.last_use[begin.a], i);
            }
            begins.pop_back();
            if (ends_are_calls) {
                calls.push_back(i);
            }
        }
        if (o.op == Op::Interpret || o.op == Op::Call) {
            calls.push_back(i);
        }
    }

    l.fused.assign(count, false);
    l.fused_into.assign(count, none);
    for (u32 i = 0; i < count; ++i) {
        if (!is_compare(ops[i].op)) {
            continue;
        }
        u32 j = i + 1;
        while (j < count && ops[j].op == Op::Const) {
            ++j;
        }
        if (j >= count || l.last_use[i] != j) {
            continue;
        }
        const Operation& user = ops[j];
        const bool tests = (user.op == Op::Guard && user.a == i) ||
                           (user.op == Op::ExitIf && user.b == i) ||
                           (user.op == Op::Select && user.a == i && user.b != i && user.c != i);
        if (tests) {
            l.fused[i] = true;
            l.fused_into[j] = i;
            for (const Value v : {ops[i].a, ops[i].b}) {
                l.last_use[v] = std::max(l.last_use[v], j);
            }
        }
    }

    l.folded.assign(count, false);
    if (fold_addresses) {
        for (u32 i = 0; i < count; ++i) {
            const Operation& user = ops[i];
            const bool accesses = user.op == Op::LoadHost || user.op == Op::StoreHost ||
                                  user.op == Op::VLoadHost || user.op == Op::VStoreHost ||
                                  user.op == Op::Copy16;
            if (!accesses) {
                continue;
            }
            for (const Value address : {user.a, user.op == Op::Copy16 ? user.b : none}) {
                if (address == none || l.last_use[address] != i ||
                    (user.a == address) + (user.b == address) != 1) {
                    continue;
                }
                const Operation& sum = ops[address];
                if (sum.op != Op::Add || ops[sum.b].op != Op::Const ||
                    ops[sum.a].op == Op::Const) {
                    continue;
                }
                const auto displacement = static_cast<s64>(ops[sum.b].imm);
                if (displacement < -(s64{1} << 31) || displacement >= (s64{1} << 31)) {
                    continue;
                }
                l.folded[address] = true;
                l.last_use[sum.a] = std::max(l.last_use[sum.a], i);
            }
        }
    }

    // A value outlives a call if the first call after it comes before its last use.
    l.spilled.assign(count, false);
    u32 next_call = std::numeric_limits<u32>::max();
    auto call = calls.rbegin();
    for (u32 v = count; v-- > 0;) {
        while (call != calls.rend() && *call > v) {
            next_call = *call;
            ++call;
        }
        l.spilled[v] = next_call < l.last_use[v];
    }
    return l;
}

} // namespace ir
