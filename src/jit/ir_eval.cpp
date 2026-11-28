#include "jit/ir_eval.h"

#include <array>
#include <bit>
#include <cstring>
#include <vector>

namespace ir {

namespace {

u64 sext32(u64 value) {
    return static_cast<u64>(static_cast<s64>(static_cast<s32>(static_cast<u32>(value))));
}

u64 load_from(const u8* at, u8 size, bool sign) {
    switch (size) {
    case 8: {
        u64 value;
        std::memcpy(&value, at, 8);
        return value;
    }
    case 4: {
        u32 value;
        std::memcpy(&value, at, 4);
        return sign ? sext32(value) : value;
    }
    case 2: {
        u16 value;
        std::memcpy(&value, at, 2);
        return sign ? static_cast<u64>(static_cast<s64>(static_cast<s16>(value))) : value;
    }
    default: return sign ? static_cast<u64>(static_cast<s64>(static_cast<s8>(*at))) : *at;
    }
}

void store_to(u8* at, u64 value, u8 size) {
    std::memcpy(at, &value, size); // Little-endian, as both hosts are
}

using Lanes = std::array<u32, 4>;

float as_float(u32 bits) {
    return std::bit_cast<float>(bits);
}
u32 as_bits(float value) {
    return std::bit_cast<u32>(value);
}

// Each lane of the result from the same lanes of a and b.
template <typename Lane> Lanes lanewise(const Lanes& a, const Lanes& b, Lane lane) {
    Lanes out{};
    for (u32 n = 0; n < 4; ++n) {
        out[n] = lane(a[n], b[n]);
    }
    return out;
}

u32 truncated(float value) {
    if (value >= 2147483648.0f) {
        return 0x7FFFFFFF;
    }
    if (value < -2147483648.0f || value != value) {
        return 0x80000000;
    }
    return static_cast<u32>(static_cast<s32>(value));
}

class Evaluator {
public:
    Evaluator(const Block& block, const EvalContext& context)
        : ops_{block.operations}, cx_{context}, values_(block.operations.size()),
          vectors_(block.operations.size()), end_of_(block.operations.size()) {
        std::vector<u32> open;
        for (u32 i = 0; i < ops_.size(); ++i) {
            if (ops_[i].op == Op::Begin) {
                open.push_back(i);
            } else if (ops_[i].op == Op::End) {
                end_of_[open.back()] = i;
                open.pop_back();
            }
        }
    }

    u64 run() {
        std::vector<u32> groups;
        for (u32 i = 0; i < ops_.size(); ++i) {
            const Operation& o = ops_[i];
            const auto a = [&] { return values_[o.a]; };
            const auto b = [&] { return values_[o.b]; };
            const auto amount = [&](u64 mask) { return b() & mask; };
            u64& out = values_[i];
            bool fall_back = false;
            switch (o.op) {
            case Op::Const: out = o.imm; break;
            case Op::StateAddr: out = reinterpret_cast<u64>(cx_.state + o.imm); break;
            case Op::Load: out = load_from(cx_.state + o.imm, o.size, o.sign); break;
            case Op::Store: store_to(cx_.state + o.imm, a(), o.size); break;
            case Op::Add: out = a() + b(); break;
            case Op::Sub: out = a() - b(); break;
            case Op::And: out = a() & b(); break;
            case Op::Or: out = a() | b(); break;
            case Op::Xor: out = a() ^ b(); break;
            case Op::Not: out = ~a(); break;
            case Op::Shl: out = a() << amount(63); break;
            case Op::Shr: out = a() >> amount(63); break;
            case Op::Sar: out = static_cast<u64>(static_cast<s64>(a()) >> amount(63)); break;
            case Op::Add32: out = sext32(a() + b()); break;
            case Op::Sub32: out = sext32(a() - b()); break;
            case Op::Shl32: out = sext32(static_cast<u32>(a()) << amount(31)); break;
            case Op::Shr32: out = sext32(static_cast<u32>(a()) >> amount(31)); break;
            case Op::Sar32:
                out =
                    sext32(static_cast<u32>(static_cast<s32>(static_cast<u32>(a())) >> amount(31)));
                break;
            case Op::Sext32: out = sext32(a()); break;
            case Op::Zext32: out = static_cast<u32>(a()); break;
            case Op::Mul: out = a() * b(); break;
            case Op::Lt: out = static_cast<s64>(a()) < static_cast<s64>(b()) ? 1 : 0; break;
            case Op::Ltu: out = a() < b() ? 1 : 0; break;
            case Op::Gtu: out = a() > b() ? 1 : 0; break;
            case Op::Eq: out = a() == b() ? 1 : 0; break;
            case Op::Ne: out = a() != b() ? 1 : 0; break;
            case Op::Ge: out = static_cast<s64>(a()) >= static_cast<s64>(b()) ? 1 : 0; break;
            case Op::Select: out = a() != 0 ? b() : values_[o.c]; break;
            case Op::Overflow32: {
                s32 sum;
                out = __builtin_add_overflow(static_cast<s32>(static_cast<u32>(a())),
                                             static_cast<s32>(static_cast<u32>(b())), &sum)
                          ? 1
                          : 0;
                break;
            }
            case Op::Unreported: out = static_cast<u32>(o.counted - reported_); break;
            case Op::Begin: groups.push_back(i); break;
            case Op::Guard: fall_back = a() != 0; break;
            case Op::End: groups.pop_back(); break;
            case Op::Interpret:
                if (!call_out(o)) {
                    return 0;
                }
                break;
            case Op::HostAddr: {
                const auto address = static_cast<u32>(a());
                if ((o.size == 2 || o.size == 4 || o.size == 8) && (address & (o.size - 1)) != 0) {
                    fall_back = true;
                    break;
                }
                const u32 page = address >> cx_.page_bits;
                const s32 table = o.sign ? cx_.store_table_offset : cx_.load_table_offset;
                const u8* entry = cx_.fast_pages + table + (page % cx_.page_entries) * 16;
                u32 named;
                std::memcpy(&named, entry, 4);
                if (named != page) {
                    fall_back = true;
                    break;
                }
                u64 host;
                std::memcpy(&host, entry + 8, 8);
                out = host + (address & ((1u << cx_.page_bits) - 1));
                break;
            }
            case Op::LoadHost:
                out = load_from(reinterpret_cast<const u8*>(a()), o.size, o.sign);
                break;
            case Op::StoreHost: store_to(reinterpret_cast<u8*>(a()), b(), o.size); break;
            case Op::Copy16:
                std::memcpy(reinterpret_cast<u8*>(b()), reinterpret_cast<const u8*>(a()), 16);
                break;
            case Op::Call: out = call(o, o.counted); break;
            case Op::Exit:
                store_pc(o.a != none ? static_cast<u32>(a()) : static_cast<u32>(o.imm));
                return static_cast<u32>(o.counted - reported_);
            case Op::ExitIf:
                if (b() != 0) {
                    store_pc(static_cast<u32>(o.imm));
                    return static_cast<u32>(o.counted - reported_);
                }
                break;
            case Op::Stop: return 0;
            case Op::Return: return a();
            case Op::JumpIf:
                // Host code can't be evaluated: it stops there, with the code's address.
                if (a() != 0) {
                    return b();
                }
                break;
            case Op::Repeat:
                if (a() != 0) {
                    groups.clear();
                    i = static_cast<u32>(-1); // On to the first operation
                }
                break;
            case Op::Label: break;
            case Op::Branch:
                if (o.a == none || a() != 0) {
                    groups.clear();
                    i = label_at(o.imm); // On from the label
                }
                break;
            default: vector(i, o); break;
            }
            if (fall_back) {
                // The group's fallback, then on after its end.
                const u32 begin = groups.back();
                groups.pop_back();
                if (!call_out(ops_[begin])) {
                    return 0;
                }
                i = end_of_[begin];
            }
        }
        return 0; // A block always leaves by an exit or a stop
    }

private:
    void vector(u32 i, const Operation& o) {
        const auto va = [&] { return vectors_[o.a]; };
        const auto vb = [&] { return vectors_[o.b]; };
        const auto floats = [&](auto lane) {
            return lanewise(va(), vb(),
                            [&](u32 x, u32 y) { return as_bits(lane(as_float(x), as_float(y))); });
        };
        const auto mask = [](bool set) { return set ? 0xFFFFFFFFu : 0u; };
        Lanes& out = vectors_[i];
        // clang-format off
        switch (o.op) {
        case Op::VLoad: std::memcpy(out.data(), cx_.state + o.imm, 16); break;
        case Op::VStore: std::memcpy(cx_.state + o.imm, va().data(), 16); break;
        case Op::VLoadHost:
            std::memcpy(out.data(), reinterpret_cast<const u8*>(values_[o.a]), 16);
            break;
        case Op::VStoreHost:
            std::memcpy(reinterpret_cast<u8*>(values_[o.a]), vb().data(), 16);
            break;
        case Op::VSplat: out.fill(static_cast<u32>(values_[o.a])); break;
        case Op::VShuffle:
            for (u32 n = 0; n < 4; ++n) {
                out[n] = va()[(o.imm >> (2 * n)) & 3];
            }
            break;
        case Op::VAnd: out = lanewise(va(), vb(), [](u32 x, u32 y) { return x & y; }); break;
        case Op::VOr: out = lanewise(va(), vb(), [](u32 x, u32 y) { return x | y; }); break;
        case Op::VXor: out = lanewise(va(), vb(), [](u32 x, u32 y) { return x ^ y; }); break;
        case Op::VAndNot: out = lanewise(va(), vb(), [](u32 x, u32 y) { return x & ~y; }); break;
        case Op::VAddF: out = floats([](float x, float y) { return x + y; }); break;
        case Op::VSubF: out = floats([](float x, float y) { return x - y; }); break;
        case Op::VMulF: out = floats([](float x, float y) { return x * y; }); break;
        case Op::VEqF:
            out = lanewise(va(), vb(),
                           [&](u32 x, u32 y) { return mask(as_float(x) == as_float(y)); });
            break;
        case Op::VNeF:
            out = lanewise(va(), vb(),
                           [&](u32 x, u32 y) { return mask(as_float(x) != as_float(y)); });
            break;
        case Op::VEq32: out = lanewise(va(), vb(), [&](u32 x, u32 y) { return mask(x == y); }); break;
        case Op::VGt32:
            out = lanewise(va(), vb(), [&](u32 x, u32 y) {
                return mask(static_cast<s32>(x) > static_cast<s32>(y));
            });
            break;
        case Op::VSub32: out = lanewise(va(), vb(), [](u32 x, u32 y) { return x - y; }); break;
        case Op::VSar32:
            for (u32 n = 0; n < 4; ++n) {
                out[n] = static_cast<u32>(static_cast<s32>(va()[n]) >> (o.imm & 31));
            }
            break;
        case Op::VToInt:
            for (u32 n = 0; n < 4; ++n) {
                out[n] = truncated(as_float(va()[n]));
            }
            break;
        case Op::VFromInt:
            for (u32 n = 0; n < 4; ++n) {
                out[n] = as_bits(static_cast<float>(static_cast<s32>(va()[n])));
            }
            break;
        case Op::VMask:
            values_[i] = 0;
            for (u32 n = 0; n < 4; ++n) {
                values_[i] |= u64{va()[n] >> 31} << (3 - n);
            }
            break;
        case Op::VNarrow: {
            const auto narrowed = [](u32 lane) {
                return static_cast<u32>(
                    static_cast<u16>(std::clamp<s32>(static_cast<s32>(lane), -32768, 32767)));
            };
            const std::array<u32, 4> a = va();
            const std::array<u32, 4> b = vb();
            out[0] = narrowed(a[0]) | narrowed(a[1]) << 16;
            out[1] = narrowed(a[2]) | narrowed(a[3]) << 16;
            out[2] = narrowed(b[0]) | narrowed(b[1]) << 16;
            out[3] = narrowed(b[2]) | narrowed(b[3]) << 16;
            break;
        }
        // clang-format on
        case Op::VMaskNibbles: {
            const std::array<u32, 4> a = va();
            const std::array<u32, 4> b = vb();
            values_[i] = 0;
            for (u32 lane = 0; lane < 16; ++lane) {
                const u32 word = lane < 8 ? a[lane / 2 % 4] : b[(lane - 8) / 2];
                const u32 sign = (word >> ((lane % 2) * 16 + 15)) & 1;
                values_[i] |= u64{sign} << (lane / 4 * 4 + 3 - lane % 4);
            }
            break;
        }
        default: break;
        }
    }

    // Where the guest has a PC: an offset of -1 says it hasn't, as the back ends take it.
    void store_pc(u32 address) {
        if (cx_.pc_offset >= 0) {
            store_to(cx_.state + cx_.pc_offset, address, 4);
        }
        if (cx_.next_pc_offset >= 0) {
            store_to(cx_.state + cx_.next_pc_offset, address + 4, 4);
        }
    }

    u64 call(const Operation& o, u32 counted) {
        std::array<u64, 6> args{};
        for (std::size_t n = 0; n < o.call_args.size(); ++n) {
            const Arg& arg = o.call_args[n];
            switch (arg.kind) {
            case Arg::Kind::state: args[n] = reinterpret_cast<u64>(cx_.state); break;
            case Arg::Kind::jit: args[n] = reinterpret_cast<u64>(cx_.jit); break;
            case Arg::Kind::unreported: args[n] = static_cast<u32>(counted - reported_); break;
            case Arg::Kind::value: args[n] = values_[arg.constant]; break;
            default: args[n] = arg.constant; break;
            }
        }
        // As the back ends call: integer and pointer arguments in registers, a result in one.
        using Function = u64 (*)(u64, u64, u64, u64, u64, u64);
        return reinterpret_cast<Function>(o.call)(args[0], args[1], args[2], args[3], args[4],
                                                  args[5]);
    }

    // A call out to the interpreter, for an instruction alone or a group's fallback: whether the
    // block carries on, the run told of every cycle through it if so.
    bool call_out(const Operation& o) {
        store_pc(o.a != none ? static_cast<u32>(values_[o.a]) : static_cast<u32>(o.imm));
        if (call(o, o.counted) == 0) {
            return false;
        }
        reported_ = o.counted;
        return true;
    }

    // Where the label named `name` is, which the loop's step then goes past.
    u32 label_at(u64 name) const {
        for (u32 i = 0; i < ops_.size(); ++i) {
            if (ops_[i].op == Op::Label && ops_[i].imm == name) {
                return i;
            }
        }
        return static_cast<u32>(ops_.size()); // None: the block ends
    }

    const std::vector<Operation>& ops_;
    const EvalContext& cx_;
    std::vector<u64> values_;
    std::vector<Lanes> vectors_;
    std::vector<u32> end_of_;
    u32 reported_ = 0;
};

} // namespace

u64 evaluate(const Block& block, const EvalContext& context) {
    return Evaluator{block, context}.run();
}

} // namespace ir
