#include "vu/vu_arithmetic.h"

#include "common/bits.h"
#include "common/ps2_float.h"
#include "common/ps2_float_vector.h"
#include "vu/vector_unit.h"

#include <array>
#if defined(__x86_64__)
#include <emmintrin.h>
#endif
#include <cmath>
#include <limits>

namespace {

bool exact_floats = true;

constexpr u32 status_zero = 1u << 0;
constexpr u32 status_sign = 1u << 1;
constexpr u32 status_underflow = 1u << 2;
constexpr u32 status_overflow = 1u << 3;
constexpr u32 status_invalid = 1u << 4;
constexpr u32 status_divide = 1u << 5;
constexpr u32 status_sticky_shift = 6;

constexpr u32 status_mac_bits = 0xF;

constexpr u32 clip_flag_bits = 0xFFFFFF;
constexpr u32 clip_shift = 6;

constexpr u32 random_mantissa_mask = 0x7FFFFF;
constexpr u32 random_exponent = 0x3F800000;

using Operation = VuOperation;
using Second = VuSecond;

enum class Destination { Register, Accumulator };

constexpr bool has_lane(u32 dest, u32 lane) {
    return ((dest >> (3 - lane)) & 1) != 0;
}

// Collects flags from the lanes of one instruction.
class Flags {
public:
    void record(u32 lane, const ps2_float::Result& result) {
        record(lane, result.value, result.underflow, result.overflow);
    }

    void record(u32 lane, u32 value, bool underflow, bool overflow) {
        const u32 bit_for_lane = 1u << (3 - lane);

        if (ps2_float::is_zero(value)) {
            mac_ |= bit_for_lane;
        }
        if (ps2_float::sign(value) != 0) {
            mac_ |= bit_for_lane << 4;
        }
        if (underflow) {
            mac_ |= bit_for_lane << 8;
        }
        if (overflow) {
            mac_ |= bit_for_lane << 12;
        }
    }

    // A multiply inside a multiply-add only reaches the sticky flags, from the lanes it wrote.
    void record_products(const ps2_float::Results4& products, u32 dest) {
        for (u32 lane = 0; lane < 4; ++lane) {
            if (has_lane(dest, lane)) {
                const u32 bit = 1u << lane;
                record_product(ps2_float::Result{.value = products.value[lane],
                                                 .overflow = (products.overflow & bit) != 0,
                                                 .underflow = (products.underflow & bit) != 0});
            }
        }
    }

    void record_product(const ps2_float::Result& result) {
        if (ps2_float::is_zero(result.value)) {
            sticky_ |= status_zero;
        }
        if (ps2_float::sign(result.value) != 0) {
            sticky_ |= status_sign;
        }
        if (result.underflow) {
            sticky_ |= status_underflow;
        }
        if (result.overflow) {
            sticky_ |= status_overflow;
        }
    }

    void store(VuRegisters& registers) const {
        u32 current = 0;
        current |= (mac_ & 0x000F) != 0 ? status_zero : 0;
        current |= (mac_ & 0x00F0) != 0 ? status_sign : 0;
        current |= (mac_ & 0x0F00) != 0 ? status_underflow : 0;
        current |= (mac_ & 0xF000) != 0 ? status_overflow : 0;

        registers.mac = mac_;
        registers.status = (registers.status & ~status_mac_bits) | current |
                           ((current | sticky_) << status_sticky_shift);
    }

private:
    u32 mac_ = 0;
    u32 sticky_ = 0;
};

template <Operation operation>
ps2_float::Result calculate(u32 accumulator, u32 a, u32 b, Flags& flags) {
    switch (operation) {
    case Operation::Add: return ps2_float::add(a, b);
    case Operation::Subtract: return ps2_float::subtract(a, b);
    case Operation::Multiply: return ps2_float::multiply(a, b);
    case Operation::MultiplyAdd: {
        const ps2_float::Result product = ps2_float::multiply(a, b);
        flags.record_product(product);
        return ps2_float::add(accumulator, product.value);
    }
    case Operation::MultiplySubtract: {
        const ps2_float::Result product = ps2_float::multiply(a, b);
        flags.record_product(product);
        return ps2_float::subtract(accumulator, product.value);
    }
    }
    return {};
}

using Fields = VuFields;

// A template, so that each instruction gets a loop of its own with no choices left in it. This
// is most of what VU1 spends its time on.
template <Operation operation, Second second, Destination destination>
void arithmetic(VectorUnit& unit, const Fields& f) {
    VuRegisters& registers = unit.registers();

    const VuVector& a = registers.vf[f.fs];
    const VuVector& b = registers.vf[f.ft];

    // The second operand for every lane, and all four lanes at once. Lanes outside DEST are
    // worked out too, but nothing of them is kept.
    ps2_float::Lanes other;
    for (u32 lane = 0; lane < 4; ++lane) {
        if constexpr (second == Second::Register) {
            other[lane] = b[lane];
        } else if constexpr (second == Second::Broadcast) {
            other[lane] = b[f.broadcast];
        } else if constexpr (second == Second::I) {
            other[lane] = registers.i;
        } else {
            other[lane] = registers.q;
        }
    }

    Flags flags;
    ps2_float::Results4 results;
    if constexpr (operation == Operation::Add) {
        results = ps2_float::add4(a, other);
    } else if constexpr (operation == Operation::Subtract) {
        results = ps2_float::subtract4(a, other);
    } else if constexpr (operation == Operation::Multiply) {
        results = ps2_float::multiply4(a, other);
    } else {
        const ps2_float::Results4 products = ps2_float::multiply4(a, other);
        flags.record_products(products, f.dest);
        results = operation == Operation::MultiplyAdd
                      ? ps2_float::add4(registers.acc, products.value)
                      : ps2_float::subtract4(registers.acc, products.value);
    }

    constexpr bool to_accumulator = destination == Destination::Accumulator;
    VuVector result = to_accumulator ? registers.acc : registers.vf[f.fd];
    for (u32 lane = 0; lane < 4; ++lane) {
        if (has_lane(f.dest, lane)) {
            const u32 bit = 1u << lane;
            result[lane] = results.value[lane];
            flags.record(lane, results.value[lane], (results.underflow & bit) != 0,
                         (results.overflow & bit) != 0);
        }
    }

    if constexpr (to_accumulator) {
        registers.acc = result;
    } else {
        unit.write_float(f.fd, result);
    }
    flags.store(registers);
}

#if defined(__x86_64__)

// The same with the host's SIMD, in the rounding that host_float::Ps2Rounding sets, which a run
// must set first. PS2 floats have no infinities or denormals: exponent 255 is just large, so it's
// clamped to the host's largest, and exponent 0 is zero. Rounding toward zero gives the largest
// value on overflow, as the PS2 clamps. Results can differ from the exact path's in the last
// place, where the PS2 keeps fewer guard bits, and underflow is flagged only where a result of
// non-zero operands came out zero.
__m128i to_host(__m128i value) {
    const __m128i sign = _mm_and_si128(value, _mm_set1_epi32(static_cast<int>(0x80000000)));
    const __m128i exponent = _mm_and_si128(value, _mm_set1_epi32(0x7F800000));
    const __m128i zero = _mm_cmpeq_epi32(exponent, _mm_setzero_si128());
    const __m128i huge = _mm_cmpeq_epi32(exponent, _mm_set1_epi32(0x7F800000));
    const __m128i largest = _mm_or_si128(sign, _mm_set1_epi32(0x7F7FFFFF));
    value = _mm_or_si128(_mm_andnot_si128(zero, value), _mm_and_si128(zero, sign));
    return _mm_or_si128(_mm_andnot_si128(huge, value), _mm_and_si128(huge, largest));
}

__m128i load_lanes(const VuVector& lanes) {
    return _mm_loadu_si128(reinterpret_cast<const __m128i*>(lanes.data()));
}

// A lane mask from movemask's order, lane 0 lowest, to the VU's, X highest.
constexpr u32 vu_lane_order(u32 lanes) {
    return ((lanes & 1) << 3) | ((lanes & 2) << 1) | ((lanes & 4) >> 1) | ((lanes & 8) >> 3);
}

struct FastFlags {
    u32 zero;
    u32 sign;
    u32 underflow;
    u32 overflow;
};

// A result's flags, VU lane order, from the result and whether each lane's operands were both
// non-zero, which a zero result then means underflowed.
FastFlags fast_flags(__m128i result, __m128i operands_nonzero) {
    const __m128i exponent = _mm_and_si128(result, _mm_set1_epi32(0x7F800000));
    const __m128i zero = _mm_cmpeq_epi32(exponent, _mm_setzero_si128());
    const __m128i magnitude = _mm_and_si128(result, _mm_set1_epi32(0x7FFFFFFF));
    const __m128i over = _mm_cmpeq_epi32(magnitude, _mm_set1_epi32(0x7F7FFFFF));
    const __m128i under = _mm_and_si128(zero, operands_nonzero);
    const auto mask = [](__m128i lanes) {
        return vu_lane_order(static_cast<u32>(_mm_movemask_ps(_mm_castsi128_ps(lanes))));
    };
    return {mask(zero), mask(result), mask(under), mask(over)};
}

__m128i nonzero(__m128 value) {
    return _mm_castps_si128(_mm_cmpneq_ps(value, _mm_setzero_ps()));
}

// Lanes where a sum of non-zero operands could only be zero by underflowing: not where they
// cancel exactly, which gives zero without it.
__m128i sum_could_underflow(__m128 a, __m128 b) {
    const __m128i cancel = _mm_castps_si128(_mm_cmpeq_ps(a, _mm_sub_ps(_mm_setzero_ps(), b)));
    return _mm_andnot_si128(cancel, _mm_and_si128(nonzero(a), nonzero(b)));
}

template <Operation operation, Second second, Destination destination>
void arithmetic_fast(VectorUnit& unit, const Fields& f) {
    VuRegisters& registers = unit.registers();

    const __m128 a = _mm_castsi128_ps(to_host(load_lanes(registers.vf[f.fs])));
    __m128 b;
    if constexpr (second == Second::Register) {
        b = _mm_castsi128_ps(to_host(load_lanes(registers.vf[f.ft])));
    } else {
        u32 value;
        if constexpr (second == Second::Broadcast) {
            value = registers.vf[f.ft][f.broadcast];
        } else if constexpr (second == Second::I) {
            value = registers.i;
        } else {
            value = registers.q;
        }
        b = _mm_castsi128_ps(to_host(_mm_set1_epi32(static_cast<int>(value))));
    }

    const u32 dest = f.dest;
    u32 sticky = 0;
    __m128 result;
    __m128i operands_nonzero;
    if constexpr (operation == Operation::Add) {
        operands_nonzero = sum_could_underflow(a, b);
        result = _mm_add_ps(a, b);
    } else if constexpr (operation == Operation::Subtract) {
        const __m128 negative = _mm_sub_ps(_mm_setzero_ps(), b);
        operands_nonzero = sum_could_underflow(a, negative);
        result = _mm_add_ps(a, negative);
    } else if constexpr (operation == Operation::Multiply) {
        operands_nonzero = _mm_and_si128(nonzero(a), nonzero(b));
        result = _mm_mul_ps(a, b);
    } else {
        // A multiply inside a multiply-add only reaches the sticky flags, from the lanes it wrote.
        const __m128 product = _mm_mul_ps(a, b);
        const FastFlags products =
            fast_flags(_mm_castps_si128(product), _mm_and_si128(nonzero(a), nonzero(b)));
        sticky = ((products.zero & dest) != 0 ? status_zero : 0) |
                 ((products.sign & dest) != 0 ? status_sign : 0) |
                 ((products.underflow & dest) != 0 ? status_underflow : 0) |
                 ((products.overflow & dest) != 0 ? status_overflow : 0);
        const __m128 accumulator = _mm_castsi128_ps(to_host(load_lanes(registers.acc)));
        const __m128 term =
            operation == Operation::MultiplyAdd ? product : _mm_sub_ps(_mm_setzero_ps(), product);
        operands_nonzero = sum_could_underflow(accumulator, term);
        result = _mm_add_ps(accumulator, term);
    }

    const __m128i value = _mm_castps_si128(result);
    const FastFlags flags = fast_flags(value, operands_nonzero);

    // Only the lanes in DEST change, and only they set flags.
    VuVector& target = destination == Destination::Accumulator ? registers.acc : registers.vf[f.fd];
    const __m128i chosen = _mm_cmpeq_epi32(
        _mm_and_si128(_mm_set1_epi32(static_cast<int>(dest)), _mm_set_epi32(1, 2, 4, 8)),
        _mm_set_epi32(1, 2, 4, 8));
    if (destination == Destination::Accumulator || f.fd != 0) {
        const __m128i kept = load_lanes(target);
        _mm_storeu_si128(
            reinterpret_cast<__m128i*>(target.data()),
            _mm_or_si128(_mm_and_si128(chosen, value), _mm_andnot_si128(chosen, kept)));
    }

    const u32 mac = (flags.zero & dest) | ((flags.sign & dest) << 4) |
                    ((flags.underflow & dest) << 8) | ((flags.overflow & dest) << 12);
    const u32 current =
        ((mac & 0x000F) != 0 ? status_zero : 0) | ((mac & 0x00F0) != 0 ? status_sign : 0) |
        ((mac & 0x0F00) != 0 ? status_underflow : 0) | ((mac & 0xF000) != 0 ? status_overflow : 0);
    registers.mac = mac;
    registers.status = (registers.status & ~status_mac_bits) | current |
                       ((current | sticky) << status_sticky_shift);
}

#endif

void outer_product(VectorUnit& unit, const Fields& f, bool to_accumulator) {
    VuRegisters& registers = unit.registers();

    const VuVector& a = registers.vf[f.fs];
    const VuVector& b = registers.vf[f.ft];

    constexpr std::array<u32, 3> first = {1, 2, 0};
    constexpr std::array<u32, 3> second = {2, 0, 1};

    VuVector result = to_accumulator ? registers.acc : registers.vf[f.fd];
    Flags flags;

    for (u32 lane = 0; lane < 3; ++lane) {
        const ps2_float::Result value =
            to_accumulator ? calculate<Operation::Multiply>(registers.acc[lane], a[first[lane]],
                                                            b[second[lane]], flags)
                           : calculate<Operation::MultiplySubtract>(
                                 registers.acc[lane], a[first[lane]], b[second[lane]], flags);
        result[lane] = value.value;
        flags.record(lane, value);
    }

    if (to_accumulator) {
        registers.acc = result;
    } else {
        unit.write_float(f.fd, result);
    }
    flags.store(registers);
}

template <class Choose> void masked_result(VectorUnit& unit, u32 reg, u32 dest, Choose choose) {
    VuVector result = unit.registers().vf[reg];

    for (u32 lane = 0; lane < 4; ++lane) {
        if (has_lane(dest, lane)) {
            result[lane] = choose(lane);
        }
    }
    unit.write_float(reg, result);
}

void maximum(VectorUnit& unit, const Fields& f, Second second, bool want_larger) {
    VuRegisters& registers = unit.registers();
    const VuVector a = registers.vf[f.fs];
    const VuVector b = registers.vf[f.ft];

    masked_result(unit, f.fd, f.dest, [&](u32 lane) {
        const u32 other = second == Second::Register    ? b[lane]
                          : second == Second::Broadcast ? b[f.broadcast]
                                                        : registers.i;
        const bool a_is_smaller = ps2_float::ordered_less(a[lane], other);
        return a_is_smaller == want_larger ? other : a[lane];
    });
}

// Scales a fixed-point value to float, truncating.
u32 integer_to_float(u32 value, u32 fraction_bits) {
    const u32 converted = ps2_float::from_int(static_cast<s32>(value));
    const u32 exponent = ps2_float::exponent(converted);

    if (exponent <= fraction_bits) {
        return ps2_float::sign(converted);
    }
    return (converted & 0x807FFFFF) | ((exponent - fraction_bits) << 23);
}

u32 float_to_integer(u32 value, u32 fraction_bits) {
    if (ps2_float::is_zero(value)) {
        return 0;
    }

    const auto mantissa = static_cast<double>((value & 0x7FFFFF) | 0x800000);
    const int exponent =
        static_cast<int>(ps2_float::exponent(value)) - 150 + static_cast<int>(fraction_bits);
    const double scaled = std::trunc(std::ldexp(mantissa, exponent));

    constexpr double largest = std::numeric_limits<s32>::max();
    const double limited = std::min(scaled, largest);
    const auto magnitude = static_cast<s32>(limited);

    if (ps2_float::sign(value) != 0) {
        return scaled > largest ? 0x80000000 : static_cast<u32>(-magnitude);
    }
    return static_cast<u32>(magnitude);
}

void clip(VuRegisters& registers, const Fields& f) {
    const VuVector& v = registers.vf[f.fs];
    const u32 limit = registers.vf[f.ft][3] & ~ps2_float::sign_bit;
    const u32 negative_limit = limit | ps2_float::sign_bit;

    u32 flags = 0;
    for (u32 lane = 0; lane < 3; ++lane) {
        if (ps2_float::less(limit, v[lane])) {
            flags |= 1u << (lane * 2);
        }
        if (ps2_float::less(v[lane], negative_limit)) {
            flags |= 2u << (lane * 2);
        }
    }

    registers.clipping = ((registers.clipping << clip_shift) | flags) & clip_flag_bits;
}

void store_division_flags(VuRegisters& registers, const ps2_float::Result& result,
                          bool clear_divide) {
    const u32 current =
        (result.invalid ? status_invalid : 0) | (result.divide_by_zero ? status_divide : 0);

    registers.status = (registers.status & ~(status_invalid | status_divide)) | current |
                       (current << status_sticky_shift);
    if (clear_divide) {
        registers.status &= ~status_divide;
    }
}

// R steps as an M-series generator. The manual doesn't give its taps, so these come from memory
// of PCSX2, and need confirming on hardware.
u32 next_random(u32 value) {
    const u32 feedback = ((value >> 4) ^ (value >> 22)) & 1;
    return ((value << 1) ^ feedback) & random_mantissa_mask;
}

// Each instruction as a function of its fields, which decode_vu_upper() picks once.
template <Second second, bool want_larger> void maximum_of(VectorUnit& unit, const Fields& f) {
    maximum(unit, f, second, want_larger);
}

template <bool to_accumulator> void outer_product_of(VectorUnit& unit, const Fields& f) {
    outer_product(unit, f, to_accumulator);
}

constexpr std::array<u32, 4> fixed_point_fractions = {0, 4, 12, 15};

void integer_to_float_of(VectorUnit& unit, const Fields& f) { // ITOF0 to ITOF15
    const VuVector source = unit.registers().vf[f.fs];
    masked_result(unit, f.ft, f.dest, [&](u32 lane) {
        return integer_to_float(source[lane], fixed_point_fractions[f.broadcast]);
    });
}

void float_to_integer_of(VectorUnit& unit, const Fields& f) { // FTOI0 to FTOI15
    const VuVector source = unit.registers().vf[f.fs];
    masked_result(unit, f.ft, f.dest, [&](u32 lane) {
        return float_to_integer(source[lane], fixed_point_fractions[f.broadcast]);
    });
}

void absolute(VectorUnit& unit, const Fields& f) {
    const VuVector source = unit.registers().vf[f.fs];
    masked_result(unit, f.ft, f.dest,
                  [&](u32 lane) { return source[lane] & ~ps2_float::sign_bit; });
}

void clip_of(VectorUnit& unit, const Fields& f) {
    clip(unit.registers(), f);
}

// DIV, SQRT and RSQRT name one lane of each operand, in the bits DEST otherwise holds.
u32 fs_lane(const Fields& f) {
    return f.dest & 3;
}
u32 ft_lane(const Fields& f) {
    return f.dest >> 2;
}

void divide_of(VectorUnit& unit, const Fields& f) {
    VuRegisters& registers = unit.registers();
    const ps2_float::Result result =
        ps2_float::divide(registers.vf[f.fs][fs_lane(f)], registers.vf[f.ft][ft_lane(f)]);
    registers.q = result.value;
    store_division_flags(registers, result, false);
}

void square_root_of(VectorUnit& unit, const Fields& f) {
    VuRegisters& registers = unit.registers();
    const ps2_float::Result result = ps2_float::square_root(registers.vf[f.ft][ft_lane(f)]);
    registers.q = result.value;
    store_division_flags(registers, result, true);
}

void reciprocal_square_root_of(VectorUnit& unit, const Fields& f) {
    VuRegisters& registers = unit.registers();
    const ps2_float::Result result = ps2_float::reciprocal_square_root(
        registers.vf[f.fs][fs_lane(f)], registers.vf[f.ft][ft_lane(f)]);
    registers.q = result.value;
    store_division_flags(registers, result, false);
}

void wait_q(VectorUnit&, const Fields&) {} // Division finishes at once

void random_get(VectorUnit& unit, const Fields& f) { // RGET
    VuRegisters& registers = unit.registers();
    masked_result(unit, f.ft, f.dest, [&](u32) { return registers.r | random_exponent; });
}

void random_next(VectorUnit& unit, const Fields& f) { // RNEXT
    unit.registers().r = next_random(unit.registers().r);
    random_get(unit, f);
}

void random_init(VectorUnit& unit, const Fields& f) { // RINIT
    VuRegisters& registers = unit.registers();
    registers.r = registers.vf[f.fs][fs_lane(f)] & random_mantissa_mask;
}

void random_xor(VectorUnit& unit, const Fields& f) { // RXOR
    VuRegisters& registers = unit.registers();
    registers.r = (registers.r ^ registers.vf[f.fs][fs_lane(f)]) & random_mantissa_mask;
}

// Exact, or with the host's SIMD, as chosen when it's decoded.
template <Operation operation, Second second, Destination destination> VuUpperFn op() {
#if defined(__x86_64__)
    if (!exact_floats) {
        return &arithmetic_fast<operation, second, destination>;
    }
#endif
    return &arithmetic<operation, second, destination>;
}

constexpr auto to_acc = Destination::Accumulator;
constexpr auto to_reg = Destination::Register;

// The instructions with FUNCT from 0x3C up, which use all eleven low bits.
VuUpperFn decode_special(u32 code) {
    switch (code & ~3u) {
    case 0x03C: return op<Operation::Add, Second::Broadcast, to_acc>();
    case 0x07C: return op<Operation::Subtract, Second::Broadcast, to_acc>();
    case 0x0BC: return op<Operation::MultiplyAdd, Second::Broadcast, to_acc>();
    case 0x0FC: return op<Operation::MultiplySubtract, Second::Broadcast, to_acc>();
    case 0x1BC: return op<Operation::Multiply, Second::Broadcast, to_acc>();
    case 0x13C: return &integer_to_float_of;
    case 0x17C: return &float_to_integer_of;
    default: break;
    }

    switch (code) {
    case 0x1FC: return op<Operation::Multiply, Second::Q, to_acc>();
    case 0x1FE: return op<Operation::Multiply, Second::I, to_acc>();
    case 0x23C: return op<Operation::Add, Second::Q, to_acc>();
    case 0x23D: return op<Operation::MultiplyAdd, Second::Q, to_acc>();
    case 0x23E: return op<Operation::Add, Second::I, to_acc>();
    case 0x23F: return op<Operation::MultiplyAdd, Second::I, to_acc>();
    case 0x27C: return op<Operation::Subtract, Second::Q, to_acc>();
    case 0x27D: return op<Operation::MultiplySubtract, Second::Q, to_acc>();
    case 0x27E: return op<Operation::Subtract, Second::I, to_acc>();
    case 0x27F: return op<Operation::MultiplySubtract, Second::I, to_acc>();
    case 0x2BC: return op<Operation::Add, Second::Register, to_acc>();
    case 0x2BD: return op<Operation::MultiplyAdd, Second::Register, to_acc>();
    case 0x2BE: return op<Operation::Multiply, Second::Register, to_acc>();
    case 0x2FC: return op<Operation::Subtract, Second::Register, to_acc>();
    case 0x2FD: return op<Operation::MultiplySubtract, Second::Register, to_acc>();
    case 0x2FE: return &outer_product_of<true>;
    case 0x1FD: return &absolute;
    case 0x1FF: return &clip_of;
    case 0x3BC: return &divide_of;
    case 0x3BD: return &square_root_of;
    case 0x3BE: return &reciprocal_square_root_of;
    case 0x3BF: return &wait_q;
    case 0x43C: return &random_next;
    case 0x43D: return &random_get;
    case 0x43E: return &random_init;
    case 0x43F: return &random_xor;
    default: return nullptr;
    }
}

VuUpperFn decode_function(u32 raw) {
    const u32 funct = raw & 0x3F;

    if (funct >= 0x3C) {
        return decode_special(raw & 0x7FF);
    }

    if (funct < 0x1C) {
        switch (funct & ~3u) {
        case 0x00: return op<Operation::Add, Second::Broadcast, to_reg>();
        case 0x04: return op<Operation::Subtract, Second::Broadcast, to_reg>();
        case 0x08: return op<Operation::MultiplyAdd, Second::Broadcast, to_reg>();
        case 0x0C: return op<Operation::MultiplySubtract, Second::Broadcast, to_reg>();
        case 0x10: return &maximum_of<Second::Broadcast, true>;
        case 0x14: return &maximum_of<Second::Broadcast, false>;
        default: return op<Operation::Multiply, Second::Broadcast, to_reg>();
        }
    }

    switch (funct) {
    case 0x1C: return op<Operation::Multiply, Second::Q, to_reg>();
    case 0x1D: return &maximum_of<Second::I, true>;
    case 0x1E: return op<Operation::Multiply, Second::I, to_reg>();
    case 0x1F: return &maximum_of<Second::I, false>;
    case 0x20: return op<Operation::Add, Second::Q, to_reg>();
    case 0x21: return op<Operation::MultiplyAdd, Second::Q, to_reg>();
    case 0x22: return op<Operation::Add, Second::I, to_reg>();
    case 0x23: return op<Operation::MultiplyAdd, Second::I, to_reg>();
    case 0x24: return op<Operation::Subtract, Second::Q, to_reg>();
    case 0x25: return op<Operation::MultiplySubtract, Second::Q, to_reg>();
    case 0x26: return op<Operation::Subtract, Second::I, to_reg>();
    case 0x27: return op<Operation::MultiplySubtract, Second::I, to_reg>();
    case 0x28: return op<Operation::Add, Second::Register, to_reg>();
    case 0x29: return op<Operation::MultiplyAdd, Second::Register, to_reg>();
    case 0x2A: return op<Operation::Multiply, Second::Register, to_reg>();
    case 0x2B: return &maximum_of<Second::Register, true>;
    case 0x2C: return op<Operation::Subtract, Second::Register, to_reg>();
    case 0x2D: return op<Operation::MultiplySubtract, Second::Register, to_reg>();
    case 0x2E: return &outer_product_of<false>;
    case 0x2F: return &maximum_of<Second::Register, false>;
    default: return nullptr;
    }
}

} // namespace

void use_exact_vu_floats(bool exact) {
    exact_floats = exact;
}

bool exact_vu_floats() {
    return exact_floats;
}

VuUpperOp decode_vu_upper(u32 raw) {
    const VuFields fields{bits(raw, 24, 21), bits(raw, 20, 16), bits(raw, 15, 11), bits(raw, 10, 6),
                          raw & 3};
    return {decode_function(raw), fields};
}

namespace {

// Every arithmetic instantiation, either way, with what it does.
struct Instantiation {
    VuUpperFn exact;
    VuUpperFn fast;
    VuOperation operation;
    VuSecond second;
    bool to_accumulator;
};

template <Operation operation, Second second, Destination destination>
constexpr Instantiation instantiation() {
    return {&arithmetic<operation, second, destination>,
#if defined(__x86_64__)
            &arithmetic_fast<operation, second, destination>,
#else
            nullptr,
#endif
            operation, second, destination == Destination::Accumulator};
}

template <Operation operation, Destination destination>
constexpr std::array<Instantiation, 4> every_second() {
    return {instantiation<operation, Second::Register, destination>(),
            instantiation<operation, Second::Broadcast, destination>(),
            instantiation<operation, Second::I, destination>(),
            instantiation<operation, Second::Q, destination>()};
}

template <Destination destination> constexpr std::array<Instantiation, 20> every_operation() {
    std::array<Instantiation, 20> all{};
    std::size_t at = 0;
    for (const auto& group : {every_second<Operation::Add, destination>(),
                              every_second<Operation::Subtract, destination>(),
                              every_second<Operation::Multiply, destination>(),
                              every_second<Operation::MultiplyAdd, destination>(),
                              every_second<Operation::MultiplySubtract, destination>()}) {
        for (const Instantiation& each : group) {
            all[at++] = each;
        }
    }
    return all;
}

} // namespace

std::optional<VuArithmetic> vu_arithmetic_of(u32 raw) {
    static const auto to_register = every_operation<Destination::Register>();
    static const auto to_accumulator = every_operation<Destination::Accumulator>();
    const VuUpperOp op = decode_vu_upper(raw);
    for (const auto* table : {&to_register, &to_accumulator}) {
        for (const Instantiation& each : *table) {
            if (op.run != nullptr && (op.run == each.exact || op.run == each.fast)) {
                return VuArithmetic{each.operation, each.second, each.to_accumulator, op.fields};
            }
        }
    }
    return std::nullopt;
}

bool execute_vu_arithmetic(VectorUnit& unit, u32 raw) {
    const VuUpperOp op = decode_vu_upper(raw);
    if (op.run == nullptr) {
        return false;
    }
    op.run(unit, op.fields);
    return true;
}
