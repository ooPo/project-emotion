#include "jit/ir_passes.h"

#include <algorithm>
#include <vector>

namespace ir {

namespace {

bool overlap(u64 a, u32 a_size, u64 b, u32 b_size) {
    return a < b + b_size && b < a + a_size;
}

// May change the state, on some way through: the interpreter, a call, a group's end, after which
// its fallback may have run, and a copy to or from the state.
bool changes_state(Op op) {
    return op == Op::Interpret || op == Op::Call || op == Op::End || op == Op::Copy16;
}

// May read the state, besides a load: anything that changes it, as above, and anything that may
// leave the block or go to a fallback.
bool reads_state(Op op) {
    return changes_state(op) || op == Op::Guard || op == Op::HostAddr || op == Op::ExitIf ||
           op == Op::Exit || op == Op::Stop || op == Op::StateAddr;
}

// Neither changes nor reads anything but its operands.
bool pure(Op op) {
    switch (op) {
    case Op::Const:
    case Op::Load:
    case Op::Add:
    case Op::Sub:
    case Op::And:
    case Op::Or:
    case Op::Xor:
    case Op::Not:
    case Op::Shl:
    case Op::Shr:
    case Op::Sar:
    case Op::Add32:
    case Op::Sub32:
    case Op::Shl32:
    case Op::Shr32:
    case Op::Sar32:
    case Op::Sext32:
    case Op::Zext32:
    case Op::Mul:
    case Op::Lt:
    case Op::Ltu:
    case Op::Gtu:
    case Op::Eq:
    case Op::Ne:
    case Op::Ge:
    case Op::Select:
    case Op::Overflow32:
    case Op::Unreported: return true;
    default: return false;
    }
}

void remap(Operation& o, const std::vector<Value>& map) {
    for (Value* v : {&o.a, &o.b, &o.c}) {
        if (*v != none) {
            *v = map[*v];
        }
    }
    for (std::size_t n = 0; n < o.call_args.size(); ++n) {
        if (o.call_args[n].kind == Arg::Kind::value) {
            o.call_args[n].constant = map[o.call_args[n].constant];
        }
    }
}

// Loads the state already has a value for use it.
Block forward(const Block& in) {
    struct Known {
        u64 offset;
        u32 size;
        Value value; // Its low `size` bytes are the state's there
    };
    std::vector<Known> known;
    Block out;
    out.operations.reserve(in.operations.size());
    std::vector<Value> map(in.operations.size(), none);

    for (u32 i = 0; i < in.operations.size(); ++i) {
        Operation o = in.operations[i];
        remap(o, map);
        if (o.op == Op::Load && (o.size == 4 || o.size == 8)) {
            const auto found = std::ranges::find_if(known, [&](const Known& k) {
                return k.offset == o.imm && k.size >= o.size;
            });
            if (found != known.end()) {
                if (o.size == 8) {
                    map[i] = found->value;
                } else {
                    Operation extend{.op = o.sign ? Op::Sext32 : Op::Zext32, .a = found->value};
                    extend.counted = o.counted;
                    map[i] = out.add(extend);
                }
                continue;
            }
        }
        map[i] = out.add(o);
        if (o.op == Op::Load) {
            if (o.size == 4 || o.size == 8) {
                known.push_back({o.imm, o.size, map[i]});
            }
        } else if (o.op == Op::Store) {
            std::erase_if(known, [&](const Known& k) { return overlap(k.offset, k.size, o.imm, o.size); });
            if (o.size == 4 || o.size == 8) {
                known.push_back({o.imm, o.size, o.a});
            }
        } else if (changes_state(o.op)) {
            known.clear();
        }
    }
    return out;
}

// Drops stores a later one overwrites before anything may read the state, and then what's pure
// and unused.
Block drop_unneeded(const Block& in) {
    const auto count = static_cast<u32>(in.operations.size());
    std::vector<bool> dropped(count, false);

    struct Covered {
        u64 offset;
        u32 size;
    };
    std::vector<Covered> later; // Stores after this point that nothing reads before
    for (u32 i = count; i-- > 0;) {
        const Operation& o = in.operations[i];
        if (o.op == Op::Store) {
            const bool covered = std::ranges::any_of(later, [&](const Covered& c) {
                return c.offset <= o.imm && o.imm + o.size <= c.offset + c.size;
            });
            if (covered) {
                dropped[i] = true;
            } else {
                later.push_back({o.imm, o.size});
            }
        } else if (o.op == Op::Load) {
            std::erase_if(later, [&](const Covered& c) { return overlap(c.offset, c.size, o.imm, o.size); });
        } else if (reads_state(o.op)) {
            later.clear();
        }
    }

    // What's pure and has no use left.
    std::vector<u32> uses(count, 0);
    for (u32 i = 0; i < count; ++i) {
        if (dropped[i]) {
            continue;
        }
        const Operation& o = in.operations[i];
        for (const Value v : {o.a, o.b, o.c}) {
            if (v != none) {
                ++uses[v];
            }
        }
        for (std::size_t n = 0; n < o.call_args.size(); ++n) {
            if (o.call_args[n].kind == Arg::Kind::value) {
                ++uses[o.call_args[n].constant];
            }
        }
    }
    for (u32 i = count; i-- > 0;) {
        const Operation& o = in.operations[i];
        if (!dropped[i] && pure(o.op) && uses[i] == 0) {
            dropped[i] = true;
            for (const Value v : {o.a, o.b, o.c}) {
                if (v != none) {
                    --uses[v];
                }
            }
        }
    }

    Block out;
    out.operations.reserve(count);
    std::vector<Value> map(count, none);
    for (u32 i = 0; i < count; ++i) {
        if (dropped[i]) {
            continue;
        }
        Operation o = in.operations[i];
        remap(o, map);
        map[i] = out.add(o);
    }
    return out;
}

} // namespace

Block keep_state_in_values(const Block& block) {
    return drop_unneeded(forward(block));
}

} // namespace ir
