#pragma once

#include <concepts>
#include <limits>
#include <type_traits>

// Bit positions are inclusive and written high-to-low, matching the hardware manuals.

template <std::unsigned_integral T> constexpr T bit_mask(unsigned high, unsigned low) {
    const unsigned width = high - low + 1;
    const T all_ones = std::numeric_limits<T>::max();
    const T field = width == std::numeric_limits<T>::digits
                        ? all_ones
                        : static_cast<T>(all_ones >> (std::numeric_limits<T>::digits - width));
    return static_cast<T>(field << low);
}

template <std::unsigned_integral T> constexpr bool bit(T value, unsigned index) {
    return ((value >> index) & T{1}) != 0;
}

template <std::unsigned_integral T> constexpr T bits(T value, unsigned high, unsigned low) {
    return static_cast<T>((value & bit_mask<T>(high, low)) >> low);
}

template <std::unsigned_integral T>
constexpr T with_bits(T value, unsigned high, unsigned low, T field) {
    const T mask = bit_mask<T>(high, low);
    return static_cast<T>((value & static_cast<T>(~mask)) | (static_cast<T>(field << low) & mask));
}

template <unsigned Width, std::unsigned_integral T>
constexpr std::make_signed_t<T> sign_extend(T value) {
    using Signed = std::make_signed_t<T>;
    static_assert(Width >= 1 && Width <= std::numeric_limits<T>::digits);

    const unsigned shift = std::numeric_limits<T>::digits - Width;
    return static_cast<Signed>(static_cast<Signed>(static_cast<T>(value << shift)) >> shift);
}
