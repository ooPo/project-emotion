#include "ee/ee_interpreter.h"

#include <format>
#include <limits>
#include <optional>

namespace {

constexpr u64 sign_extend_word(u32 value) {
    return static_cast<u64>(static_cast<s64>(static_cast<s32>(value)));
}

constexpr u64 low_doubleword(const EeState& state, u32 reg) {
    return state.gpr[reg].dwords[0];
}

constexpr u32 low_word(const EeState& state, u32 reg) {
    return state.gpr[reg].words[0];
}

constexpr s64 signed_doubleword(const EeState& state, u32 reg) {
    return static_cast<s64>(low_doubleword(state, reg));
}

constexpr s32 signed_word(const EeState& state, u32 reg) {
    return static_cast<s32>(low_word(state, reg));
}

// 64-bit writes leave the upper half alone. The manual says only 128-bit instructions use it, but
// doesn't state this outright, so it should be confirmed on hardware.
void write_gpr(EeState& state, u32 reg, u64 value) {
    if (reg != 0) {
        state.gpr[reg].dwords[0] = value;
    }
}

void write_word(EeState& state, u32 reg, u32 value) {
    write_gpr(state, reg, sign_extend_word(value));
}

// `state.pc` already points at the delay slot when these run.
void branch(EeState& state, EeInstruction in, bool taken) {
    if (taken) {
        state.next_pc = state.pc + (static_cast<u32>(in.signed_immediate()) << 2);
    }
}

void branch_likely(EeState& state, EeInstruction in, bool taken) {
    if (taken) {
        branch(state, in, true);
    } else {
        state.jump_to(state.next_pc);
    }
}

void link(EeState& state, u32 reg, u32 address) {
    write_word(state, reg, address + 8);
}

[[noreturn]] void fault(u32 address, std::string_view reason) {
    throw EeFault{std::format("{} at {:#010x}", reason, address)};
}

// Translates addresses that need no TLB. kuseg is unmapped while Status.ERL is set, which is the
// state after reset.
std::optional<u32> translate(const EeState& state, u32 address) {
    constexpr u32 kuseg_end = 0x80000000;
    constexpr u32 kseg1_end = 0xC0000000;
    constexpr u32 physical_mask = 0x1FFFFFFF;

    if (address < kuseg_end) {
        if ((state.cop0[cop0::status] & cop0::status_erl) != 0) {
            return address;
        }
        return std::nullopt;
    }
    if (address < kseg1_end) {
        return address & physical_mask;
    }
    return std::nullopt;
}

u32 physical_address(const EeState& state, u32 address) {
    if (const auto physical = translate(state, address)) {
        return *physical;
    }
    fault(address, "address needs the TLB");
}

void multiply(EeState& state, EeInstruction in, s64 product) {
    const auto unsigned_product = static_cast<u64>(product);
    const u64 low = sign_extend_word(static_cast<u32>(unsigned_product));

    state.lo.dwords[0] = low;
    state.hi.dwords[0] = sign_extend_word(static_cast<u32>(unsigned_product >> 32));
    write_gpr(state, in.rd(), low);
}

// The manual leaves division by zero undefined. These are the usual MIPS results, and need
// confirming on hardware.
void divide_signed(EeState& state, s32 dividend, s32 divisor) {
    s32 quotient = 0;
    s32 remainder = 0;

    if (divisor == 0) {
        quotient = dividend >= 0 ? -1 : 1;
        remainder = dividend;
    } else if (dividend == std::numeric_limits<s32>::min() && divisor == -1) {
        quotient = dividend;
    } else {
        quotient = dividend / divisor;
        remainder = dividend % divisor;
    }

    state.lo.dwords[0] = sign_extend_word(static_cast<u32>(quotient));
    state.hi.dwords[0] = sign_extend_word(static_cast<u32>(remainder));
}

void divide_unsigned(EeState& state, u32 dividend, u32 divisor) {
    const u32 quotient = divisor == 0 ? std::numeric_limits<u32>::max() : dividend / divisor;
    const u32 remainder = divisor == 0 ? dividend : dividend % divisor;

    state.lo.dwords[0] = sign_extend_word(quotient);
    state.hi.dwords[0] = sign_extend_word(remainder);
}

void trap(bool taken, u32 address) {
    if (taken) {
        fault(address, "trap taken, but exceptions aren't implemented");
    }
}

template <class T> u64 add_or_fault(T a, T b, u32 address) {
    T sum;
    if (__builtin_add_overflow(a, b, &sum)) {
        fault(address, "integer overflow, but exceptions aren't implemented");
    }
    return static_cast<u64>(static_cast<s64>(sum));
}

template <class T> u64 subtract_or_fault(T a, T b, u32 address) {
    T difference;
    if (__builtin_sub_overflow(a, b, &difference)) {
        fault(address, "integer overflow, but exceptions aren't implemented");
    }
    return static_cast<u64>(static_cast<s64>(difference));
}

} // namespace

u64 EeInterpreter::run(EeState& state, u64 max_cycles) {
    for (u64 cycle = 0; cycle < max_cycles; ++cycle) {
        step(state);
    }
    return max_cycles;
}

void EeInterpreter::step(EeState& state) {
    const u32 address = state.pc;
    if (address % 4 != 0) {
        fault(address, "misaligned instruction fetch");
    }

    const EeInstruction in{bus_.read<u32>(physical_address(state, address))};

    state.pc = state.next_pc;
    state.next_pc += 4;

    execute(state, decode_ee(in), in, address);
}

template <class T> T EeInterpreter::load(const EeState& state, u32 address) {
    if (address % sizeof(T) != 0) {
        fault(address, "misaligned load");
    }
    return bus_.read<T>(physical_address(state, address));
}

template <class T> void EeInterpreter::store(const EeState& state, u32 address, T value) {
    if (address % sizeof(T) != 0) {
        fault(address, "misaligned store");
    }
    bus_.write<T>(physical_address(state, address), value);
}

void EeInterpreter::load_left(EeState& state, EeInstruction in, u32 address, bool doubleword) {
    const u32 shift = (address % (doubleword ? 8 : 4)) * 8;

    if (doubleword) {
        const u64 memory = load<u64>(state, address & ~7u);
        const u64 kept = low_doubleword(state, in.rt()) & (0x00FFFFFFFFFFFFFF >> shift);
        write_gpr(state, in.rt(), (memory << (56 - shift)) | kept);
    } else {
        const u32 memory = load<u32>(state, address & ~3u);
        const u32 kept = low_word(state, in.rt()) & (0x00FFFFFFu >> shift);
        write_word(state, in.rt(), (memory << (24 - shift)) | kept);
    }
}

void EeInterpreter::load_right(EeState& state, EeInstruction in, u32 address, bool doubleword) {
    const u32 shift = (address % (doubleword ? 8 : 4)) * 8;

    if (doubleword) {
        const u64 memory = load<u64>(state, address & ~7u);
        const u64 kept = low_doubleword(state, in.rt()) & ~(~u64{0} >> shift);
        write_gpr(state, in.rt(), (memory >> shift) | kept);
    } else {
        const u32 memory = load<u32>(state, address & ~3u);
        const u32 kept = low_word(state, in.rt()) & ~(~u32{0} >> shift);
        const u32 merged = (memory >> shift) | kept;

        // Only a load of the whole word reaches the sign bit, so only that one extends it.
        if (shift == 0) {
            write_word(state, in.rt(), merged);
        } else if (in.rt() != 0) {
            state.gpr[in.rt()].words[0] = merged;
        }
    }
}

void EeInterpreter::store_left(EeState& state, EeInstruction in, u32 address, bool doubleword) {
    const u32 shift = (address % (doubleword ? 8 : 4)) * 8;

    if (doubleword) {
        const u32 aligned = address & ~7u;
        const u64 written_mask = ~u64{0} >> (56 - shift);
        const u64 value = low_doubleword(state, in.rt()) >> (56 - shift);
        store<u64>(state, aligned, value | (load<u64>(state, aligned) & ~written_mask));
    } else {
        const u32 aligned = address & ~3u;
        const u32 written_mask = ~u32{0} >> (24 - shift);
        const u32 value = low_word(state, in.rt()) >> (24 - shift);
        store<u32>(state, aligned, value | (load<u32>(state, aligned) & ~written_mask));
    }
}

void EeInterpreter::store_right(EeState& state, EeInstruction in, u32 address, bool doubleword) {
    const u32 shift = (address % (doubleword ? 8 : 4)) * 8;

    if (doubleword) {
        const u32 aligned = address & ~7u;
        const u64 written_mask = ~u64{0} << shift;
        const u64 value = low_doubleword(state, in.rt()) << shift;
        store<u64>(state, aligned, value | (load<u64>(state, aligned) & ~written_mask));
    } else {
        const u32 aligned = address & ~3u;
        const u32 written_mask = ~u32{0} << shift;
        const u32 value = low_word(state, in.rt()) << shift;
        store<u32>(state, aligned, value | (load<u32>(state, aligned) & ~written_mask));
    }
}

void EeInterpreter::execute(EeState& state, EeOp op, EeInstruction in, u32 address) {
    const u32 rs = in.rs();
    const u32 rt = in.rt();
    const u32 rd = in.rd();
    const u32 sa = in.sa();
    const u64 rs_value = low_doubleword(state, rs);
    const u64 rt_value = low_doubleword(state, rt);
    const s64 rs_signed = signed_doubleword(state, rs);
    const s64 rt_signed = signed_doubleword(state, rt);
    const s64 immediate = in.signed_immediate();
    const auto immediate_unsigned = static_cast<u64>(immediate);
    const u32 effective = static_cast<u32>(rs_value + immediate_unsigned);

    switch (op) {
    case EeOp::Sll: write_word(state, rd, low_word(state, rt) << sa); break;
    case EeOp::Srl: write_word(state, rd, low_word(state, rt) >> sa); break;
    case EeOp::Sra: write_word(state, rd, static_cast<u32>(signed_word(state, rt) >> sa)); break;
    case EeOp::Sllv: write_word(state, rd, low_word(state, rt) << (rs_value & 31)); break;
    case EeOp::Srlv: write_word(state, rd, low_word(state, rt) >> (rs_value & 31)); break;
    case EeOp::Srav:
        write_word(state, rd, static_cast<u32>(signed_word(state, rt) >> (rs_value & 31)));
        break;

    case EeOp::Jr: state.next_pc = static_cast<u32>(rs_value); break;
    case EeOp::Jalr:
        state.next_pc = static_cast<u32>(rs_value);
        link(state, rd, address);
        break;

    case EeOp::Movz:
        if (rt_value == 0) {
            write_gpr(state, rd, rs_value);
        }
        break;
    case EeOp::Movn:
        if (rt_value != 0) {
            write_gpr(state, rd, rs_value);
        }
        break;

    case EeOp::Syscall: fault(address, "syscall, but exceptions aren't implemented");
    case EeOp::Break: fault(address, "break, but exceptions aren't implemented");

    case EeOp::Sync:
    case EeOp::Cache:
    case EeOp::Pref: break;

    case EeOp::Mfhi: write_gpr(state, rd, state.hi.dwords[0]); break;
    case EeOp::Mthi: state.hi.dwords[0] = rs_value; break;
    case EeOp::Mflo: write_gpr(state, rd, state.lo.dwords[0]); break;
    case EeOp::Mtlo: state.lo.dwords[0] = rs_value; break;

    case EeOp::Dsllv: write_gpr(state, rd, rt_value << (rs_value & 63)); break;
    case EeOp::Dsrlv: write_gpr(state, rd, rt_value >> (rs_value & 63)); break;
    case EeOp::Dsrav: write_gpr(state, rd, static_cast<u64>(rt_signed >> (rs_value & 63))); break;

    case EeOp::Mult:
        multiply(state, in, s64{signed_word(state, rs)} * s64{signed_word(state, rt)});
        break;
    case EeOp::Multu:
        multiply(state, in, static_cast<s64>(u64{low_word(state, rs)} * u64{low_word(state, rt)}));
        break;
    case EeOp::Div: divide_signed(state, signed_word(state, rs), signed_word(state, rt)); break;
    case EeOp::Divu: divide_unsigned(state, low_word(state, rs), low_word(state, rt)); break;

    case EeOp::Add:
        write_gpr(state, rd,
                  add_or_fault<s32>(signed_word(state, rs), signed_word(state, rt), address));
        break;
    case EeOp::Addu: write_word(state, rd, low_word(state, rs) + low_word(state, rt)); break;
    case EeOp::Sub:
        write_gpr(state, rd,
                  subtract_or_fault<s32>(signed_word(state, rs), signed_word(state, rt), address));
        break;
    case EeOp::Subu: write_word(state, rd, low_word(state, rs) - low_word(state, rt)); break;
    case EeOp::And: write_gpr(state, rd, rs_value & rt_value); break;
    case EeOp::Or: write_gpr(state, rd, rs_value | rt_value); break;
    case EeOp::Xor: write_gpr(state, rd, rs_value ^ rt_value); break;
    case EeOp::Nor: write_gpr(state, rd, ~(rs_value | rt_value)); break;

    case EeOp::Mfsa: write_gpr(state, rd, state.sa); break;
    case EeOp::Mtsa: state.sa = rs_value; break;
    case EeOp::Mtsab: state.sa = ((rs_value ^ in.immediate()) & 15) * 8; break;
    case EeOp::Mtsah: state.sa = ((rs_value ^ in.immediate()) & 7) * 16; break;

    case EeOp::Slt: write_gpr(state, rd, rs_signed < rt_signed ? 1 : 0); break;
    case EeOp::Sltu: write_gpr(state, rd, rs_value < rt_value ? 1 : 0); break;

    case EeOp::Dadd: write_gpr(state, rd, add_or_fault<s64>(rs_signed, rt_signed, address)); break;
    case EeOp::Daddu: write_gpr(state, rd, rs_value + rt_value); break;
    case EeOp::Dsub:
        write_gpr(state, rd, subtract_or_fault<s64>(rs_signed, rt_signed, address));
        break;
    case EeOp::Dsubu: write_gpr(state, rd, rs_value - rt_value); break;

    case EeOp::Tge: trap(rs_signed >= rt_signed, address); break;
    case EeOp::Tgeu: trap(rs_value >= rt_value, address); break;
    case EeOp::Tlt: trap(rs_signed < rt_signed, address); break;
    case EeOp::Tltu: trap(rs_value < rt_value, address); break;
    case EeOp::Teq: trap(rs_value == rt_value, address); break;
    case EeOp::Tne: trap(rs_value != rt_value, address); break;
    case EeOp::Tgei: trap(rs_signed >= immediate, address); break;
    case EeOp::Tgeiu: trap(rs_value >= immediate_unsigned, address); break;
    case EeOp::Tlti: trap(rs_signed < immediate, address); break;
    case EeOp::Tltiu: trap(rs_value < immediate_unsigned, address); break;
    case EeOp::Teqi: trap(rs_signed == immediate, address); break;
    case EeOp::Tnei: trap(rs_signed != immediate, address); break;

    case EeOp::Dsll: write_gpr(state, rd, rt_value << sa); break;
    case EeOp::Dsrl: write_gpr(state, rd, rt_value >> sa); break;
    case EeOp::Dsra: write_gpr(state, rd, static_cast<u64>(rt_signed >> sa)); break;
    case EeOp::Dsll32: write_gpr(state, rd, rt_value << (sa + 32)); break;
    case EeOp::Dsrl32: write_gpr(state, rd, rt_value >> (sa + 32)); break;
    case EeOp::Dsra32: write_gpr(state, rd, static_cast<u64>(rt_signed >> (sa + 32))); break;

    case EeOp::Bltz: branch(state, in, rs_signed < 0); break;
    case EeOp::Bgez: branch(state, in, rs_signed >= 0); break;
    case EeOp::Bltzl: branch_likely(state, in, rs_signed < 0); break;
    case EeOp::Bgezl: branch_likely(state, in, rs_signed >= 0); break;
    case EeOp::Bltzal:
        branch(state, in, rs_signed < 0);
        link(state, 31, address);
        break;
    case EeOp::Bgezal:
        branch(state, in, rs_signed >= 0);
        link(state, 31, address);
        break;
    case EeOp::Bltzall:
        branch_likely(state, in, rs_signed < 0);
        link(state, 31, address);
        break;
    case EeOp::Bgezall:
        branch_likely(state, in, rs_signed >= 0);
        link(state, 31, address);
        break;

    case EeOp::J: state.next_pc = (state.pc & 0xF0000000) | (in.target() << 2); break;
    case EeOp::Jal:
        state.next_pc = (state.pc & 0xF0000000) | (in.target() << 2);
        link(state, 31, address);
        break;
    case EeOp::Beq: branch(state, in, rs_value == rt_value); break;
    case EeOp::Bne: branch(state, in, rs_value != rt_value); break;
    case EeOp::Blez: branch(state, in, rs_signed <= 0); break;
    case EeOp::Bgtz: branch(state, in, rs_signed > 0); break;
    case EeOp::Beql: branch_likely(state, in, rs_value == rt_value); break;
    case EeOp::Bnel: branch_likely(state, in, rs_value != rt_value); break;
    case EeOp::Blezl: branch_likely(state, in, rs_signed <= 0); break;
    case EeOp::Bgtzl: branch_likely(state, in, rs_signed > 0); break;

    case EeOp::Addi:
        write_gpr(state, rt,
                  add_or_fault<s32>(signed_word(state, rs), in.signed_immediate(), address));
        break;
    case EeOp::Addiu:
        write_word(state, rt, low_word(state, rs) + static_cast<u32>(in.signed_immediate()));
        break;
    case EeOp::Slti: write_gpr(state, rt, rs_signed < immediate ? 1 : 0); break;
    case EeOp::Sltiu: write_gpr(state, rt, rs_value < immediate_unsigned ? 1 : 0); break;
    case EeOp::Andi: write_gpr(state, rt, rs_value & in.immediate()); break;
    case EeOp::Ori: write_gpr(state, rt, rs_value | in.immediate()); break;
    case EeOp::Xori: write_gpr(state, rt, rs_value ^ in.immediate()); break;
    case EeOp::Lui: write_word(state, rt, in.immediate() << 16); break;
    case EeOp::Daddi: write_gpr(state, rt, add_or_fault<s64>(rs_signed, immediate, address)); break;
    case EeOp::Daddiu: write_gpr(state, rt, rs_value + immediate_unsigned); break;

    case EeOp::Lb:
        write_gpr(state, rt, static_cast<u64>(s64{static_cast<s8>(load<u8>(state, effective))}));
        break;
    case EeOp::Lh:
        write_gpr(state, rt, static_cast<u64>(s64{static_cast<s16>(load<u16>(state, effective))}));
        break;
    case EeOp::Lw: write_word(state, rt, load<u32>(state, effective)); break;
    case EeOp::Lbu: write_gpr(state, rt, load<u8>(state, effective)); break;
    case EeOp::Lhu: write_gpr(state, rt, load<u16>(state, effective)); break;
    case EeOp::Lwu: write_gpr(state, rt, load<u32>(state, effective)); break;
    case EeOp::Ld: write_gpr(state, rt, load<u64>(state, effective)); break;

    case EeOp::Lq: {
        // The manual masks the address, so LQ and SQ can't be misaligned.
        const u128 value = load<u128>(state, effective & ~15u);
        if (rt != 0) {
            state.gpr[rt] = value;
        }
        break;
    }

    case EeOp::Lwl: load_left(state, in, effective, false); break;
    case EeOp::Lwr: load_right(state, in, effective, false); break;
    case EeOp::Ldl: load_left(state, in, effective, true); break;
    case EeOp::Ldr: load_right(state, in, effective, true); break;

    case EeOp::Sb: store<u8>(state, effective, static_cast<u8>(rt_value)); break;
    case EeOp::Sh: store<u16>(state, effective, static_cast<u16>(rt_value)); break;
    case EeOp::Sw: store<u32>(state, effective, low_word(state, rt)); break;
    case EeOp::Sd: store<u64>(state, effective, rt_value); break;
    case EeOp::Sq: store<u128>(state, effective & ~15u, state.gpr[rt]); break;

    case EeOp::Swl: store_left(state, in, effective, false); break;
    case EeOp::Swr: store_right(state, in, effective, false); break;
    case EeOp::Sdl: store_left(state, in, effective, true); break;
    case EeOp::Sdr: store_right(state, in, effective, true); break;

    case EeOp::Pcpyld: {
        const u64 low = rt_value;
        const u64 high = rs_value;
        if (rd != 0) {
            state.gpr[rd].dwords = {low, high};
        }
        break;
    }

    case EeOp::Unknown: fault(address, std::format("unimplemented instruction {:#010x}", in.raw));
    }
}
