// SPDX-License-Identifier: GPL-2.0-only
#include "record/look.h"

#include <zlib.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <numeric>

#include "analog/simd.h"

namespace vrx {
namespace {

using Line = std::vector<float>;

// A line with the correction, from 0 to 255
void correct(const uint8_t *rgbx, size_t n, const ColourMatrix &m, float *r, float *g, float *b) {
    const auto row = [&](size_t at, float *out) {
        const float kr = m[at], kg = m[at + 1], kb = m[at + 2], shift = 255 * m[at + 3];
        for (size_t x = 0; x < n; x++)
            out[x] = std::min(255.f, std::max(0.f, kr * rgbx[4 * x] + kg * rgbx[4 * x + 1] + kb * rgbx[4 * x + 2] + shift));
    };
    row(0, r), row(4, g), row(8, b);
}

inline uint8_t byte(float v) { return static_cast<uint8_t>(static_cast<int>(v + 0.5f)); }

}  // namespace

ColourMatrix colour_matrix(float brightness, float contrast, float saturation) {
    // Saturation around BT.601 luma, contrast around middle gray, brightness by an offset. Slider middle: 1 and 0.
    const float s = 1 + std::clamp(saturation, -1.f, 1.f), c = std::exp2(std::clamp(contrast, -1.f, 1.f));
    const float shift = 0.5f - 0.5f * c + 0.35f * std::clamp(brightness, -1.f, 1.f);
    constexpr float kLuma[3] = {0.299f, 0.587f, 0.114f};
    ColourMatrix out;
    for (size_t row = 0; row < 3; row++) {
        for (size_t column = 0; column < 3; column++) out[4 * row + column] = c * ((1 - s) * kLuma[column] + (row == column ? s : 0));
        out[4 * row + 3] = shift;
    }
    return out;
}

Ratio pixel_shape(uint32_t width, uint32_t height, bool wide) {
    const int num = static_cast<int>(height) * (wide ? 16 : 4), den = static_cast<int>(width) * (wide ? 9 : 3), common = std::gcd(num, den);
    return common ? Ratio{num / common, den / common} : Ratio{};
}

// In 16-bit numbers of 1/128 of a level, two lines at a time
void to_yuv(const Frame &frame, const ColourMatrix &colour, const Planes &out) {
    using namespace analog::simd;
    constexpr size_t kWhole = 2 * kLanes, kGroup = 2 * kWhole;
    const auto times = [](float k) { return all16(static_cast<int16_t>(std::lround(k * 32768))); };
    struct Rgb {
        S r, g, b;
    };
    const auto sum = [](const Rgb &x, const Rgb &k) { return add_within(add_within(part_of(x.r, k.r), part_of(x.g, k.g)), part_of(x.b, k.b)); };

    // V8. A quarter of each factor in units of 1/32: they are below 4
    const bool plain = colour == colour_matrix(0, 0, 0);
    std::array<Rgb, 3> factors;
    std::array<S, 3> shifts;
    for (size_t row = 0; row < 3; row++) {
        factors[row] = {times(colour[4 * row] / 4), times(colour[4 * row + 1] / 4), times(colour[4 * row + 2] / 4)};
        shifts[row] = all16(static_cast<int16_t>(std::lround(255 * 32 * std::clamp(colour[4 * row + 3], -4.f, 4.f))));
    }
    const auto correct = [&](const Rgb &x) {
        const auto one = [&](size_t row) { return S(least(most(add_within(sum(x, factors[row]), shifts[row]), S{}), all16(255 * 32)) << 2); };
        return Rgb{one(0), one(1), one(2)};
    };

    constexpr float kY = 219.f / 255, kB = 224.f / (255 * 1.772f), kR = 224.f / (255 * 1.402f);
    const Rgb luma{times(kY * 0.299f), times(kY * 0.587f), times(kY * 0.114f)};
    const Rgb blue{times(kB * -0.299f), times(kB * -0.587f), times(kB * 0.886f)}, red{times(kR * 0.701f), times(kR * -0.587f), times(kR * -0.114f)};
    const auto level = [](S x, int base) { return S(S(x + all16(static_cast<int16_t>(base * 128 + 64))) >> 7); };

    const size_t width = frame.width;
    if (width < kGroup) return;
    for (uint32_t y = 0; y + 1 < frame.height - 2 * out.cut; y += 2) {
        for (size_t x = 0; x < width; x += kGroup) {
            const size_t at = std::min(x, width - kGroup);  // the last pixels may be done twice
            std::array<Rgb, 2> four{};                      // mean of four pixels
            for (uint32_t line = y; line < y + 2; line++) {
                std::array<S, 2> bright;
                for (size_t half = 0; half < 2; half++) {
                    const uint8_t *const from = &frame.pixels[((line + out.cut) * width + at + half * kWhole) * 4];
                    const S a = load<S>(from), b = load<S>(from + sizeof(S)), rg = evens(a, b), bx = odds(a, b);
                    const Rgb raw{S((rg & 0xFF) << 7), S(S(rg >> 1) & 0x7F80), S((bx & 0xFF) << 7)}, seen = plain ? raw : correct(raw);
                    bright[half] = level(sum(seen, luma), 16);
                    four[half].r += seen.r >> 2, four[half].g += seen.g >> 2, four[half].b += seen.b >> 2;
                }
                store(out.y + static_cast<ptrdiff_t>(line) * out.y_stride + at, to_bytes(bright[0], bright[1]));
            }
            const auto pairs = [](S a, S b) { return S(evens(a, b) + odds(a, b)); };
            const Rgb mean{pairs(four[0].r, four[1].r), pairs(four[0].g, four[1].g), pairs(four[0].b, four[1].b)};
            const S u = level(sum(mean, blue), 128), v = level(sum(mean, red), 128);
            const ptrdiff_t row = static_cast<ptrdiff_t>(y / 2) * out.uv_stride;
            if (out.interleaved) {
                store(out.u + row + at, S(u | v << 8));
            } else {
                std::array<uint8_t, 2 * kWhole> both;
                store(both.data(), to_bytes(u, v));
                std::copy_n(both.begin(), kWhole, out.u + row + at / 2), std::copy_n(both.begin() + kWhole, kWhole, out.v + row + at / 2);
            }
        }
    }
}

Still to_still(const Frame &frame, const Look &look) {
    const Ratio shape = pixel_shape(frame.width, frame.height, look.wide);
    Still out;
    out.height = frame.height;
    out.width = static_cast<uint32_t>(2 * std::lround(frame.width * static_cast<double>(shape.num) / shape.den / 2));  // even
    out.rgb.resize(size_t{3} * out.width * out.height);
    // Cubic interpolation (Catmull–Rom) over four adjacent points
    struct Tap {
        std::array<size_t, 4> at;
        std::array<float, 4> k;
    };
    std::vector<Tap> taps(out.width);
    const double step = static_cast<double>(frame.width) / out.width;
    for (size_t x = 0; x < out.width; x++) {
        const double centre = (static_cast<double>(x) + 0.5) * step - 0.5, whole = std::floor(centre);
        const auto t = static_cast<float>(centre - whole);
        taps[x].k = {t * (-0.5f + t * (1 - 0.5f * t)), 1 + t * t * (-2.5f + 1.5f * t), t * (0.5f + t * (2 - 1.5f * t)), t * t * (-0.5f + 0.5f * t)};
        for (int n = 0; n < 4; n++)
            taps[x].at[static_cast<size_t>(n)] = static_cast<size_t>(std::clamp(static_cast<int>(whole) - 1 + n, 0, static_cast<int>(frame.width) - 1));
    }
    Line line(size_t{3} * frame.width);
    for (uint32_t y = 0; y < frame.height; y++) {
        std::array<float *, 3> rgb{line.data(), line.data() + frame.width, line.data() + 2 * size_t{frame.width}};
        correct(frame.pixels.data() + size_t{y} * frame.width * 4, frame.width, look.colour, rgb[0], rgb[1], rgb[2]);
        uint8_t *to = out.rgb.data() + size_t{3} * out.width * y;
        for (const Tap &tap : taps)
            for (const float *c : rgb) {
                float v = 0;
                for (size_t n = 0; n < 4; n++) v += tap.k[n] * c[tap.at[n]];
                *to++ = byte(std::clamp(v, 0.f, 255.f));
            }
    }
    return out;
}

std::vector<uint8_t> to_png(const Still &still) {
    std::vector<uint8_t> file{0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    const auto number = [&](uint32_t v) {
        for (const int shift : {24, 16, 8, 0}) file.push_back(static_cast<uint8_t>(v >> shift));
    };
    const auto chunk = [&](const char *name, const uint8_t *data, size_t size) {
        number(static_cast<uint32_t>(size));
        const size_t from = file.size();
        file.insert(file.end(), name, name + 4);
        file.insert(file.end(), data, data + size);
        number(static_cast<uint32_t>(crc32(0, file.data() + from, static_cast<uInt>(size + 4))));
    };
    std::array<uint8_t, 13> header{};
    for (size_t k = 0; k < 4; k++) header[k] = static_cast<uint8_t>(still.width >> (24 - 8 * k)), header[4 + k] = static_cast<uint8_t>(still.height >> (24 - 8 * k));
    header[8] = 8, header[9] = 2;  // 8 bits, RGB
    chunk("IHDR", header.data(), header.size());
    constexpr uint8_t kSrgb = 0;
    chunk("sRGB", &kSrgb, 1);

    // Each line is written as a difference with the left or the upper pixel: whichever gives smaller numbers compresses better
    const size_t stride = size_t{3} * still.width;
    std::vector<uint8_t> raw((stride + 1) * still.height);
    const std::vector<uint8_t> zero(stride);
    for (size_t y = 0; y < still.height; y++) {
        const uint8_t *const here = still.rgb.data() + y * stride, *const above = y ? here - stride : zero.data();
        size_t left = 0, up = 0;
        for (size_t x = 0; x < stride; x++) {
            left += static_cast<size_t>(std::abs(static_cast<int8_t>(here[x] - (x >= 3 ? here[x - 3] : 0))));
            up += static_cast<size_t>(std::abs(static_cast<int8_t>(here[x] - above[x])));
        }
        uint8_t *const to = raw.data() + y * (stride + 1);
        to[0] = left < up ? 1 : 2;
        for (size_t x = 0; x < stride; x++) to[x + 1] = static_cast<uint8_t>(here[x] - (left < up ? (x >= 3 ? here[x - 3] : 0) : above[x]));
    }
    uLongf size = compressBound(static_cast<uLong>(raw.size()));
    std::vector<uint8_t> packed(size);
    if (compress2(packed.data(), &size, raw.data(), static_cast<uLong>(raw.size()), 4) != Z_OK) return {};
    chunk("IDAT", packed.data(), size);
    chunk("IEND", nullptr, 0);
    return file;
}

}  // namespace vrx
