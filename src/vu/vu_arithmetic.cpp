#include "vu/vu_arithmetic.h"

#include "common/bits.h"
#include "common/ps2_float.h"
#include "common/ps2_float_vector.h"
#include "vu/vector_unit.h"

#include <array>
#include <cmath>
#include <limits>

namespace {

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

enum class Operation { Add, Subtract, Multiply, MultiplyAdd, MultiplySubtract };

enum class Second { Register, Broadcast, I, Q };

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

// Decoded register fields, shared by every instruction here.
struct Fields {
    u32 dest;
    u32 ft;
    u32 fs;
    u32 fd;
    u32 broadcast;
};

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

bool execute_special(VectorUnit& unit, const Fields& f, u32 raw) {
    VuRegisters& registers = unit.registers();

    const u32 code = raw & 0x7FF;
    const u32 fsf = bits(raw, 22, 21);
    const u32 ftf = bits(raw, 24, 23);

    const u32 group = code & ~3u;
    const Fields bc{f.dest, f.ft, f.fs, f.fd, code & 3};

    switch (group) {
    case 0x03C:
        arithmetic<Operation::Add, Second::Broadcast, Destination::Accumulator>(unit, bc);
        return true;
    case 0x07C:
        arithmetic<Operation::Subtract, Second::Broadcast, Destination::Accumulator>(unit, bc);
        return true;
    case 0x0BC:
        arithmetic<Operation::MultiplyAdd, Second::Broadcast, Destination::Accumulator>(unit, bc);
        return true;
    case 0x0FC:
        arithmetic<Operation::MultiplySubtract, Second::Broadcast, Destination::Accumulator>(unit,
                                                                                             bc);
        return true;
    case 0x1BC:
        arithmetic<Operation::Multiply, Second::Broadcast, Destination::Accumulator>(unit, bc);
        return true;
    case 0x13C: {
        static constexpr std::array<u32, 4> fractions = {0, 4, 12, 15};
        const VuVector source = registers.vf[f.fs];
        masked_result(unit, f.ft, f.dest, [&](u32 lane) {
            return integer_to_float(source[lane], fractions[code & 3]);
        });
        return true;
    }
    case 0x17C: {
        static constexpr std::array<u32, 4> fractions = {0, 4, 12, 15};
        const VuVector source = registers.vf[f.fs];
        masked_result(unit, f.ft, f.dest, [&](u32 lane) {
            return float_to_integer(source[lane], fractions[code & 3]);
        });
        return true;
    }
    default: break;
    }

    switch (code) {
    case 0x1FC:
        arithmetic<Operation::Multiply, Second::Q, Destination::Accumulator>(unit, bc);
        return true;
    case 0x1FE:
        arithmetic<Operation::Multiply, Second::I, Destination::Accumulator>(unit, bc);
        return true;
    case 0x23C:
        arithmetic<Operation::Add, Second::Q, Destination::Accumulator>(unit, bc);
        return true;
    case 0x23D:
        arithmetic<Operation::MultiplyAdd, Second::Q, Destination::Accumulator>(unit, bc);
        return true;
    case 0x23E:
        arithmetic<Operation::Add, Second::I, Destination::Accumulator>(unit, bc);
        return true;
    case 0x23F:
        arithmetic<Operation::MultiplyAdd, Second::I, Destination::Accumulator>(unit, bc);
        return true;
    case 0x27C:
        arithmetic<Operation::Subtract, Second::Q, Destination::Accumulator>(unit, bc);
        return true;
    case 0x27D:
        arithmetic<Operation::MultiplySubtract, Second::Q, Destination::Accumulator>(unit, bc);
        return true;
    case 0x27E:
        arithmetic<Operation::Subtract, Second::I, Destination::Accumulator>(unit, bc);
        return true;
    case 0x27F:
        arithmetic<Operation::MultiplySubtract, Second::I, Destination::Accumulator>(unit, bc);
        return true;
    case 0x2BC:
        arithmetic<Operation::Add, Second::Register, Destination::Accumulator>(unit, bc);
        return true;
    case 0x2BD:
        arithmetic<Operation::MultiplyAdd, Second::Register, Destination::Accumulator>(unit, bc);
        return true;
    case 0x2BE:
        arithmetic<Operation::Multiply, Second::Register, Destination::Accumulator>(unit, bc);
        return true;
    case 0x2FC:
        arithmetic<Operation::Subtract, Second::Register, Destination::Accumulator>(unit, bc);
        return true;
    case 0x2FD:
        arithmetic<Operation::MultiplySubtract, Second::Register, Destination::Accumulator>(unit,
                                                                                            bc);
        return true;

    case 0x2FE: outer_product(unit, f, true); return true;

    case 0x1FD: { // ABS
        const VuVector source = registers.vf[f.fs];
        masked_result(unit, f.ft, f.dest,
                      [&](u32 lane) { return source[lane] & ~ps2_float::sign_bit; });
        return true;
    }
    case 0x1FF: clip(registers, f); return true;

    case 0x3BC: { // DIV
        const ps2_float::Result result =
            ps2_float::divide(registers.vf[f.fs][fsf], registers.vf[f.ft][ftf]);
        registers.q = result.value;
        store_division_flags(registers, result, false);
        return true;
    }
    case 0x3BD: { // SQRT
        const ps2_float::Result result = ps2_float::square_root(registers.vf[f.ft][ftf]);
        registers.q = result.value;
        store_division_flags(registers, result, true);
        return true;
    }
    case 0x3BE: { // RSQRT
        const ps2_float::Result result =
            ps2_float::reciprocal_square_root(registers.vf[f.fs][fsf], registers.vf[f.ft][ftf]);
        registers.q = result.value;
        store_division_flags(registers, result, false);
        return true;
    }
    case 0x3BF: return true; // WAITQ, as division finishes at once

    case 0x43C: // RNEXT
        registers.r = next_random(registers.r);
        [[fallthrough]];
    case 0x43D: // RGET
        masked_result(unit, f.ft, f.dest, [&](u32) { return registers.r | random_exponent; });
        return true;
    case 0x43E: registers.r = registers.vf[f.fs][fsf] & random_mantissa_mask; return true;
    case 0x43F: // RXOR
        registers.r = (registers.r ^ registers.vf[f.fs][fsf]) & random_mantissa_mask;
        return true;

    default: return false;
    }
}

} // namespace

bool execute_vu_arithmetic(VectorUnit& unit, u32 raw) {
    const Fields f{bits(raw, 24, 21), bits(raw, 20, 16), bits(raw, 15, 11), bits(raw, 10, 6),
                   raw & 3};

    const u32 funct = raw & 0x3F;

    if (funct >= 0x3C) {
        return execute_special(unit, f, raw);
    }

    if (funct < 0x1C) {
        switch (funct & ~3u) {
        case 0x00:
            arithmetic<Operation::Add, Second::Broadcast, Destination::Register>(unit, f);
            return true;
        case 0x04:
            arithmetic<Operation::Subtract, Second::Broadcast, Destination::Register>(unit, f);
            return true;
        case 0x08:
            arithmetic<Operation::MultiplyAdd, Second::Broadcast, Destination::Register>(unit, f);
            return true;
        case 0x0C:
            arithmetic<Operation::MultiplySubtract, Second::Broadcast, Destination::Register>(unit,
                                                                                              f);
            return true;
        case 0x10: maximum(unit, f, Second::Broadcast, true); return true;
        case 0x14: maximum(unit, f, Second::Broadcast, false); return true;
        default:
            arithmetic<Operation::Multiply, Second::Broadcast, Destination::Register>(unit, f);
            return true;
        }
    }

    switch (funct) {
    case 0x1C:
        arithmetic<Operation::Multiply, Second::Q, Destination::Register>(unit, f);
        return true;
    case 0x1D: maximum(unit, f, Second::I, true); return true;
    case 0x1E:
        arithmetic<Operation::Multiply, Second::I, Destination::Register>(unit, f);
        return true;
    case 0x1F: maximum(unit, f, Second::I, false); return true;
    case 0x20: arithmetic<Operation::Add, Second::Q, Destination::Register>(unit, f); return true;
    case 0x21:
        arithmetic<Operation::MultiplyAdd, Second::Q, Destination::Register>(unit, f);
        return true;
    case 0x22: arithmetic<Operation::Add, Second::I, Destination::Register>(unit, f); return true;
    case 0x23:
        arithmetic<Operation::MultiplyAdd, Second::I, Destination::Register>(unit, f);
        return true;
    case 0x24:
        arithmetic<Operation::Subtract, Second::Q, Destination::Register>(unit, f);
        return true;
    case 0x25:
        arithmetic<Operation::MultiplySubtract, Second::Q, Destination::Register>(unit, f);
        return true;
    case 0x26:
        arithmetic<Operation::Subtract, Second::I, Destination::Register>(unit, f);
        return true;
    case 0x27:
        arithmetic<Operation::MultiplySubtract, Second::I, Destination::Register>(unit, f);
        return true;
    case 0x28:
        arithmetic<Operation::Add, Second::Register, Destination::Register>(unit, f);
        return true;
    case 0x29:
        arithmetic<Operation::MultiplyAdd, Second::Register, Destination::Register>(unit, f);
        return true;
    case 0x2A:
        arithmetic<Operation::Multiply, Second::Register, Destination::Register>(unit, f);
        return true;
    case 0x2B: maximum(unit, f, Second::Register, true); return true;
    case 0x2C:
        arithmetic<Operation::Subtract, Second::Register, Destination::Register>(unit, f);
        return true;
    case 0x2D:
        arithmetic<Operation::MultiplySubtract, Second::Register, Destination::Register>(unit, f);
        return true;
    case 0x2E: outer_product(unit, f, false); return true;
    case 0x2F: maximum(unit, f, Second::Register, false); return true;
    default: return false;
    }
}
