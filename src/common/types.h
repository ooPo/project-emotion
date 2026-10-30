#pragma once

#include <array>
#include <cstdint>
#include <emmintrin.h>

using u8 = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;

using s8 = std::int8_t;
using s16 = std::int16_t;
using s32 = std::int32_t;
using s64 = std::int64_t;

// The PS2's native data unit: EE registers and most EE-side data paths are 128 bits wide.
union alignas(16) u128 {
    std::array<u8, 16> bytes;
    std::array<u16, 8> halves;
    std::array<u32, 4> words;
    std::array<u64, 2> dwords;
    __m128i simd;
};

static_assert(sizeof(u128) == 16);

// Guest time. A tick is finer than an EE cycle, so faster chips can be expressed as a rate.
using Tick = u64;

inline constexpr Tick ticks_per_ee_cycle = 16;
inline constexpr Tick ticks_per_bus_cycle = 2 * ticks_per_ee_cycle;
inline constexpr Tick ticks_per_iop_cycle = 8 * ticks_per_ee_cycle;
