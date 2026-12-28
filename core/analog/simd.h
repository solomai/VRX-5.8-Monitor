// SPDX-License-Identifier: GPL-2.0-only
// Several floats at once, in one register of the CPU: 8 on x64 with AVX2, 4 on arm64 and on x64 without AVX2.
// Arithmetic, comparisons and a ? b : c work on V directly: they are a part of GCC and Clang. Only what these lack is here.
// For the loops that the compiler does not turn into vector instructions by itself, or does it badly.
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>

#if defined(__AVX2__)
#include <immintrin.h>
#elif defined(__aarch64__)
#include <arm_neon.h>
#elif defined(__SSE4_1__)
#include <immintrin.h>
#endif

namespace vrx::analog::simd {

#if defined(__AVX2__)
constexpr size_t kLanes = 8;
#else
constexpr size_t kLanes = 4;
#endif
using V = float __attribute__((vector_size(kLanes * 4)));
using N = int32_t __attribute__((vector_size(kLanes * 4)));
using S = int16_t __attribute__((vector_size(kLanes * 4)));  // twice as many

template <class T = V, class E>
inline T load(const E *from) {
    T v;
    std::memcpy(&v, from, sizeof v);
    return v;
}
template <class T, class E>
inline void store(E *to, T v) {
    std::memcpy(to, &v, sizeof v);
}
inline V all(float x) { return x - V{}; }
inline S all16(int16_t x) { return x - S{}; }
template <class T>
inline T least(T a, T b) {
    return a < b ? a : b;
}
template <class T>
inline T most(T a, T b) {
    return a > b ? a : b;
}

// Square root. Error up to 0.4 % on arm64, 0.04 % on x64
inline V rough_root(V x) {
    const V some = most(x, all(1e-30f));
#if defined(__AVX2__)
    return x * V(_mm256_rsqrt_ps(some));
#elif defined(__aarch64__)
    return x * V(vrsqrteq_f32(some));
#elif defined(__SSE4_1__)
    return x * V(_mm_rsqrt_ps(some));
#else
    V v = some;
    for (size_t k = 0; k < kLanes; k++) v[k] = __builtin_sqrtf(some[k]);
    return v;
#endif
}

inline V size_of(V x) { return V(N(x) & 0x7FFFFFFF); }                                     // without the sign
inline V with_sign_of(V x, V sign) { return V(N(x) | (N(sign) & INT32_MIN)); }  // x is not negative
inline bool any(N mask) {  // of a comparison
#if defined(__AVX2__)
    return !_mm256_testz_si256(__m256i(mask), __m256i(mask));
#elif defined(__aarch64__)
    return vmaxvq_u32(uint32x4_t(mask)) != 0;
#else
    return (mask[0] | mask[1] | mask[2] | mask[3]) != 0;
#endif
}

// Whole parts of a, then of b. They must fit 16 bits
inline S narrow(V a, V b) {
    const N x = __builtin_convertvector(a, N), y = __builtin_convertvector(b, N);
#if defined(__AVX2__)
    return S(_mm256_permute4x64_epi64(_mm256_packs_epi32(__m256i(x), __m256i(y)), 0xD8));
#elif defined(__aarch64__)
    return S(vuzp1q_s16(int16x8_t(x), int16x8_t(y)));
#else
    return __builtin_shufflevector(S(x), S(y), 0, 2, 4, 6, 8, 10, 12, 14);
#endif
}

// The largest of the elements, in all of them
inline S highest(S x) {
#if defined(__AVX2__) || defined(__SSE4_1__)
    x ^= all16(0x7FFF);  // there is an instruction for the smallest of 8, unsigned
#if defined(__AVX2__)
    const __m128i one = _mm_min_epu16(_mm256_castsi256_si128(__m256i(x)), _mm256_extracti128_si256(__m256i(x), 1));
    return S(_mm256_broadcastw_epi16(_mm_minpos_epu16(one))) ^ all16(0x7FFF);
#else
    return S(_mm_shuffle_epi8(_mm_minpos_epu16(__m128i(x)), _mm_set1_epi16(0x0100))) ^ all16(0x7FFF);
#endif
#elif defined(__aarch64__)
    return S(vdupq_n_s16(vmaxvq_s16(x)));
#else
    int16_t top = x[0];
    for (size_t k = 1; k < 2 * kLanes; k++) top = top > x[k] ? top : x[k];
    return all16(top);
#endif
}

// The elements of a and b in a row, moved by one: without the first of a; without the last of b
inline S next(S a, S b) {
#if defined(__AVX2__)
    return S(_mm256_alignr_epi8(_mm256_permute2x128_si256(__m256i(a), __m256i(b), 0x21), __m256i(a), 2));
#else
    return __builtin_shufflevector(a, b, 1, 2, 3, 4, 5, 6, 7, 8);
#endif
}
inline S previous(S a, S b) {
#if defined(__AVX2__)
    return S(_mm256_alignr_epi8(__m256i(b), _mm256_permute2x128_si256(__m256i(a), __m256i(b), 0x21), 14));
#else
    return __builtin_shufflevector(a, b, 7, 8, 9, 10, 11, 12, 13, 14);
#endif
}

// Element k: the sum of rows[k]
inline V totals(const V (&rows)[kLanes]) {
#if defined(__AVX2__)
    const __m256 a = _mm256_hadd_ps(_mm256_hadd_ps(rows[0], rows[1]), _mm256_hadd_ps(rows[2], rows[3]));
    const __m256 b = _mm256_hadd_ps(_mm256_hadd_ps(rows[4], rows[5]), _mm256_hadd_ps(rows[6], rows[7]));
    return _mm256_add_ps(_mm256_permute2f128_ps(a, b, 0x20), _mm256_permute2f128_ps(a, b, 0x31));
#elif defined(__aarch64__)
    return vpaddq_f32(vpaddq_f32(rows[0], rows[1]), vpaddq_f32(rows[2], rows[3]));
#else
    V sum{};
    for (size_t k = 0; k < kLanes; k++)
        for (size_t j = 0; j < kLanes; j++) sum[k] += rows[k][j];
    return sum;
#endif
}

// Element k: the sum of x[0] … x[k]
inline V running_sum(V x) {
    const V zero{};
#if defined(__AVX2__)
    x += __builtin_shufflevector(zero, x, 0, 8, 9, 10, 4, 12, 13, 14);  // the halves apart: this is cheaper
    x += __builtin_shufflevector(zero, x, 0, 1, 8, 9, 4, 5, 12, 13);
    return x + __builtin_shufflevector(zero, x, 0, 1, 2, 3, 11, 11, 11, 11);
#else
    x += __builtin_shufflevector(zero, x, 0, 4, 5, 6);
    return x + __builtin_shufflevector(zero, x, 0, 1, 4, 5);
#endif
}
inline V last(V x) {  // in all of them
#if defined(__AVX2__)
    return __builtin_shufflevector(x, x, 7, 7, 7, 7, 7, 7, 7, 7);
#else
    return __builtin_shufflevector(x, x, 3, 3, 3, 3);
#endif
}
inline float sum_of(V x) {
#if defined(__AVX2__)
    const __m128 half = _mm_add_ps(_mm256_castps256_ps128(x), _mm256_extractf128_ps(x, 1)), two = _mm_add_ps(half, _mm_movehl_ps(half, half));
    return _mm_cvtss_f32(_mm_add_ss(two, _mm_movehdup_ps(two)));
#elif defined(__aarch64__)
    return vaddvq_f32(x);
#else
    return x[0] + x[1] + x[2] + x[3];
#endif
}

// 16-bit fixed point: |a - b|; a + b that stops at the limits; a · b with b in units of 2⁻¹⁵, rounded
inline S distance(S a, S b) {
#if defined(__AVX2__)
    return S(_mm256_abs_epi16(__m256i(a - b)));
#elif defined(__aarch64__)
    return S(vabdq_s16(a, b));
#else
    return a > b ? a - b : b - a;
#endif
}
inline S add_within(S a, S b) {
#if defined(__AVX2__)
    return S(_mm256_adds_epi16(__m256i(a), __m256i(b)));
#elif defined(__aarch64__)
    return S(vqaddq_s16(a, b));
#elif defined(__SSE4_1__)
    return S(_mm_adds_epi16(__m128i(a), __m128i(b)));
#else
    for (size_t k = 0; k < 2 * kLanes; k++) {
        const int sum = a[k] + b[k];
        a[k] = static_cast<int16_t>(sum < -32768 ? -32768 : sum > 32767 ? 32767 : sum);
    }
    return a;
#endif
}
inline S part_of(S a, S b) {
#if defined(__AVX2__)
    return S(_mm256_mulhrs_epi16(__m256i(a), __m256i(b)));
#elif defined(__aarch64__)
    return S(vqrdmulhq_s16(a, b));
#elif defined(__SSE4_1__)
    return S(_mm_mulhrs_epi16(__m128i(a), __m128i(b)));
#else
    for (size_t k = 0; k < 2 * kLanes; k++) a[k] = static_cast<int16_t>((a[k] * b[k] + (1 << 14)) >> 15);
    return a;
#endif
}

// The elements of a and b in turn: from the lower half of both, from the upper one
inline S zip_low(S a, S b) {
#if defined(__AVX2__)
    const __m256i x = _mm256_unpacklo_epi16(__m256i(a), __m256i(b)), y = _mm256_unpackhi_epi16(__m256i(a), __m256i(b));
    return S(_mm256_permute2x128_si256(x, y, 0x20));
#else
    return __builtin_shufflevector(a, b, 0, 8, 1, 9, 2, 10, 3, 11);
#endif
}
inline S zip_high(S a, S b) {
#if defined(__AVX2__)
    const __m256i x = _mm256_unpacklo_epi16(__m256i(a), __m256i(b)), y = _mm256_unpackhi_epi16(__m256i(a), __m256i(b));
    return S(_mm256_permute2x128_si256(x, y, 0x31));
#else
    return __builtin_shufflevector(a, b, 4, 12, 5, 13, 6, 14, 7, 15);
#endif
}
// a, then b as bytes. They must be from 0 to 255
using Bytes = uint8_t __attribute__((vector_size(kLanes * 4)));
inline Bytes to_bytes(S a, S b) {
#if defined(__AVX2__)
    return Bytes(_mm256_permute4x64_epi64(_mm256_packus_epi16(__m256i(a), __m256i(b)), 0xD8));
#else
    return __builtin_shufflevector(Bytes(a), Bytes(b), 0, 2, 4, 6, 8, 10, 12, 14, 16, 18, 20, 22, 24, 26, 28, 30);
#endif
}
// Whole numbers back into V: the lower half of a, the upper one
inline V widen_low(S a) {
#if defined(__AVX2__)
    return V(_mm256_cvtepi32_ps(_mm256_cvtepi16_epi32(_mm256_castsi256_si128(__m256i(a)))));
#else
    return __builtin_convertvector(__builtin_convertvector(__builtin_shufflevector(a, a, 0, 1, 2, 3), N), V);
#endif
}
inline V widen_high(S a) {
#if defined(__AVX2__)
    return V(_mm256_cvtepi32_ps(_mm256_cvtepi16_epi32(_mm256_extracti128_si256(__m256i(a), 1))));
#else
    return __builtin_convertvector(__builtin_convertvector(__builtin_shufflevector(a, a, 4, 5, 6, 7), N), V);
#endif
}

// Every second element of a and b in a row, V or N: the first, the third and so on; the rest
template <class T>
inline T evens(T a, T b) {
    if constexpr (std::is_same_v<T, S> && kLanes == 8) return __builtin_shufflevector(a, b, 0, 2, 4, 6, 8, 10, 12, 14, 16, 18, 20, 22, 24, 26, 28, 30);
    else if constexpr (std::is_same_v<T, S>) return __builtin_shufflevector(a, b, 0, 2, 4, 6, 8, 10, 12, 14);
    else if constexpr (sizeof(T) == 32) return __builtin_shufflevector(a, b, 0, 2, 4, 6, 8, 10, 12, 14);
    else return __builtin_shufflevector(a, b, 0, 2, 4, 6);
}
template <class T>
inline T odds(T a, T b) {
    if constexpr (std::is_same_v<T, S> && kLanes == 8) return __builtin_shufflevector(a, b, 1, 3, 5, 7, 9, 11, 13, 15, 17, 19, 21, 23, 25, 27, 29, 31);
    else if constexpr (std::is_same_v<T, S>) return __builtin_shufflevector(a, b, 1, 3, 5, 7, 9, 11, 13, 15);
    else if constexpr (sizeof(T) == 32) return __builtin_shufflevector(a, b, 1, 3, 5, 7, 9, 11, 13, 15);
    else return __builtin_shufflevector(a, b, 1, 3, 5, 7);
}

}  // namespace vrx::analog::simd
