#include "ee/ee_mmi.h"

#include "common/bits.h"

#include <algorithm>
#include <array>
#include <bit>
#include <limits>
#include <utility>

namespace {

template <class T> using Lanes = std::array<T, sizeof(u128) / sizeof(T)>;

template <class T> Lanes<T> lanes(const u128& value) {
    return std::bit_cast<Lanes<T>>(value);
}

template <class T> u128 join(const Lanes<T>& value) {
    return std::bit_cast<u128>(value);
}

// Applies `operation` to matching lanes. Lanes arrive widened, so results can't overflow.
template <class T, class Operation> u128 zip(const u128& a, const u128& b, Operation operation) {
    Lanes<T> x = lanes<T>(a);
    const Lanes<T> y = lanes<T>(b);

    for (std::size_t i = 0; i < x.size(); ++i) {
        x[i] = static_cast<T>(operation(s64{x[i]}, s64{y[i]}));
    }
    return join<T>(x);
}

template <class T, class Operation> u128 map(const u128& a, Operation operation) {
    Lanes<T> x = lanes<T>(a);

    for (T& lane : x) {
        lane = static_cast<T>(operation(s64{lane}));
    }
    return join<T>(x);
}

template <class T> s64 saturate(s64 value) {
    return std::clamp<s64>(value, std::numeric_limits<T>::min(), std::numeric_limits<T>::max());
}

constexpr s64 add(s64 a, s64 b) {
    return a + b;
}

constexpr s64 subtract(s64 a, s64 b) {
    return a - b;
}

constexpr s64 greater(s64 a, s64 b) {
    return a > b ? -1 : 0;
}

constexpr s64 equal(s64 a, s64 b) {
    return a == b ? -1 : 0;
}

constexpr s64 maximum(s64 a, s64 b) {
    return std::max(a, b);
}

constexpr s64 minimum(s64 a, s64 b) {
    return std::min(a, b);
}

template <class T> s64 add_saturated(s64 a, s64 b) {
    return saturate<T>(a + b);
}

template <class T> s64 subtract_saturated(s64 a, s64 b) {
    return saturate<T>(a - b);
}

template <class T> s64 absolute_saturated(s64 a) {
    return saturate<T>(a < 0 ? -a : a);
}

constexpr u64 sign_extend_word(u32 value) {
    return static_cast<u64>(static_cast<s64>(static_cast<s32>(value)));
}

void write_128(EeState& state, u32 reg, const u128& value) {
    if (reg != 0) {
        state.gpr[reg] = value;
    }
}

void write_64(EeState& state, u32 reg, u64 value) {
    if (reg != 0) {
        state.gpr[reg].dwords[0] = value;
    }
}

// The doubleword HI and LO hold for a lane, where the words are the two accumulators' halves.
u64 accumulator(const EeState& state, u32 lane) {
    const u32 word = lane * 2;
    return (u64{state.hi.words[word]} << 32) | state.lo.words[word];
}

u64 multiply_signed(u32 a, u32 b) {
    return static_cast<u64>(s64{static_cast<s32>(a)} * s64{static_cast<s32>(b)});
}

u64 multiply_unsigned(u32 a, u32 b) {
    return u64{a} * u64{b};
}

struct Division {
    s32 quotient;
    s32 remainder;
};

// The manual leaves division by zero undefined. These are the usual MIPS results, and need
// confirming on hardware.
Division divide(s32 dividend, s32 divisor) {
    if (divisor == 0) {
        return {dividend >= 0 ? -1 : 1, dividend};
    }
    if (dividend == std::numeric_limits<s32>::min() && divisor == -1) {
        return {dividend, 0};
    }
    return {dividend / divisor, dividend % divisor};
}

void parallel_multiply_add(EeState& state, u32 rd, u32 lane, u64 product) {
    const u64 value = product;

    state.lo.dwords[lane] = sign_extend_word(static_cast<u32>(value));
    state.hi.dwords[lane] = sign_extend_word(static_cast<u32>(value >> 32));
    if (rd != 0) {
        state.gpr[rd].dwords[lane] = value;
    }
}

// Eight halfword products, with accumulators spread across HI and LO, and even lanes in rd.
enum class HalfwordMode { Multiply, MultiplyAdd, MultiplySubtract };

void parallel_halfwords(EeState& state, EeInstruction in, HalfwordMode mode) {
    const auto a = lanes<s16>(state.gpr[in.rs()]);
    const auto b = lanes<s16>(state.gpr[in.rt()]);
    u128 result = state.gpr[in.rd()];

    for (u32 i = 0; i < a.size(); ++i) {
        u32& accumulator_word =
            ((i & 2) != 0 ? state.hi : state.lo).words[(i & 1) | ((i & 4) >> 1)];
        const auto product = static_cast<u32>(s32{a[i]} * s32{b[i]});

        switch (mode) {
        case HalfwordMode::Multiply: accumulator_word = product; break;
        case HalfwordMode::MultiplyAdd: accumulator_word += product; break;
        case HalfwordMode::MultiplySubtract: accumulator_word -= product; break;
        }

        if ((i & 1) == 0) {
            result.words[i / 2] = accumulator_word;
        }
    }

    write_128(state, in.rd(), result);
}

void horizontal_halfwords(EeState& state, EeInstruction in, bool subtracting) {
    const auto a = lanes<s16>(state.gpr[in.rs()]);
    const auto b = lanes<s16>(state.gpr[in.rt()]);
    u128 result = state.gpr[in.rd()];

    for (u32 i = 0; i < 4; ++i) {
        const s32 high = s32{a[i * 2 + 1]} * s32{b[i * 2 + 1]};
        const s32 low = s32{a[i * 2]} * s32{b[i * 2]};
        const auto value = static_cast<u32>(subtracting ? high - low : high + low);

        // Each result goes to a word of LO or HI too, and the word above it takes the product
        // of the pair's upper halfwords, inverted when subtracting, as a PS2 leaves it
        // (ps2autotests' cpu/ee_simd/muldiv): a by-product of how the sum is made.
        u128& kept = (i & 1) != 0 ? state.hi : state.lo;
        kept.words[i & 2] = value;
        kept.words[(i & 2) + 1] = static_cast<u32>(subtracting ? ~high : high);
        result.words[i] = value;
    }

    write_128(state, in.rd(), result);
}

u64 clamp_to_word(u64 value) {
    return static_cast<u64>(saturate<s32>(static_cast<s64>(value)));
}

u16 clamp_to_halfword(u32 value) {
    return static_cast<u16>(saturate<s16>(static_cast<s32>(value)));
}

u128 interleave_bytes(const Lanes<u8>& a, const Lanes<u8>& b, std::size_t start) {
    Lanes<u8> result{};

    for (std::size_t i = 0; i < 8; ++i) {
        result[i * 2] = b[start + i];
        result[i * 2 + 1] = a[start + i];
    }
    return join<u8>(result);
}

u128 interleave_halves(const Lanes<u16>& a, const Lanes<u16>& b, std::size_t start) {
    Lanes<u16> result{};

    for (std::size_t i = 0; i < 4; ++i) {
        result[i * 2] = b[start + i];
        result[i * 2 + 1] = a[start + i];
    }
    return join<u16>(result);
}

u32 extend_from_5_bits(u32 value) {
    return (bits(value, 4, 0) << 3) | (bits(value, 9, 5) << 11) | (bits(value, 14, 10) << 19) |
           (bits(value, 15, 15) << 31);
}

u32 pack_to_5_bits(u32 value) {
    return bits(value, 7, 3) | (bits(value, 15, 11) << 5) | (bits(value, 23, 19) << 10) |
           (bits(value, 31, 31) << 15);
}

// Shifts the 256-bit pair rs:rt right by SA bits, and keeps the low 128.
u128 funnel_shift(const u128& high, const u128& low, u64 shift) {
    if (shift == 0) {
        return low;
    }

    const std::array<u64, 4> pair{low.dwords[0], low.dwords[1], high.dwords[0], high.dwords[1]};
    const u64 skipped = (shift & 127) / 64;
    const u64 remaining = shift % 64;

    const auto doubleword = [&](u64 index) {
        const u64 lower = pair[index + skipped];
        const u64 upper = pair[index + skipped + 1];
        return remaining == 0 ? lower : (lower >> remaining) | (upper << (64 - remaining));
    };

    return join<u64>({doubleword(0), doubleword(1)});
}

} // namespace

void store_ee_product(EeState& state, u32 lane, u32 rd, u64 product) {
    const u64 low = sign_extend_word(static_cast<u32>(product));

    state.lo.dwords[lane] = low;
    state.hi.dwords[lane] = sign_extend_word(static_cast<u32>(product >> 32));
    write_64(state, rd, low);
}

void divide_ee_signed(EeState& state, u32 lane, s32 dividend, s32 divisor) {
    const Division result = divide(dividend, divisor);

    state.lo.dwords[lane] = sign_extend_word(static_cast<u32>(result.quotient));
    state.hi.dwords[lane] = sign_extend_word(static_cast<u32>(result.remainder));
}

void divide_ee_unsigned(EeState& state, u32 lane, u32 dividend, u32 divisor) {
    const u32 quotient = divisor == 0 ? std::numeric_limits<u32>::max() : dividend / divisor;
    const u32 remainder = divisor == 0 ? dividend : dividend % divisor;

    state.lo.dwords[lane] = sign_extend_word(quotient);
    state.hi.dwords[lane] = sign_extend_word(remainder);
}

void execute_ee_mmi(EeState& state, EeOp op, EeInstruction in) {
    const u32 rd = in.rd();
    const u128 rs = state.gpr[in.rs()];
    const u128 rt = state.gpr[in.rt()];
    const u32 sa = in.sa();

    const auto rs_h = lanes<u16>(rs);
    const auto rt_h = lanes<u16>(rt);
    const auto rs_w = lanes<u32>(rs);
    const auto rt_w = lanes<u32>(rt);

    const auto set = [&](const u128& value) { write_128(state, rd, value); };
    const auto words = [&](u32 a, u32 b, u32 c, u32 d) { set(join<u32>({a, b, c, d})); };

    const auto multiply_add_signed = [&](u32 lane) {
        const u32 word = lane * 2;
        parallel_multiply_add(state, rd, lane,
                              accumulator(state, lane) + multiply_signed(rs_w[word], rt_w[word]));
    };
    const auto multiply_add_unsigned = [&](u32 lane) {
        const u32 word = lane * 2;
        parallel_multiply_add(state, rd, lane,
                              accumulator(state, lane) + multiply_unsigned(rs_w[word], rt_w[word]));
    };
    const auto multiply_subtract_signed = [&](u32 lane) {
        const u32 word = lane * 2;
        parallel_multiply_add(state, rd, lane,
                              accumulator(state, lane) - multiply_signed(rs_w[word], rt_w[word]));
    };

    switch (op) {
    case EeOp::Madd:
        store_ee_product(state, 0, rd, accumulator(state, 0) + multiply_signed(rs_w[0], rt_w[0]));
        break;
    case EeOp::Maddu:
        store_ee_product(state, 0, rd, accumulator(state, 0) + multiply_unsigned(rs_w[0], rt_w[0]));
        break;
    case EeOp::Madd1:
        store_ee_product(state, 1, rd, accumulator(state, 1) + multiply_signed(rs_w[0], rt_w[0]));
        break;
    case EeOp::Maddu1:
        store_ee_product(state, 1, rd, accumulator(state, 1) + multiply_unsigned(rs_w[0], rt_w[0]));
        break;
    case EeOp::Mult1: store_ee_product(state, 1, rd, multiply_signed(rs_w[0], rt_w[0])); break;
    case EeOp::Multu1: store_ee_product(state, 1, rd, multiply_unsigned(rs_w[0], rt_w[0])); break;
    case EeOp::Div1:
        divide_ee_signed(state, 1, static_cast<s32>(rs_w[0]), static_cast<s32>(rt_w[0]));
        break;
    case EeOp::Divu1: divide_ee_unsigned(state, 1, rs_w[0], rt_w[0]); break;

    case EeOp::Mfhi1: write_64(state, rd, state.hi.dwords[1]); break;
    case EeOp::Mflo1: write_64(state, rd, state.lo.dwords[1]); break;
    case EeOp::Mthi1: state.hi.dwords[1] = rs.dwords[0]; break;
    case EeOp::Mtlo1: state.lo.dwords[1] = rs.dwords[0]; break;

    case EeOp::Plzcw: {
        const auto count = [](u32 value) {
            const u32 same = (value >> 31) != 0 ? ~value : value;
            return static_cast<u32>(std::countl_zero(same)) - 1;
        };
        write_64(state, rd, (u64{count(rs_w[1])} << 32) | count(rs_w[0]));
        break;
    }

    case EeOp::Psllh: set(map<u16>(rt, [&](s64 x) { return x << (sa & 15); })); break;
    case EeOp::Psrlh: set(map<u16>(rt, [&](s64 x) { return x >> (sa & 15); })); break;
    case EeOp::Psrah: set(map<s16>(rt, [&](s64 x) { return x >> (sa & 15); })); break;
    case EeOp::Psllw: set(map<u32>(rt, [&](s64 x) { return x << sa; })); break;
    case EeOp::Psrlw: set(map<u32>(rt, [&](s64 x) { return x >> sa; })); break;
    case EeOp::Psraw: set(map<s32>(rt, [&](s64 x) { return x >> sa; })); break;

    case EeOp::Psllvw:
        set(join<u64>({sign_extend_word(rt_w[0] << (rs_w[0] & 31)),
                       sign_extend_word(rt_w[2] << (rs_w[2] & 31))}));
        break;
    case EeOp::Psrlvw:
        set(join<u64>({sign_extend_word(rt_w[0] >> (rs_w[0] & 31)),
                       sign_extend_word(rt_w[2] >> (rs_w[2] & 31))}));
        break;
    case EeOp::Psravw:
        set(join<u64>(
            {sign_extend_word(static_cast<u32>(static_cast<s32>(rt_w[0]) >> (rs_w[0] & 31))),
             sign_extend_word(static_cast<u32>(static_cast<s32>(rt_w[2]) >> (rs_w[2] & 31)))}));
        break;

    case EeOp::Paddw: set(zip<u32>(rs, rt, add)); break;
    case EeOp::Paddh: set(zip<u16>(rs, rt, add)); break;
    case EeOp::Paddb: set(zip<u8>(rs, rt, add)); break;
    case EeOp::Psubw: set(zip<u32>(rs, rt, subtract)); break;
    case EeOp::Psubh: set(zip<u16>(rs, rt, subtract)); break;
    case EeOp::Psubb: set(zip<u8>(rs, rt, subtract)); break;

    case EeOp::Paddsw: set(zip<s32>(rs, rt, add_saturated<s32>)); break;
    case EeOp::Paddsh: set(zip<s16>(rs, rt, add_saturated<s16>)); break;
    case EeOp::Paddsb: set(zip<s8>(rs, rt, add_saturated<s8>)); break;
    case EeOp::Psubsw: set(zip<s32>(rs, rt, subtract_saturated<s32>)); break;
    case EeOp::Psubsh: set(zip<s16>(rs, rt, subtract_saturated<s16>)); break;
    case EeOp::Psubsb: set(zip<s8>(rs, rt, subtract_saturated<s8>)); break;

    case EeOp::Padduw: set(zip<u32>(rs, rt, add_saturated<u32>)); break;
    case EeOp::Padduh: set(zip<u16>(rs, rt, add_saturated<u16>)); break;
    case EeOp::Paddub: set(zip<u8>(rs, rt, add_saturated<u8>)); break;
    case EeOp::Psubuw: set(zip<u32>(rs, rt, subtract_saturated<u32>)); break;
    case EeOp::Psubuh: set(zip<u16>(rs, rt, subtract_saturated<u16>)); break;
    case EeOp::Psubub: set(zip<u8>(rs, rt, subtract_saturated<u8>)); break;

    case EeOp::Padsbh: {
        const u128 subtracted = zip<u16>(rs, rt, subtract);
        const u128 added = zip<u16>(rs, rt, add);
        set(join<u64>({subtracted.dwords[0], added.dwords[1]}));
        break;
    }

    case EeOp::Pcgtw: set(zip<s32>(rs, rt, greater)); break;
    case EeOp::Pcgth: set(zip<s16>(rs, rt, greater)); break;
    case EeOp::Pcgtb: set(zip<s8>(rs, rt, greater)); break;
    case EeOp::Pceqw: set(zip<u32>(rs, rt, equal)); break;
    case EeOp::Pceqh: set(zip<u16>(rs, rt, equal)); break;
    case EeOp::Pceqb: set(zip<u8>(rs, rt, equal)); break;
    case EeOp::Pmaxw: set(zip<s32>(rs, rt, maximum)); break;
    case EeOp::Pmaxh: set(zip<s16>(rs, rt, maximum)); break;
    case EeOp::Pminw: set(zip<s32>(rs, rt, minimum)); break;
    case EeOp::Pminh: set(zip<s16>(rs, rt, minimum)); break;

    case EeOp::Pabsw: set(map<s32>(rt, absolute_saturated<s32>)); break;
    case EeOp::Pabsh: set(map<s16>(rt, absolute_saturated<s16>)); break;

    case EeOp::Pand:
        set(join<u64>({rs.dwords[0] & rt.dwords[0], rs.dwords[1] & rt.dwords[1]}));
        break;
    case EeOp::Por:
        set(join<u64>({rs.dwords[0] | rt.dwords[0], rs.dwords[1] | rt.dwords[1]}));
        break;
    case EeOp::Pxor:
        set(join<u64>({rs.dwords[0] ^ rt.dwords[0], rs.dwords[1] ^ rt.dwords[1]}));
        break;
    case EeOp::Pnor:
        set(join<u64>({~(rs.dwords[0] | rt.dwords[0]), ~(rs.dwords[1] | rt.dwords[1])}));
        break;

    case EeOp::Pextlb: set(interleave_bytes(lanes<u8>(rs), lanes<u8>(rt), 0)); break;
    case EeOp::Pextub: set(interleave_bytes(lanes<u8>(rs), lanes<u8>(rt), 8)); break;
    case EeOp::Pextlh: set(interleave_halves(rs_h, rt_h, 0)); break;
    case EeOp::Pextuh: set(interleave_halves(rs_h, rt_h, 4)); break;
    case EeOp::Pextlw: words(rt_w[0], rs_w[0], rt_w[1], rs_w[1]); break;
    case EeOp::Pextuw: words(rt_w[2], rs_w[2], rt_w[3], rs_w[3]); break;

    case EeOp::Ppacb: {
        const auto a = lanes<u8>(rs);
        const auto b = lanes<u8>(rt);
        Lanes<u8> result{};
        for (std::size_t i = 0; i < 8; ++i) {
            result[i] = b[i * 2];
            result[i + 8] = a[i * 2];
        }
        set(join<u8>(result));
        break;
    }
    case EeOp::Ppach:
        set(join<u16>({rt_h[0], rt_h[2], rt_h[4], rt_h[6], rs_h[0], rs_h[2], rs_h[4], rs_h[6]}));
        break;
    case EeOp::Ppacw: words(rt_w[0], rt_w[2], rs_w[0], rs_w[2]); break;

    case EeOp::Pext5:
        set(map<u32>(rt, [](s64 x) { return extend_from_5_bits(static_cast<u32>(x)); }));
        break;
    case EeOp::Ppac5:
        set(map<u32>(rt, [](s64 x) { return pack_to_5_bits(static_cast<u32>(x)); }));
        break;

    case EeOp::Pcpyld: set(join<u64>({rt.dwords[0], rs.dwords[0]})); break;
    case EeOp::Pcpyud: set(join<u64>({rs.dwords[1], rt.dwords[1]})); break;
    case EeOp::Pcpyh:
        set(join<u16>({rt_h[0], rt_h[0], rt_h[0], rt_h[0], rt_h[4], rt_h[4], rt_h[4], rt_h[4]}));
        break;

    case EeOp::Pexch:
        set(join<u16>({rt_h[0], rt_h[2], rt_h[1], rt_h[3], rt_h[4], rt_h[6], rt_h[5], rt_h[7]}));
        break;
    case EeOp::Pexeh:
        set(join<u16>({rt_h[2], rt_h[1], rt_h[0], rt_h[3], rt_h[6], rt_h[5], rt_h[4], rt_h[7]}));
        break;
    case EeOp::Prevh:
        set(join<u16>({rt_h[3], rt_h[2], rt_h[1], rt_h[0], rt_h[7], rt_h[6], rt_h[5], rt_h[4]}));
        break;
    case EeOp::Pexcw: words(rt_w[0], rt_w[2], rt_w[1], rt_w[3]); break;
    case EeOp::Pexew: words(rt_w[2], rt_w[1], rt_w[0], rt_w[3]); break;
    case EeOp::Prot3w: words(rt_w[1], rt_w[2], rt_w[0], rt_w[3]); break;

    case EeOp::Pinth:
        set(join<u16>({rt_h[0], rs_h[4], rt_h[1], rs_h[5], rt_h[2], rs_h[6], rt_h[3], rs_h[7]}));
        break;
    case EeOp::Pinteh:
        set(join<u16>({rt_h[0], rs_h[0], rt_h[2], rs_h[2], rt_h[4], rs_h[4], rt_h[6], rs_h[6]}));
        break;

    case EeOp::Qfsrv: set(funnel_shift(rs, rt, state.sa * 8)); break; // SA counts bytes

    case EeOp::Pmfhi: set(state.hi); break;
    case EeOp::Pmflo: set(state.lo); break;
    case EeOp::Pmthi: state.hi = rs; break;
    case EeOp::Pmtlo: state.lo = rs; break;

    case EeOp::PmfhlLw: {
        const auto hi = lanes<u32>(state.hi);
        const auto lo = lanes<u32>(state.lo);
        words(lo[0], hi[0], lo[2], hi[2]);
        break;
    }
    case EeOp::PmfhlUw: {
        const auto hi = lanes<u32>(state.hi);
        const auto lo = lanes<u32>(state.lo);
        words(lo[1], hi[1], lo[3], hi[3]);
        break;
    }
    case EeOp::PmfhlSlw:
        set(join<u64>(
            {clamp_to_word(accumulator(state, 0)), clamp_to_word(accumulator(state, 1))}));
        break;
    case EeOp::PmfhlLh: {
        const auto hi = lanes<u16>(state.hi);
        const auto lo = lanes<u16>(state.lo);
        set(join<u16>({lo[0], lo[2], hi[0], hi[2], lo[4], lo[6], hi[4], hi[6]}));
        break;
    }
    case EeOp::PmfhlSh: {
        const auto hi = lanes<u32>(state.hi);
        const auto lo = lanes<u32>(state.lo);
        set(join<u16>({clamp_to_halfword(lo[0]), clamp_to_halfword(lo[1]), clamp_to_halfword(hi[0]),
                       clamp_to_halfword(hi[1]), clamp_to_halfword(lo[2]), clamp_to_halfword(lo[3]),
                       clamp_to_halfword(hi[2]), clamp_to_halfword(hi[3])}));
        break;
    }
    case EeOp::PmthlLw:
        state.lo.words[0] = rs_w[0];
        state.hi.words[0] = rs_w[1];
        state.lo.words[2] = rs_w[2];
        state.hi.words[2] = rs_w[3];
        break;

    case EeOp::Pmaddw:
        multiply_add_signed(0);
        multiply_add_signed(1);
        break;
    case EeOp::Pmadduw:
        multiply_add_unsigned(0);
        multiply_add_unsigned(1);
        break;
    case EeOp::Pmsubw:
        multiply_subtract_signed(0);
        multiply_subtract_signed(1);
        break;
    case EeOp::Pmultw:
        parallel_multiply_add(state, rd, 0, multiply_signed(rs_w[0], rt_w[0]));
        parallel_multiply_add(state, rd, 1, multiply_signed(rs_w[2], rt_w[2]));
        break;
    case EeOp::Pmultuw:
        parallel_multiply_add(state, rd, 0, multiply_unsigned(rs_w[0], rt_w[0]));
        parallel_multiply_add(state, rd, 1, multiply_unsigned(rs_w[2], rt_w[2]));
        break;

    case EeOp::Pdivw:
        divide_ee_signed(state, 0, static_cast<s32>(rs_w[0]), static_cast<s32>(rt_w[0]));
        divide_ee_signed(state, 1, static_cast<s32>(rs_w[2]), static_cast<s32>(rt_w[2]));
        break;
    case EeOp::Pdivuw:
        divide_ee_unsigned(state, 0, rs_w[0], rt_w[0]);
        divide_ee_unsigned(state, 1, rs_w[2], rt_w[2]);
        break;
    case EeOp::Pdivbw: {
        const auto divisor = static_cast<s16>(rt_h[0]);
        for (u32 i = 0; i < 4; ++i) {
            const Division result = divide(static_cast<s32>(rs_w[i]), divisor);
            state.lo.words[i] = static_cast<u32>(result.quotient);
            // The whole remainder: by zero it's the dividend, all 32 bits of it on a PS2.
            state.hi.words[i] = static_cast<u32>(result.remainder);
        }
        break;
    }

    case EeOp::Pmaddh: parallel_halfwords(state, in, HalfwordMode::MultiplyAdd); break;
    case EeOp::Pmsubh: parallel_halfwords(state, in, HalfwordMode::MultiplySubtract); break;
    case EeOp::Pmulth: parallel_halfwords(state, in, HalfwordMode::Multiply); break;
    case EeOp::Phmadh: horizontal_halfwords(state, in, false); break;
    case EeOp::Phmsbh: horizontal_halfwords(state, in, true); break;

    default: std::unreachable();
    }
}
