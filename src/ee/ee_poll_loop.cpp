#include "ee/ee_poll_loop.h"

#include "ee/ee_decoder.h"

#include <bitset>

namespace {

constexpr u32 longest_loop = 64; // Bytes from the start to the branch
constexpr u32 hi = 32;           // HI and LO, numbered after the GPRs
constexpr u32 lo = 33;
constexpr u32 none = 34;

// The registers an instruction reads and writes, for the ones a poll loop may hold. Anything else
// ends the search.
struct Effects {
    std::bitset<35> reads;
    u32 writes = none;
    bool load = false;
    bool branch = false;
};

std::optional<Effects> effects_of(EeOp op, EeInstruction in) {
    Effects e;
    const auto read = [&](u32 reg) { e.reads.set(reg); };

    switch (op) {
    case EeOp::Sll:
    case EeOp::Srl:
    case EeOp::Sra:
    case EeOp::Dsll:
    case EeOp::Dsrl:
    case EeOp::Dsra:
    case EeOp::Dsll32:
    case EeOp::Dsrl32:
    case EeOp::Dsra32:
        read(in.rt());
        e.writes = in.rd();
        break;
    case EeOp::Sllv:
    case EeOp::Srlv:
    case EeOp::Srav:
    case EeOp::Dsllv:
    case EeOp::Dsrlv:
    case EeOp::Dsrav:
    case EeOp::Addu:
    case EeOp::Subu:
    case EeOp::Daddu:
    case EeOp::Dsubu:
    case EeOp::And:
    case EeOp::Or:
    case EeOp::Xor:
    case EeOp::Nor:
    case EeOp::Slt:
    case EeOp::Sltu:
        read(in.rs());
        read(in.rt());
        e.writes = in.rd();
        break;
    case EeOp::Movz:
    case EeOp::Movn: // A move that may not happen leaves the old value, so it reads it too
        read(in.rs());
        read(in.rt());
        read(in.rd());
        e.writes = in.rd();
        break;
    case EeOp::Mfhi:
        read(hi);
        e.writes = in.rd();
        break;
    case EeOp::Mflo:
        read(lo);
        e.writes = in.rd();
        break;
    case EeOp::Addiu:
    case EeOp::Daddiu:
    case EeOp::Slti:
    case EeOp::Sltiu:
    case EeOp::Andi:
    case EeOp::Ori:
    case EeOp::Xori:
        read(in.rs());
        e.writes = in.rt();
        break;
    case EeOp::Lui: e.writes = in.rt(); break;
    case EeOp::Lb:
    case EeOp::Lbu:
    case EeOp::Lh:
    case EeOp::Lhu:
    case EeOp::Lw:
    case EeOp::Lwu:
    case EeOp::Ld:
        read(in.rs());
        e.writes = in.rt();
        e.load = true;
        break;
    case EeOp::Beq:
    case EeOp::Bne:
        read(in.rs());
        read(in.rt());
        e.branch = true;
        break;
    case EeOp::Blez:
    case EeOp::Bgtz:
    case EeOp::Bltz:
    case EeOp::Bgez:
        read(in.rs());
        e.branch = true;
        break;
    case EeOp::Sync: break;
    default: return std::nullopt;
    }

    if (e.writes == 0) {
        e.writes = none; // R0 never changes
    }
    return e;
}

} // namespace

std::optional<EePollLoop> find_ee_poll_loop(u32 load_address,
                                            const std::function<std::optional<u32>(u32)>& fetch) {
    const auto decode = [&](u32 at) -> std::optional<std::pair<EeInstruction, Effects>> {
        const std::optional<u32> raw = fetch(at);
        if (!raw) {
            return std::nullopt;
        }
        const EeInstruction in{*raw};
        const auto effects = effects_of(decode_ee(in), in);
        if (!effects) {
            return std::nullopt;
        }
        return std::pair{in, *effects};
    };

    const auto target_of = [](u32 at, EeInstruction in) {
        return at + 4 + (static_cast<u32>(in.signed_immediate()) << 2);
    };

    // The branch that closes the loop, somewhere after the load. Branches forward on the way
    // may leave the loop, which the second pass checks.
    std::optional<u32> branch;
    std::optional<u32> start;
    for (u32 at = load_address + 4; at <= load_address + longest_loop; at += 4) {
        const auto instruction = decode(at);
        if (!instruction) {
            return std::nullopt;
        }
        if (instruction->second.branch) {
            const u32 target = target_of(at, instruction->first);
            if (target > at) {
                continue;
            }
            if (target > load_address || at - target > longest_loop) {
                return std::nullopt;
            }
            branch = at;
            start = target;
            break;
        }
    }
    if (!branch) {
        return std::nullopt;
    }

    // One pass through the loop, the delay slot last. A register that's read before the pass
    // writes it would carry a value from one pass to the next, as a counter does.
    std::bitset<35> written_anywhere;
    std::vector<std::pair<EeInstruction, Effects>> body;
    bool after_branch = false;
    for (u32 at = *start; at <= *branch + 4; at += 4) {
        const auto instruction = decode(at);
        if (!instruction) {
            return std::nullopt;
        }
        // Any other branch must leave the loop, and none may sit in another's delay slot.
        if (instruction->second.branch) {
            const u32 target = target_of(at, instruction->first);
            const bool leaves = target < *start || target > *branch + 4;
            if (after_branch || (at != *branch && !leaves)) {
                return std::nullopt;
            }
        }
        after_branch = instruction->second.branch;
        body.push_back(*instruction);
        if (instruction->second.writes != none) {
            written_anywhere.set(instruction->second.writes);
        }
    }

    EePollLoop loop{*start, *branch, {}};
    std::bitset<35> written;
    for (const auto& [in, effects] : body) {
        if ((effects.reads & written_anywhere & ~written).any()) {
            return std::nullopt;
        }
        if (effects.load) {
            loop.loads.push_back({in.rs(), static_cast<s32>(in.signed_immediate())});
        }
        if (effects.writes != none) {
            written.set(effects.writes);
        }
    }
    return loop;
}
