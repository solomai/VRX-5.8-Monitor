// SPDX-License-Identifier: GPL-2.0-only
// Several floats at once, in one register of the CPU: 8 on x64 with AVX2, 4 on arm64 and on x64 without AVX2.
// Arithmetic, comparisons and a ? b : c work on V directly: they are a part of GCC and Clang. Only what these lack is here.
// For the loops that the compiler does not turn into vector instructions by itself, or does it badly.
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>

#if defined(__AVX2__)
#include <immintrin.h>
#elif defined(__aarch64__)
#include <arm_neon.h>
#endif

namespace vrx::analog::simd {

#if defined(__AVX2__)
constexpr size_t kLanes = 8;
#else
constexpr size_t kLanes = 4;
#endif
using V = float __attribute__((vector_size(kLanes * 4)));
using N = int32_t __attribute__((vector_size(kLanes * 4)));

inline V load(const float *from) {
    V v;
    std::memcpy(&v, from, sizeof v);
    return v;
}
inline void store(float *to, V v) { std::memcpy(to, &v, sizeof v); }
inline V all(float x) { return x - V{}; }
inline V least(V a, V b) { return a < b ? a : b; }
inline V most(V a, V b) { return a > b ? a : b; }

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

// Every second element of two vectors in a row, V or N: the first, the third and so on; the rest
template <class T>
inline T evens(T a, T b) {
    if constexpr (sizeof(T) == 32) return __builtin_shufflevector(a, b, 0, 2, 4, 6, 8, 10, 12, 14);
    else return __builtin_shufflevector(a, b, 0, 2, 4, 6);
}
template <class T>
inline T odds(T a, T b) {
    if constexpr (sizeof(T) == 32) return __builtin_shufflevector(a, b, 1, 3, 5, 7, 9, 11, 13, 15);
    else return __builtin_shufflevector(a, b, 1, 3, 5, 7);
}

}  // namespace vrx::analog::simd
