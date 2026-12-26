// SPDX-License-Identifier: GPL-2.0-only
#include "record/look.h"

#include <zlib.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <numeric>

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

void to_yuv(const Frame &frame, const ColourMatrix &colour, const Planes &out) {
    const size_t width = frame.width, half = width / 2;
    Line line(3 * width), sum_b(width), sum_r(width);
    float *const r = line.data(), *const g = r + width, *const b = g + width;
    constexpr float kY = 219.f / 255, kB = 224.f / (255 * 1.772f), kR = 224.f / (255 * 1.402f);
    for (uint32_t y = 0; y < frame.height - 2 * out.cut; y++) {
        correct(frame.pixels.data() + (y + out.cut) * width * 4, width, colour, r, g, b);
        uint8_t *const to = out.y + static_cast<ptrdiff_t>(y) * out.y_stride;
        const float keep = y % 2 ? 1.f : 0.f;
        for (size_t x = 0; x < width; x++) {
            const float luma = 0.299f * r[x] + 0.587f * g[x] + 0.114f * b[x];
            to[x] = byte(16 + kY * luma);
            sum_b[x] = keep * sum_b[x] + b[x] - luma;
            sum_r[x] = keep * sum_r[x] + r[x] - luma;
        }
        if (y % 2 == 0) continue;
        const ptrdiff_t at = static_cast<ptrdiff_t>(y / 2) * out.uv_stride;
        for (size_t x = 0; x < half; x++) {
            const uint8_t u = byte(128 + kB / 4 * (sum_b[2 * x] + sum_b[2 * x + 1])), v = byte(128 + kR / 4 * (sum_r[2 * x] + sum_r[2 * x + 1]));
            if (out.interleaved) out.u[at + static_cast<ptrdiff_t>(2 * x)] = u, out.u[at + static_cast<ptrdiff_t>(2 * x + 1)] = v;
            else out.u[at + static_cast<ptrdiff_t>(x)] = u, out.v[at + static_cast<ptrdiff_t>(x)] = v;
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
