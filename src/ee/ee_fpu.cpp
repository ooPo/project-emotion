#include "ee/ee_fpu.h"

#include "common/ps2_float.h"

#include <utility>

namespace {

constexpr u32 implementation_revision = 0x00002E20; // FCR0, as a PS2 reads it (ee_probe.c)
constexpr u32 fcr31_writable = 0x0083C078;

constexpr u64 sign_extend_word(u32 value) {
    return static_cast<u64>(static_cast<s64>(static_cast<s32>(value)));
}

void clear_overflow_flags(EeState& state) {
    state.fcr31 &= ~(fcr31::overflow | fcr31::underflow);
}

void set_flag(EeState& state, bool raised, u32 cause, u32 sticky) {
    if (raised) {
        state.fcr31 |= cause | sticky;
    } else {
        state.fcr31 &= ~cause;
    }
}

void set_overflow_flags(EeState& state, const ps2_float::Result& result) {
    set_flag(state, result.overflow, fcr31::overflow, fcr31::sticky_overflow);
    set_flag(state, result.underflow, fcr31::underflow, fcr31::sticky_underflow);
}

void set_division_flags(EeState& state, const ps2_float::Result& result) {
    set_flag(state, result.invalid, fcr31::invalid, fcr31::sticky_invalid);
    set_flag(state, result.divide_by_zero, fcr31::divide_by_zero, fcr31::sticky_divide_by_zero);
}

u32 maximum_with_sign(u32 value) {
    return ps2_float::sign(value) | ps2_float::maximum;
}

// MADD.S and its relatives, as our console does them over 43,000 cases
// (docs/hardware/ee-hardware.md): the accumulator plus or minus the product, by the ordinary
// add, with its flags. Two things are the multiply's own: a product that overflows is the
// answer whatever the accumulator holds, the largest value with the product's sign, or the
// other sign when subtracting; and one that underflows adds as zero and sets only the sticky
// flag. The manual's pseudo-code has an accumulator of exponent 0xFF as an overflow and a
// zero product leaving the accumulator alone, -0 included, and a PS2 does neither.
[[gnu::always_inline]] inline u32 multiply_accumulate(EeState& state, u32 fs, u32 ft,
                                                      bool subtracting) {
    const ps2_float::Result product = ps2_float::multiply(fs, ft);

    clear_overflow_flags(state);

    if (product.overflow) {
        state.fcr31 |= fcr31::overflow | fcr31::sticky_overflow;
        return maximum_with_sign(product.value) ^ (subtracting ? ps2_float::sign_bit : 0);
    }
    if (product.underflow) {
        state.fcr31 |= fcr31::sticky_underflow;
    }

    const ps2_float::Result sum = subtracting ? ps2_float::subtract(state.acc, product.value)
                                              : ps2_float::add(state.acc, product.value);
    if (sum.overflow) {
        state.fcr31 |= fcr31::overflow | fcr31::sticky_overflow;
    }
    if (sum.underflow) {
        state.fcr31 |= fcr31::underflow | fcr31::sticky_underflow;
    }
    return sum.value;
}

// Inlined everywhere, so that each of run_fpu's copies keeps only its own case.
[[gnu::always_inline]] inline void execute(EeState& state, EeOp op, EeInstruction in) {
    const u32 rt = in.rt();
    const u32 ft_reg = in.rt();
    const u32 fs_reg = in.rd();
    const u32 fd_reg = in.sa();
    const u32 fs = state.fpr[fs_reg];
    const u32 ft = state.fpr[ft_reg];

    const auto arithmetic = [&](const ps2_float::Result& result) {
        state.fpr[fd_reg] = result.value;
        set_overflow_flags(state, result);
    };
    const auto accumulate = [&](const ps2_float::Result& result) {
        state.acc = result.value;
        set_overflow_flags(state, result);
    };
    const auto compare = [&](bool condition) {
        state.fcr31 = condition ? state.fcr31 | fcr31::condition : state.fcr31 & ~fcr31::condition;
    };

    switch (op) {
    case EeOp::Mfc1:
        if (rt != 0) {
            state.gpr[rt].dwords[0] = sign_extend_word(fs);
        }
        break;
    case EeOp::Mtc1: state.fpr[fs_reg] = state.gpr[rt].words[0]; break;
    case EeOp::Cfc1:
        if (rt != 0) {
            // Numbers 0 to 15 read FCR0 and 16 to 31 read FCR31; only 31 is written (fcr_probe.c).
            const u32 value = fs_reg >= 16 ? state.fcr31 : implementation_revision;
            state.gpr[rt].dwords[0] = sign_extend_word(value);
        }
        break;
    case EeOp::Ctc1:
        if (fs_reg == 31) {
            state.fcr31 = fcr31::fixed | (state.gpr[rt].words[0] & fcr31_writable);
        }
        break;

    case EeOp::AddS: arithmetic(ps2_float::add(fs, ft)); break;
    case EeOp::SubS: arithmetic(ps2_float::subtract(fs, ft)); break;
    case EeOp::MulS: arithmetic(ps2_float::multiply(fs, ft)); break;

    case EeOp::AddaS: accumulate(ps2_float::add(fs, ft)); break;
    case EeOp::SubaS: accumulate(ps2_float::subtract(fs, ft)); break;
    case EeOp::MulaS: accumulate(ps2_float::multiply(fs, ft)); break;

    case EeOp::DivS: {
        const ps2_float::Result result = ps2_float::divide(fs, ft);
        state.fpr[fd_reg] = result.value;
        set_division_flags(state, result);
        break;
    }
    case EeOp::SqrtS: {
        const ps2_float::Result result = ps2_float::square_root(ft);
        state.fpr[fd_reg] = result.value;
        set_division_flags(state, result);
        break;
    }
    case EeOp::RsqrtS: {
        const ps2_float::Result result = ps2_float::reciprocal_square_root(fs, ft);
        state.fpr[fd_reg] = result.value;
        set_division_flags(state, result);
        break;
    }

    case EeOp::MaddS: state.fpr[fd_reg] = multiply_accumulate(state, fs, ft, false); break;
    case EeOp::MsubS: state.fpr[fd_reg] = multiply_accumulate(state, fs, ft, true); break;
    case EeOp::MaddaS: state.acc = multiply_accumulate(state, fs, ft, false); break;
    case EeOp::MsubaS: state.acc = multiply_accumulate(state, fs, ft, true); break;

    case EeOp::AbsS:
        state.fpr[fd_reg] = fs & ~ps2_float::sign_bit;
        clear_overflow_flags(state);
        break;
    case EeOp::NegS:
        state.fpr[fd_reg] = fs ^ ps2_float::sign_bit;
        clear_overflow_flags(state);
        break;
    case EeOp::MovS: state.fpr[fd_reg] = fs; break;

    case EeOp::MaxS:
        state.fpr[fd_reg] = ps2_float::ordered_less(fs, ft) ? ft : fs;
        clear_overflow_flags(state);
        break;
    case EeOp::MinS:
        state.fpr[fd_reg] = ps2_float::ordered_less(ft, fs) ? ft : fs;
        clear_overflow_flags(state);
        break;

    case EeOp::CvtSW: state.fpr[fd_reg] = ps2_float::from_int(static_cast<s32>(fs)); break;
    case EeOp::CvtWS: state.fpr[fd_reg] = static_cast<u32>(ps2_float::to_int(fs)); break;

    case EeOp::CFS: compare(false); break;
    case EeOp::CEqS: compare(ps2_float::equal(fs, ft)); break;
    case EeOp::CLtS: compare(ps2_float::less(fs, ft)); break;
    case EeOp::CLeS: compare(!ps2_float::less(ft, fs)); break;

    default: std::unreachable();
    }
}

// The instruction fixed at compile time, so its case of the switch is all that's left.
template <EeOp op> void run_fpu(EeState& state, u32 raw) {
    execute(state, op, EeInstruction{raw});
}

} // namespace

void execute_ee_fpu(EeState& state, EeOp op, EeInstruction in) {
    execute(state, op, in);
}

EeFpuFunction ee_fpu_function(EeOp op) {
    switch (op) {
#define X(name, text)                                                                              \
    case EeOp::name: return &run_fpu<EeOp::name>;
        EE_FPU_OPS(X)
#undef X
    default: return nullptr;
    }
}
