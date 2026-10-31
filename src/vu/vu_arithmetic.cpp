#include "vu/vu_arithmetic.h"

#include "common/bits.h"
#include "common/ps2_float.h"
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
        const u32 bit_for_lane = 1u << (3 - lane);

        if (ps2_float::is_zero(result.value)) {
            mac_ |= bit_for_lane;
        }
        if (ps2_float::sign(result.value) != 0) {
            mac_ |= bit_for_lane << 4;
        }
        if (result.underflow) {
            mac_ |= bit_for_lane << 8;
        }
        if (result.overflow) {
            mac_ |= bit_for_lane << 12;
        }
    }

    // A multiply inside a multiply-add only reaches the sticky flags.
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

ps2_float::Result calculate(Operation operation, u32 accumulator, u32 a, u32 b, Flags& flags) {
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

void arithmetic(VectorUnit& unit, const Fields& f, Operation operation, Second second,
                Destination destination) {
    VuRegisters& registers = unit.registers();

    const VuVector& a = registers.vf[f.fs];
    const VuVector& b = registers.vf[f.ft];

    const auto operand = [&](u32 lane) {
        switch (second) {
        case Second::Register: return b[lane];
        case Second::Broadcast: return b[f.broadcast];
        case Second::I: return registers.i;
        default: return registers.q;
        }
    };

    const bool to_accumulator = destination == Destination::Accumulator;
    VuVector result = to_accumulator ? registers.acc : registers.vf[f.fd];
    Flags flags;

    for (u32 lane = 0; lane < 4; ++lane) {
        if (has_lane(f.dest, lane)) {
            const ps2_float::Result value =
                calculate(operation, registers.acc[lane], a[lane], operand(lane), flags);
            result[lane] = value.value;
            flags.record(lane, value);
        }
    }

    if (to_accumulator) {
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

    const Operation operation = to_accumulator ? Operation::Multiply : Operation::MultiplySubtract;

    VuVector result = to_accumulator ? registers.acc : registers.vf[f.fd];
    Flags flags;

    for (u32 lane = 0; lane < 3; ++lane) {
        const ps2_float::Result value =
            calculate(operation, registers.acc[lane], a[first[lane]], b[second[lane]], flags);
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

    const auto accumulate = [&](Operation operation, Second second) {
        arithmetic(unit, bc, operation, second, Destination::Accumulator);
    };

    switch (group) {
    case 0x03C: accumulate(Operation::Add, Second::Broadcast); return true;
    case 0x07C: accumulate(Operation::Subtract, Second::Broadcast); return true;
    case 0x0BC: accumulate(Operation::MultiplyAdd, Second::Broadcast); return true;
    case 0x0FC: accumulate(Operation::MultiplySubtract, Second::Broadcast); return true;
    case 0x1BC: accumulate(Operation::Multiply, Second::Broadcast); return true;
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
    case 0x1FC: accumulate(Operation::Multiply, Second::Q); return true;
    case 0x1FE: accumulate(Operation::Multiply, Second::I); return true;
    case 0x23C: accumulate(Operation::Add, Second::Q); return true;
    case 0x23D: accumulate(Operation::MultiplyAdd, Second::Q); return true;
    case 0x23E: accumulate(Operation::Add, Second::I); return true;
    case 0x23F: accumulate(Operation::MultiplyAdd, Second::I); return true;
    case 0x27C: accumulate(Operation::Subtract, Second::Q); return true;
    case 0x27D: accumulate(Operation::MultiplySubtract, Second::Q); return true;
    case 0x27E: accumulate(Operation::Subtract, Second::I); return true;
    case 0x27F: accumulate(Operation::MultiplySubtract, Second::I); return true;
    case 0x2BC: accumulate(Operation::Add, Second::Register); return true;
    case 0x2BD: accumulate(Operation::MultiplyAdd, Second::Register); return true;
    case 0x2BE: accumulate(Operation::Multiply, Second::Register); return true;
    case 0x2FC: accumulate(Operation::Subtract, Second::Register); return true;
    case 0x2FD: accumulate(Operation::MultiplySubtract, Second::Register); return true;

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

    const auto to_register = [&](Operation operation, Second second) {
        arithmetic(unit, f, operation, second, Destination::Register);
    };

    if (funct < 0x1C) {
        switch (funct & ~3u) {
        case 0x00: to_register(Operation::Add, Second::Broadcast); return true;
        case 0x04: to_register(Operation::Subtract, Second::Broadcast); return true;
        case 0x08: to_register(Operation::MultiplyAdd, Second::Broadcast); return true;
        case 0x0C: to_register(Operation::MultiplySubtract, Second::Broadcast); return true;
        case 0x10: maximum(unit, f, Second::Broadcast, true); return true;
        case 0x14: maximum(unit, f, Second::Broadcast, false); return true;
        default: to_register(Operation::Multiply, Second::Broadcast); return true;
        }
    }

    switch (funct) {
    case 0x1C: to_register(Operation::Multiply, Second::Q); return true;
    case 0x1D: maximum(unit, f, Second::I, true); return true;
    case 0x1E: to_register(Operation::Multiply, Second::I); return true;
    case 0x1F: maximum(unit, f, Second::I, false); return true;
    case 0x20: to_register(Operation::Add, Second::Q); return true;
    case 0x21: to_register(Operation::MultiplyAdd, Second::Q); return true;
    case 0x22: to_register(Operation::Add, Second::I); return true;
    case 0x23: to_register(Operation::MultiplyAdd, Second::I); return true;
    case 0x24: to_register(Operation::Subtract, Second::Q); return true;
    case 0x25: to_register(Operation::MultiplySubtract, Second::Q); return true;
    case 0x26: to_register(Operation::Subtract, Second::I); return true;
    case 0x27: to_register(Operation::MultiplySubtract, Second::I); return true;
    case 0x28: to_register(Operation::Add, Second::Register); return true;
    case 0x29: to_register(Operation::MultiplyAdd, Second::Register); return true;
    case 0x2A: to_register(Operation::Multiply, Second::Register); return true;
    case 0x2B: maximum(unit, f, Second::Register, true); return true;
    case 0x2C: to_register(Operation::Subtract, Second::Register); return true;
    case 0x2D: to_register(Operation::MultiplySubtract, Second::Register); return true;
    case 0x2E: outer_product(unit, f, false); return true;
    case 0x2F: maximum(unit, f, Second::Register, false); return true;
    default: return false;
    }
}
