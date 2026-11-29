#include "ee/ee_poll_loop.h"

#include "ee/ee_decoder.h"

#include <algorithm>
#include <array>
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
    bool likely = false; // A branch whose delay slot runs only when it's taken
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
    case EeOp::Beql:
    case EeOp::Bnel:
        read(in.rs());
        read(in.rt());
        e.branch = true;
        e.likely = true;
        break;
    case EeOp::Blezl:
    case EeOp::Bgtzl:
    case EeOp::Bltzl:
    case EeOp::Bgezl:
        read(in.rs());
        e.branch = true;
        e.likely = true;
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
        if (instruction->second.likely) {
            return std::nullopt; // Only a loop through a call may hold one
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
        if (instruction->second.likely) {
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

std::optional<EePollLoop>
find_ee_call_poll_loop(u32 load_address, u32 return_address,
                       const std::function<std::optional<u32>(u32)>& fetch) {
    constexpr u32 longest_routine = 32; // Instructions, to its return
    constexpr u32 opcode_jal = 3;
    constexpr u32 return_register = 31;

    struct Step {
        EeInstruction in;
        Effects effects;
        bool always;        // It runs on every pass, whichever branches are taken
        bool meets = false; // A branch lands here, joining what it skipped
        bool likely_slot = false;
    };
    const auto decode = [&](u32 at) -> std::optional<Step> {
        const std::optional<u32> raw = fetch(at);
        if (!raw) {
            return std::nullopt;
        }
        const EeInstruction in{*raw};
        const auto effects = effects_of(decode_ee(in), in);
        if (!effects) {
            return std::nullopt;
        }
        return Step{in, *effects, true};
    };
    const auto target_of = [](u32 at, EeInstruction in) {
        return at + 4 + (static_cast<u32>(in.signed_immediate()) << 2);
    };

    // The call, just before where the routine returns to, and the branch back to it.
    const u32 call_at = return_address - 8;
    const std::optional<u32> call = fetch(call_at);
    if (!call || (*call >> 26) != opcode_jal) {
        return std::nullopt;
    }
    const u32 routine = ((call_at + 4) & 0xF0000000) | ((*call & 0x03FFFFFF) << 2);
    if (routine > load_address || load_address - routine >= longest_routine * 4) {
        return std::nullopt;
    }
    const auto call_slot = decode(call_at + 4);
    const auto closing = decode(return_address);
    const auto closing_slot = decode(return_address + 4);
    if (!call_slot || call_slot->effects.branch || !closing || !closing->effects.branch ||
        closing->effects.likely || target_of(return_address, closing->in) != call_at ||
        !closing_slot || closing_slot->effects.branch) {
        return std::nullopt;
    }

    // The routine, up to its return. A forward branch may skip what's between its delay slot
    // and its target, and a likely one its delay slot too: those don't run on every pass.
    std::vector<Step> body;
    std::optional<u32> returns_at;
    for (u32 at = routine; at < routine + longest_routine * 4; at += 4) {
        const std::optional<u32> raw = fetch(at);
        if (!raw) {
            return std::nullopt;
        }
        const EeInstruction in{*raw};
        if (decode_ee(in) == EeOp::Jr && in.rs() == return_register) {
            returns_at = at;
            break;
        }
        const auto step = decode(at);
        if (!step) {
            return std::nullopt;
        }
        body.push_back(*step);
    }
    if (!returns_at || load_address >= *returns_at) {
        return std::nullopt;
    }
    const auto return_slot = decode(*returns_at + 4);
    if (!return_slot || return_slot->effects.branch) {
        return std::nullopt;
    }
    for (std::size_t i = 0; i < body.size(); ++i) {
        if (!body[i].effects.branch) {
            continue;
        }
        const u32 at = routine + static_cast<u32>(i) * 4;
        const u32 target = target_of(at, body[i].in);
        const bool in_a_slot = i > 0 && body[i - 1].effects.branch;
        if (in_a_slot || target <= at + 4 || target > *returns_at || i + 1 >= body.size()) {
            return std::nullopt;
        }
        if (body[i].effects.likely) {
            body[i + 1].always = false;
            body[i + 1].likely_slot = true;
        }
        for (u32 skipped = at + 8; skipped < target; skipped += 4) {
            body[(skipped - routine) / 4].always = false;
        }
        // A branch to the return itself lands on its delay slot's side of things: nothing in
        // the routine is there to mark, and the pass below treats the return as a meeting.
        if (target < *returns_at) {
            body[(target - routine) / 4].meets = true;
        }
    }
    const bool branches =
        std::ranges::any_of(body, [](const Step& step) { return step.effects.branch; });

    // One pass in the order it runs: the call's delay slot, the routine, the return's delay slot,
    // the branch back and its delay slot. The call writes the return register first of all.
    std::vector<Step> pass;
    pass.push_back(*call_slot);
    pass.insert(pass.end(), body.begin(), body.end());
    pass.push_back(*return_slot);
    pass.back().meets = branches;
    pass.push_back(*closing);
    pass.push_back(*closing_slot);

    std::bitset<35> written_anywhere;
    std::bitset<35> written_sometimes; // By what may not run
    written_anywhere.set(return_register);
    for (const Step& step : pass) {
        if (step.effects.writes != none) {
            written_anywhere.set(step.effects.writes);
            if (!step.always) {
                written_sometimes.set(step.effects.writes);
            }
        }
    }

    EePollLoop loop{call_at, return_address, {}, routine, *returns_at + 4};
    std::bitset<35> written;
    written.set(return_register);
    std::array<std::optional<u32>, 35> constant{}; // What a register holds, made in this pass
    for (const Step& step : pass) {
        const Effects& effects = step.effects;
        // Where paths meet, what only some of them wrote isn't known.
        if (step.meets) {
            for (u32 reg = 0; reg < constant.size(); ++reg) {
                if (written_sometimes.test(reg)) {
                    constant[reg].reset();
                }
            }
        }
        // Read before this pass has surely written it, it would come from the pass before.
        if ((effects.reads & written_anywhere & ~written).any()) {
            return std::nullopt;
        }
        if (effects.load) {
            EePollLoop::Load load{step.in.rs(), static_cast<s32>(step.in.signed_immediate()), {}};
            if (written_anywhere.test(step.in.rs())) {
                if (!constant[step.in.rs()]) {
                    return std::nullopt; // An address the loop makes, and not from constants
                }
                load.address =
                    *constant[step.in.rs()] + static_cast<u32>(step.in.signed_immediate());
            }
            loop.loads.push_back(load);
        }
        if (effects.writes == none) {
            continue;
        }
        const EeOp op = decode_ee(step.in);
        std::optional<u32> value;
        if (op == EeOp::Lui) {
            value = static_cast<u32>(step.in.immediate()) << 16;
        } else if (op == EeOp::Ori && constant[step.in.rs()]) {
            value = *constant[step.in.rs()] | step.in.immediate();
        } else if (op == EeOp::Addiu && constant[step.in.rs()]) {
            value = *constant[step.in.rs()] + static_cast<u32>(step.in.signed_immediate());
        }
        // A likely branch's delay slot is run only by the path that then leaves, so what
        // follows it never sees what it wrote.
        constant[effects.writes] = step.likely_slot ? std::nullopt : value;
        if (step.always) {
            written.set(effects.writes);
        }
    }
    return loop;
}
