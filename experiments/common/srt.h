// A PS2's divider as far as it's measured (docs/hardware/vu-hardware.md, "The divider"), with
// the part that isn't, how a digit is picked, left to the caller: a digit of -1, 0 or 1 a
// step, the remainder kept as a sum word and a carry word that go through the adder on every
// digit, an exact first subtraction, and the last digit never put right. The square root
// steps the same way with the root so far where the divisor stands.
//
// `pick` is called with the state before each step and returns the digit. The emulator's own
// choice, its fitted table, is ps2_float::divide and square_root; this is for trying others.
#pragma once

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace srt {

struct State {
    uint64_t sum;     // The remainder's two words after this step's shift, `fraction` bits
    uint64_t carry;   // below the point and three above
    uint64_t divisor; // The divisor, or for a root the root so far, at the same scale
    int fraction;     // Fraction bits in the words: 24 dividing, 54 for a root
    int step;         // 0 to 23
    int before;       // The digit before; the first subtraction counts as 1

    // The top `bits` fraction bits of a word with its three whole bits, as the fitted table
    // indexes them at 3.
    uint32_t top(uint64_t word, int bits) const {
        return static_cast<uint32_t>(word >> (fraction - bits));
    }
};

// The quotient of two mantissas (each with its top bit, bit 23) as the stepping leaves it,
// 24 bits: what a console gives where `pick` is its rule.
template <typename Pick> uint32_t quotient(uint32_t numerator, uint32_t denominator, Pick&& pick) {
    constexpr int fraction = 24;
    constexpr uint64_t mask = (uint64_t{1} << (3 + fraction)) - 1;
    State s{((uint64_t{numerator} - denominator) << 1) & mask,
            0,
            uint64_t{denominator} << 1,
            fraction,
            0,
            1};
    int64_t q = 1;
    for (s.step = 0; s.step < 24; ++s.step) {
        s.sum = (s.sum << 1) & mask;
        s.carry = (s.carry << 1) & mask;
        const int digit = pick(static_cast<const State&>(s));
        const uint64_t added = digit == 1 ? (~s.divisor + 1) & mask : digit == -1 ? s.divisor : 0;
        const uint64_t next = s.sum ^ s.carry ^ added;
        s.carry = (((s.sum & s.carry) | (s.sum & added) | (s.carry & added)) << 1) & mask;
        s.sum = next;
        q = 2 * q + digit;
        s.before = digit;
    }
    while (q >= (1 << 24)) {
        q >>= 1;
    }
    return static_cast<uint32_t>(q);
}

// The root of a mantissa, doubled when `odd`, the same way: 24 bits. For w = 2^j (X - S^2) / 2
// a step is w' = 2w - q (S + q 2^-(j+2)) and S' = S + q 2^-(j+1).
template <typename Pick> uint32_t root(uint32_t radicand, bool odd, Pick&& pick) {
    constexpr int fraction = 54;
    constexpr uint64_t mask = (uint64_t{1} << (3 + fraction)) - 1;
    constexpr uint64_t one = uint64_t{1} << fraction;
    State s{((((uint64_t{radicand} << (odd ? 1 : 0)) << (fraction - 23)) - one) >> 1) & mask,
            0,
            one,
            fraction,
            0,
            1};
    for (s.step = 0; s.step < 24; ++s.step) {
        s.sum = (s.sum << 1) & mask;
        s.carry = (s.carry << 1) & mask;
        const int digit = pick(static_cast<const State&>(s));
        const uint64_t place = uint64_t{1} << (fraction - s.step - 2);
        const uint64_t added = digit == 1    ? (~(s.divisor + place) + 1) & mask
                               : digit == -1 ? (s.divisor - place) & mask
                                             : 0;
        const uint64_t next = s.sum ^ s.carry ^ added;
        s.carry = (((s.sum & s.carry) | (s.sum & added) | (s.carry & added)) << 1) & mask;
        s.sum = next;
        s.divisor = digit == 1    ? s.divisor + 2 * place
                    : digit == -1 ? s.divisor - 2 * place
                                  : s.divisor;
        s.before = digit;
    }
    return static_cast<uint32_t>(s.divisor >> (fraction - 23));
}

// The plain rule the fitted table starts from: +1 from 3/4 and -1 below -3/4 on the sum of the
// two words' top six bits.
inline int plain(const State& s) {
    int sum = static_cast<int>((s.top(s.sum, 3) + s.top(s.carry, 3)) & 63);
    sum -= sum >= 32 ? 64 : 0;
    return sum >= 6 ? 1 : sum < -6 ? -1 : 0;
}

// A digit table as experiments/2026-12-02/divider/table-prev.cpp writes it and the emulator
// keeps it: a line of three numbers (the bits cut from each word, and how the table was
// learnt), then a digit for each of (the digit before + 1) * 4096 + the sum word's top six
// bits * 64 + the carry word's.
struct Table {
    std::vector<int8_t> digits;

    explicit Table(const char* path) {
        FILE* file = fopen(path, "r");
        int a = 0, b = 0, c = 0, digit = 0;
        if (file == nullptr || fscanf(file, "%d %d %d", &a, &b, &c) != 3) {
            fprintf(stderr, "can't read a digit table from %s\n", path);
            exit(1);
        }
        while (fscanf(file, "%d", &digit) == 1) {
            digits.push_back(static_cast<int8_t>(digit));
        }
        fclose(file);
        if (digits.size() < 3 * 4096) {
            fprintf(stderr, "%s: %zu digits, where a table by the digit before has 12288 or more\n",
                    path, digits.size());
            exit(1);
        }
    }
    int operator()(const State& s) const {
        return digits[(static_cast<uint32_t>(s.before + 1) << 12) | (s.top(s.sum, 3) << 6) |
                      s.top(s.carry, 3)];
    }
};

} // namespace srt
