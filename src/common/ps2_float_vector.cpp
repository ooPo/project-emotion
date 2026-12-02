#include "common/ps2_float_vector.h"

#if defined(__x86_64__)
#include <immintrin.h>
#endif

namespace ps2_float {
namespace {

Results4 collect(const std::array<Result, 4>& results) {
    Results4 out;
    for (u32 lane = 0; lane < 4; ++lane) {
        out.value[lane] = results[lane].value;
        out.underflow |= results[lane].underflow ? 1u << lane : 0;
        out.overflow |= results[lane].overflow ? 1u << lane : 0;
    }
    return out;
}

#if defined(__x86_64__)

#define AVX2 __attribute__((target("avx2")))

AVX2 __m128i load(const Lanes& lanes) {
    return _mm_loadu_si128(reinterpret_cast<const __m128i*>(lanes.data()));
}

AVX2 u32 lane_mask(__m128i mask) {
    return static_cast<u32>(_mm_movemask_ps(_mm_castsi128_ps(mask)));
}

AVX2 __m128i exponent_of(__m128i value) {
    return _mm_and_si128(_mm_srli_epi32(value, 23), _mm_set1_epi32(0xFF));
}

AVX2 __m128i mantissa_of(__m128i value) {
    return _mm_or_si128(_mm_and_si128(value, _mm_set1_epi32(0x007FFFFF)),
                        _mm_set1_epi32(0x00800000));
}

// pack(): clamps an exponent that left 1 to 255, and returns the value with the lanes that
// overflowed and underflowed.
AVX2 Results4 pack(__m128i sign, __m128i exponent, __m128i mantissa,
                   bool fraction_kept_below = false) {
    const __m128i over = _mm_cmpgt_epi32(exponent, _mm_set1_epi32(255));
    const __m128i under = _mm_cmplt_epi32(exponent, _mm_set1_epi32(1));

    const __m128i normal = _mm_or_si128(_mm_or_si128(sign, _mm_slli_epi32(exponent, 23)),
                                        _mm_and_si128(mantissa, _mm_set1_epi32(0x007FFFFF)));
    const __m128i clamped = _mm_or_si128(sign, _mm_set1_epi32(static_cast<int>(maximum)));

    __m128i value = _mm_blendv_epi8(normal, clamped, over);
    const __m128i fraction = _mm_and_si128(mantissa, _mm_set1_epi32(0x007FFFFF));
    value =
        _mm_blendv_epi8(value, fraction_kept_below ? _mm_or_si128(sign, fraction) : sign, under);

    Results4 out;
    _mm_storeu_si128(reinterpret_cast<__m128i*>(out.value.data()), value);
    out.overflow = lane_mask(over);
    out.underflow = lane_mask(under);
    return out;
}

AVX2 Results4 add_avx2(const Lanes& a_lanes, const Lanes& b_lanes) {
    const __m128i a = load(a_lanes);
    const __m128i b = load(b_lanes);
    const __m128i sign_bits = _mm_set1_epi32(static_cast<int>(sign_bit));
    const __m128i zero = _mm_setzero_si128();

    const __m128i ea = exponent_of(a);
    const __m128i eb = exponent_of(b);
    const __m128i a_zero = _mm_cmpeq_epi32(ea, zero);
    const __m128i b_zero = _mm_cmpeq_epi32(eb, zero);

    // The larger by exponent, with ties going to A.
    const __m128i a_larger = _mm_or_si128(_mm_cmpgt_epi32(ea, eb), _mm_cmpeq_epi32(ea, eb));
    const __m128i larger = _mm_blendv_epi8(b, a, a_larger);
    const __m128i smaller = _mm_blendv_epi8(a, b, a_larger);
    const __m128i e_larger = exponent_of(larger);
    const __m128i shift = _mm_sub_epi32(e_larger, exponent_of(smaller));

    // One guard bit. A shift of 25 or more leaves nothing, as the scalar version drops it.
    const __m128i kept = _mm_slli_epi32(mantissa_of(larger), 1);
    const __m128i aligned = _mm_srlv_epi32(_mm_slli_epi32(mantissa_of(smaller), 1), shift);

    const __m128i same_sign = _mm_cmpeq_epi32(_mm_and_si128(_mm_xor_si128(a, b), sign_bits), zero);
    const __m128i difference = _mm_sub_epi32(kept, aligned);
    const __m128i negative = _mm_cmpgt_epi32(zero, difference);
    const __m128i sum =
        _mm_blendv_epi8(_mm_abs_epi32(difference), _mm_add_epi32(kept, aligned), same_sign);
    const __m128i sign = _mm_and_si128(
        _mm_blendv_epi8(larger, smaller, _mm_andnot_si128(same_sign, negative)), sign_bits);

    // The highest set bit, alone, converts to a float exactly, so its exponent is its position.
    __m128i top = sum;
    top = _mm_or_si128(top, _mm_srli_epi32(top, 1));
    top = _mm_or_si128(top, _mm_srli_epi32(top, 2));
    top = _mm_or_si128(top, _mm_srli_epi32(top, 4));
    top = _mm_or_si128(top, _mm_srli_epi32(top, 8));
    top = _mm_or_si128(top, _mm_srli_epi32(top, 16));
    top = _mm_xor_si128(top, _mm_srli_epi32(top, 1));
    const __m128i position =
        _mm_sub_epi32(exponent_of(_mm_castps_si128(_mm_cvtepi32_ps(top))), _mm_set1_epi32(127));

    // Normalizes to bit 24, the hidden bit above the guard bit.
    const __m128i excess = _mm_sub_epi32(position, _mm_set1_epi32(24));
    const __m128i right = _mm_srlv_epi32(sum, excess);
    const __m128i left = _mm_sllv_epi32(sum, _mm_sub_epi32(zero, excess));
    const __m128i normalized = _mm_blendv_epi8(left, right, _mm_cmpgt_epi32(excess, zero));

    Results4 out = pack(sign, _mm_add_epi32(e_larger, excess), _mm_srli_epi32(normalized, 1), true);

    // The cases the scalar version handles first, which flag nothing. An exact cancellation
    // gives +0.
    const __m128i cancelled = _mm_cmpeq_epi32(sum, zero);
    __m128i value = load(out.value);
    value = _mm_blendv_epi8(value, zero, cancelled);
    value = _mm_blendv_epi8(value, b, a_zero);
    value = _mm_blendv_epi8(value, a, b_zero);
    value = _mm_blendv_epi8(value, _mm_and_si128(_mm_and_si128(a, b), sign_bits),
                            _mm_and_si128(a_zero, b_zero));
    _mm_storeu_si128(reinterpret_cast<__m128i*>(out.value.data()), value);

    const u32 special = lane_mask(_mm_or_si128(_mm_or_si128(a_zero, b_zero), cancelled));
    out.underflow &= ~special;
    out.overflow &= ~special;
    return out;
}

AVX2 Results4 multiply_avx2(const Lanes& a_lanes, const Lanes& b_lanes) {
    const __m128i a = load(a_lanes);
    const __m128i b = load(b_lanes);
    const __m128i zero = _mm_setzero_si128();

    const __m128i ea = exponent_of(a);
    const __m128i eb = exponent_of(b);
    const __m128i sign =
        _mm_and_si128(_mm_xor_si128(a, b), _mm_set1_epi32(static_cast<int>(sign_bit)));
    const __m128i either_zero = _mm_or_si128(_mm_cmpeq_epi32(ea, zero), _mm_cmpeq_epi32(eb, zero));

    // 24 by 24 bits makes 48, so even and odd lanes multiply separately into 64-bit halves. Each
    // product shifted down by 23 fits in 25 bits, its top bit saying whether it carried.
    const __m128i ma = mantissa_of(a);
    const __m128i mb = mantissa_of(b);
    __m128i even_whole = _mm_mul_epu32(ma, mb);
    __m128i odd_whole = _mm_mul_epu32(_mm_srli_epi64(ma, 32), _mm_srli_epi64(mb, 32));

    // What the multiplier's rows lose (multiplier_loss) shows only where a product's low 23
    // bits are under the most it can be: those lanes get it taken off, one at a time.
    const __m128i low_bits = _mm_set1_epi64x(0x7FFFFF);
    const __m128i most = _mm_set1_epi64x(multiplier_most_lost);
    const __m128i near =
        _mm_or_si128(_mm_srli_epi64(_mm_cmpgt_epi64(most, _mm_and_si128(even_whole, low_bits)), 32),
                     _mm_slli_epi64(_mm_cmpgt_epi64(most, _mm_and_si128(odd_whole, low_bits)), 32));
    if (!_mm_testz_si128(near, near)) [[unlikely]] {
        const u32 lanes = lane_mask(near);
        Lanes lost{};
        for (u32 lane = 0; lane < 4; ++lane) {
            if ((lanes >> lane) & 1) {
                lost[lane] = multiplier_loss(detail::mantissa(a_lanes[lane]),
                                             detail::mantissa(b_lanes[lane]));
            }
        }
        const __m128i loss = load(lost);
        even_whole = _mm_sub_epi64(even_whole, _mm_and_si128(loss, _mm_set1_epi64x(0xFFFFFFFF)));
        odd_whole = _mm_sub_epi64(odd_whole, _mm_srli_epi64(loss, 32));
    }
    const __m128i even = _mm_srli_epi64(even_whole, 23);
    const __m128i odd = _mm_srli_epi64(odd_whole, 23);
    const __m128i product = _mm_or_si128(even, _mm_slli_epi64(odd, 32));

    const __m128i carried = _mm_srli_epi32(product, 24);
    const __m128i mantissa = _mm_srlv_epi32(product, carried);
    const __m128i exponent =
        _mm_add_epi32(_mm_sub_epi32(_mm_add_epi32(ea, eb), _mm_set1_epi32(127)), carried);

    Results4 out = pack(sign, exponent, mantissa);

    __m128i value = load(out.value);
    value = _mm_blendv_epi8(value, sign, either_zero);
    _mm_storeu_si128(reinterpret_cast<__m128i*>(out.value.data()), value);

    const u32 zeroed = lane_mask(either_zero);
    out.underflow &= ~zeroed;
    out.overflow &= ~zeroed;
    return out;
}

const bool has_avx2 = __builtin_cpu_supports("avx2");

#else

constexpr bool has_avx2 = false;

#endif

} // namespace

Results4 add4_scalar(const Lanes& a, const Lanes& b) {
    return collect({add(a[0], b[0]), add(a[1], b[1]), add(a[2], b[2]), add(a[3], b[3])});
}

Results4 multiply4_scalar(const Lanes& a, const Lanes& b) {
    return collect(
        {multiply(a[0], b[0]), multiply(a[1], b[1]), multiply(a[2], b[2]), multiply(a[3], b[3])});
}

bool vector_lanes_available() {
    return has_avx2;
}

Results4 add4(const Lanes& a, const Lanes& b) {
#if defined(__x86_64__)
    if (has_avx2) {
        return add_avx2(a, b);
    }
#endif
    return add4_scalar(a, b);
}

Results4 subtract4(const Lanes& a, const Lanes& b) {
    return add4(a, {b[0] ^ sign_bit, b[1] ^ sign_bit, b[2] ^ sign_bit, b[3] ^ sign_bit});
}

Results4 multiply4(const Lanes& a, const Lanes& b) {
#if defined(__x86_64__)
    if (has_avx2) {
        return multiply_avx2(a, b);
    }
#endif
    return multiply4_scalar(a, b);
}

} // namespace ps2_float
