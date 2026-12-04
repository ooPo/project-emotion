#include "target/sequence.h"

#include <utility>

namespace target {

namespace {

enum Op : u8 { Read = 1, Write = 2, Delay = 3, Time = 4, Wait = 5, Repeat = 6, End = 7, Call = 8 };

// Registers: $1 and $8 to $15 are scratch within a step, $16 to $18 count the repeats.
constexpr u32 zero = 0, at = 1, v0 = 2, address = 8, value = 9, start = 10, now = 11, flag = 12;
constexpr u32 limit = 13, mask = 14, wanted = 15, first_counter = 16, how_ended = 22;
constexpr u32 call_register = 25, stack = 29;
constexpr u32 count_register = 9; // COP0's Count
constexpr unsigned deepest = 3;

constexpr u32 i_type(u32 opcode, u32 rs, u32 rt, u32 immediate) {
    return opcode << 26 | rs << 21 | rt << 16 | (immediate & 0xFFFF);
}
constexpr u32 r_type(u32 rs, u32 rt, u32 rd, u32 function) {
    return rs << 21 | rt << 16 | rd << 11 | function;
}
constexpr u32 lui(u32 rt, u32 immediate) {
    return i_type(0x0F, 0, rt, immediate);
}
constexpr u32 ori(u32 rt, u32 rs, u32 immediate) {
    return i_type(0x0D, rs, rt, immediate);
}
constexpr u32 addiu(u32 rt, u32 rs, s32 immediate) {
    return i_type(0x09, rs, rt, static_cast<u32>(immediate));
}
constexpr u32 mfc0(u32 rt, u32 rd) {
    return 0x40000000 | rt << 16 | rd << 11;
}
constexpr u32 subu(u32 rd, u32 rs, u32 rt) {
    return r_type(rs, rt, rd, 0x23);
}
constexpr u32 sltu(u32 rd, u32 rs, u32 rt) {
    return r_type(rs, rt, rd, 0x2B);
}
constexpr u32 and_(u32 rd, u32 rs, u32 rt) {
    return r_type(rs, rt, rd, 0x24);
}
constexpr u32 beq(u32 rs, u32 rt, s32 words) {
    return i_type(0x04, rs, rt, static_cast<u32>(words));
}
constexpr u32 bne(u32 rs, u32 rt, s32 words) {
    return i_type(0x05, rs, rt, static_cast<u32>(words));
}
constexpr u32 jump(u32 target) {
    return 0x08000000 | ((target >> 2) & 0x03FFFFFF);
}
constexpr u32 jalr(u32 rs) {
    return r_type(rs, 0, 31, 0x09);
}
constexpr u32 sq(u32 rt, u32 base, u32 offset) {
    return i_type(0x1F, base, rt, offset);
}
constexpr u32 sw(u32 rt, u32 base, u32 offset) {
    return i_type(0x2B, base, rt, offset);
}
constexpr u32 nop = 0;

// The opcode that loads `width` bytes without extending a sign, and the one that stores them.
constexpr u32 load_of(unsigned width) {
    switch (width) {
    case 1: return 0x24;  // lbu
    case 2: return 0x25;  // lhu
    case 4: return 0x27;  // lwu
    case 8: return 0x37;  // ld
    default: return 0x1E; // lq
    }
}
constexpr u32 store_of(unsigned width) {
    switch (width) {
    case 1: return 0x28;  // sb
    case 2: return 0x29;  // sh
    case 4: return 0x2B;  // sw
    case 8: return 0x3F;  // sd
    default: return 0x1F; // sq
    }
}
constexpr bool a_width(unsigned width) {
    return width == 1 || width == 2 || width == 4 || width == 8 || width == 16;
}
// A value's size in a step: its width rounded up to whole words.
constexpr std::size_t padded(unsigned width) {
    return (width + 3) & ~std::size_t{3};
}

class Assembler {
public:
    void emit(u32 word) { code_.push_back(word); }
    u32 here() const { return own::code + static_cast<u32>(code_.size()) * 4; }

    void load_constant(u32 reg, u32 constant) {
        emit(lui(reg, constant >> 16));
        emit(ori(reg, reg, constant & 0xFFFF));
    }
    // Leaves the upper part of `where` in `reg` and gives the rest, for the access's offset.
    u32 point(u32 reg, u32 where) {
        emit(lui(reg, (where + 0x8000) >> 16));
        return where & 0xFFFF;
    }
    // A constant too wide for an instruction: kept after the code, and loaded from there.
    void load_wide(u32 reg, u128 constant, unsigned width) {
        wide_.push_back({code_.size(), reg, constant, width});
        emit(nop);
        emit(nop);
    }
    void count_step() { emit(addiu(own::steps_register, own::steps_register, 1)); }
    void keep_result(u32 reg) {
        emit(sq(reg, own::result_register, 0));
        emit(addiu(own::result_register, own::result_register, own::result_slot));
    }
    void patch(std::size_t index, u32 word) { code_[index] = word; }
    std::size_t index() const { return code_.size(); }

    // Puts the wide constants after the code, 16 bytes each, and the loads of them in.
    std::vector<u32> finish() {
        while (code_.size() % 4 != 0) {
            emit(nop);
        }
        for (const Wide& wide : wide_) {
            const u32 where = here();
            for (const u32 word : wide.constant.words) {
                emit(word);
            }
            code_[wide.index] = lui(at, (where + 0x8000) >> 16);
            code_[wide.index + 1] = i_type(load_of(wide.width), at, wide.reg, where & 0xFFFF);
        }
        return std::move(code_);
    }

private:
    struct Wide {
        std::size_t index;
        u32 reg;
        u128 constant;
        unsigned width;
    };
    std::vector<u32> code_;
    std::vector<Wide> wide_;
};

// Reads `width` bytes of a step's value.
u128 value_of(Reader& reader, unsigned width) {
    u128 wide{};
    const std::size_t size = padded(width);
    for (std::size_t i = 0; i < size / 4; ++i) {
        wide.words[i] = reader.get<u32>();
    }
    return wide;
}

} // namespace

std::expected<Sequence, Status> assemble_sequence(std::span<const u8> payload) {
    Reader reader{payload};
    const u8 processor = reader.get<u8>();
    const u8 flags = reader.get<u8>();
    reader.get<u16>();
    const u32 result_limit = reader.get<u32>();
    if (!reader.ok()) {
        return std::unexpected{Status::BadRequest};
    }
    if (processor != space_ee) {
        return std::unexpected{Status::Unsupported};
    }

    Sequence sequence;
    sequence.interrupts_off = (flags & 1) != 0;
    Assembler code;
    // Results are counted as the code would make them: a repeat's as many times as it goes
    // round. `open` has, for each repeat not yet ended, where its results and steps began.
    struct Open {
        u32 label;
        u32 times;
        std::size_t results_from;
        u64 steps_from;
    };
    std::vector<Open> open;
    u64 result_bytes = 0;
    bool too_much = false;
    const auto result = [&](u8 width) {
        sequence.widths.push_back(width);
        result_bytes += width;
    };

    code.load_constant(own::result_register, own::results);
    code.load_constant(stack, own::stack_top);
    code.emit(ori(own::steps_register, zero, 0));
    code.emit(ori(how_ended, zero, ended_ok));
    // Where a wait that times out goes, and the end: patched in once it's known.
    std::vector<std::size_t> to_the_end;

    std::span<const u8> rest = reader.rest();
    Reader steps{rest};
    while (steps.ok() && !too_much) {
        const u8 op = steps.get<u8>();
        if (!steps.ok()) {
            break; // The end of the steps
        }
        const u8 width = steps.get<u8>();
        steps.get<u16>();
        const u32 operand = steps.get<u32>();
        if (!steps.ok()) {
            return std::unexpected{Status::BadRequest};
        }
        if ((op == Read || op == Write || op == Wait) &&
            (!a_width(width) || (op == Wait && width > 8))) {
            return std::unexpected{Status::BadRequest};
        }
        if ((op == Read || op == Write || op == Wait) && operand % width != 0) {
            return std::unexpected{Status::BadAddress};
        }
        ++sequence.steps;
        switch (op) {
        case Read: {
            const u32 offset = code.point(address, operand);
            code.emit(i_type(load_of(width), address, value, offset));
            code.keep_result(value);
            code.count_step();
            result(width);
            break;
        }
        case Write: {
            const u128 constant = value_of(steps, width);
            if (width <= 4) {
                code.load_constant(value, constant.words[0]);
            } else {
                code.load_wide(value, constant, width);
            }
            const u32 offset = code.point(address, operand);
            code.emit(i_type(store_of(width), address, value, offset));
            code.count_step();
            break;
        }
        case Delay:
            // By Count, so that it's at least this many cycles whatever a loop costs.
            code.load_constant(limit, operand);
            code.emit(mfc0(start, count_register));
            code.emit(mfc0(now, count_register));
            code.emit(subu(now, now, start));
            code.emit(sltu(flag, now, limit));
            code.emit(bne(flag, zero, -4));
            code.emit(nop);
            code.count_step();
            break;
        case Time:
            code.emit(mfc0(value, count_register));
            code.keep_result(value);
            code.count_step();
            result(4);
            break;
        case Wait: {
            const u32 timeout = steps.get<u32>();
            u128 mask_value = value_of(steps, width);
            u128 wanted_value = value_of(steps, width);
            for (std::size_t i = 0; i < 4; ++i) {
                // Only the width's bytes count, and only the mask's bits of those.
                const u32 kept =
                    i * 4 < width
                        ? (width - i * 4 >= 4 ? 0xFFFFFFFFu : (1u << (width - i * 4) * 8) - 1)
                        : 0;
                mask_value.words[i] &= kept;
                wanted_value.words[i] &= mask_value.words[i];
            }
            const u32 offset = code.point(address, operand);
            code.load_wide(mask, mask_value, 8);
            code.load_wide(wanted, wanted_value, 8);
            code.load_constant(limit, timeout);
            code.emit(mfc0(start, count_register));
            // loop:
            code.emit(i_type(load_of(width), address, value, offset));
            code.emit(and_(value, value, mask));
            code.emit(beq(value, wanted, 8)); // To "met"
            code.emit(mfc0(now, count_register));
            code.emit(subu(flag, now, start));
            code.emit(sltu(flag, flag, limit));
            code.emit(bne(flag, zero, -7)); // To "loop"
            code.emit(nop);
            code.emit(ori(how_ended, zero, ended_timeout));
            to_the_end.push_back(code.index());
            code.emit(nop); // j end
            code.emit(nop);
            // met:
            code.emit(subu(now, now, start));
            code.keep_result(now);
            code.count_step();
            result(4);
            break;
        }
        case Repeat: {
            if (operand < 1 || open.size() >= deepest) {
                return std::unexpected{Status::BadRequest};
            }
            const u32 counter = first_counter + static_cast<u32>(open.size());
            code.load_constant(counter, operand);
            code.count_step();
            open.push_back({code.here(), operand, sequence.widths.size(), sequence.steps});
            break;
        }
        case End: {
            if (open.empty()) {
                return std::unexpected{Status::BadRequest};
            }
            const Open repeat = open.back();
            open.pop_back();
            const u32 counter = first_counter + static_cast<u32>(open.size());
            code.count_step();
            code.emit(addiu(counter, counter, -1));
            code.emit(beq(counter, zero, 3));
            code.emit(nop);
            code.emit(jump(repeat.label));
            code.emit(nop);
            // The body's results and steps, again for each time round after the first.
            const std::size_t body = sequence.widths.size() - repeat.results_from;
            const u64 more = u64{repeat.times} - 1;
            if (body != 0 && (more > own::most_results || body * more > own::most_results)) {
                too_much = true;
                break;
            }
            u64 body_bytes = 0;
            for (std::size_t i = 0; i < body; ++i) {
                body_bytes += sequence.widths[repeat.results_from + i];
            }
            for (u64 time = 0; time < more && body != 0; ++time) {
                for (std::size_t i = 0; i < body; ++i) {
                    sequence.widths.push_back(sequence.widths[repeat.results_from + i]);
                }
            }
            result_bytes += body_bytes * more;
            sequence.steps += (sequence.steps - repeat.steps_from) * more;
            break;
        }
        case Call:
            code.load_constant(call_register, operand);
            code.emit(jalr(call_register));
            code.emit(nop);
            code.keep_result(v0);
            code.count_step();
            result(4);
            break;
        default: return std::unexpected{Status::BadRequest};
        }
        too_much = too_much || sequence.widths.size() > own::most_results ||
                   result_bytes > result_limit || code.index() * 4 > own::code_size - 0x1000;
    }
    if (too_much || !open.empty()) {
        return std::unexpected{Status::BadRequest};
    }

    // The end: what was done is left where the target reads it, and the EE goes to wait.
    const u32 end = code.here();
    const u32 offset = code.point(at, own::done);
    code.emit(sw(own::steps_register, at, offset + (own::steps_done - own::done)));
    code.emit(sw(own::result_register, at, offset + (own::results_end - own::done)));
    code.emit(sw(how_ended, at, offset + (own::ended - own::done)));
    code.emit(ori(value, zero, 1));
    code.emit(sw(value, at, offset));
    code.emit(jump(own::spin));
    code.emit(nop);
    for (const std::size_t index : to_the_end) {
        code.patch(index, jump(end));
    }
    sequence.code = code.finish();
    if (sequence.code.size() * 4 > own::code_size) {
        return std::unexpected{Status::BadRequest};
    }
    return sequence;
}

} // namespace target
