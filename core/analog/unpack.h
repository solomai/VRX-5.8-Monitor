// SPDX-License-Identifier: GPL-2.0-only
// IQ words of a bank as floats, see bank.h
#pragma once
#include <cstdint>

#include "analog/simd.h"

namespace vrx::analog {

using Words = uint64_t __attribute__((vector_size(sizeof(simd::V))));

// Every value is 2²⁰ times larger: this way it costs one operation less
constexpr float kUnpacked = 1.f / (1 << 20);
struct Received {
    simd::V ai, aq, bi, bq;
};
inline Received unpack(Words x, Words y) {
    using namespace simd;
    const auto low = [](Words p, Words q) { return evens(reinterpret_cast<N>(p), reinterpret_cast<N>(q)); };  // halves of the words
    const N a = low(x, y), b = low(x >> 24, y >> 24);
    const auto real = [](N v) { return __builtin_convertvector(v << 20, V); };
    const auto imaginary = [](N v) { return __builtin_convertvector(v >> 12 << 20, V); };
    return {real(a), imaginary(a), real(b), imaginary(b)};
}
inline Received unpack(const uint64_t *words) { return unpack(simd::load<Words>(words), simd::load<Words>(words + simd::kLanes / 2)); }

}  // namespace vrx::analog
