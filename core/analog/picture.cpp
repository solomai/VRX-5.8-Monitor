// SPDX-License-Identifier: GPL-2.0-only
#include "analog/picture.h"

#include <algorithm>
#include <cmath>

namespace vrx::analog {
namespace {

constexpr float kFrom = -20, kStep = 1.25f;  // luma histogram, IRE

// Neighbor weight: a similar one within the noise is averaged, a different one does not cross the edge
inline float alike(float difference, float inverse) {
    const float t = std::max(0.f, 1 - difference * difference * inverse);
    return t * t;
}

}  // namespace

void Picture::start(const Standard &s) {
    standard_ = &s;
    rows_.assign(static_cast<size_t>(s.height), {});
    histogram_.fill(0);
    black_ = s.setup_ire, white_ = 100;
    out_.resize(size_t{3} * kWidth * 4);
}

void Picture::field_end() {
    uint64_t total = 0;
    for (const uint32_t n : histogram_) total += n;
    if (total > 2000) {
        const auto level = [&](double part) {
            uint64_t sum = 0;
            size_t b = 0;
            while (b + 1 < histogram_.size() && static_cast<double>(sum += histogram_[b]) < part * static_cast<double>(total)) b++;
            return kFrom + kStep * (static_cast<float>(b) + 0.5f);
        };
        // A dim camera gets more contrast, but a dark scene is not turned into a bright one
        const float black = std::clamp(level(0.01), 0.f, standard_->setup_ire + 7.5f), white = std::clamp(level(0.995), 75.f, 115.f);
        black_ += 0.05f * (black - black_);
        white_ += 0.05f * (white - white_);
    }
    histogram_.fill(0);
}

void Picture::smooth(Yuv &line, const Row *above, float noise, float colour_noise) {
    const float inverse = 1 / (9 * noise * noise), colour_inverse = 1 / (9 * colour_noise * colour_noise + 1);
    const Yuv in = line;
    const Yuv &up = above ? above->now : in;
    for (size_t k = 8; k + 8 < kWidth; k++) {
        const float y = in.y[k];
        float sum = y, weight = 1;
        const auto take = [&](float v, float share) {
            const float w = share * alike(v - y, inverse);
            sum += w * v, weight += w;
        };
        take(in.y[k - 1], 1), take(in.y[k + 1], 1), take(in.y[k - 2], 0.8f), take(in.y[k + 2], 0.8f);
        take(in.y[k - 3], 0.5f), take(in.y[k + 3], 0.5f);
        take(up.y[k], 1), take(up.y[k - 1], 0.7f), take(up.y[k + 1], 0.7f);
        line.y[k] = sum / weight;
        // Color has a narrow band anyway, it needs more distant neighbors
        const auto colour = [&](const std::array<float, kWidth> &c, const std::array<float, kWidth> &cu) {
            const float v = c[k];
            const float a = alike(c[k - 4] - v, colour_inverse), b = alike(c[k + 4] - v, colour_inverse), d = 3 * alike(cu[k] - v, colour_inverse);
            const float e = alike(c[k - 8] - v, colour_inverse), f = alike(c[k + 8] - v, colour_inverse);
            return (v + a * c[k - 4] + b * c[k + 4] + d * cu[k] + e * c[k - 8] + f * c[k + 8]) / (1 + a + b + d + e + f);
        };
        line.u[k] = colour(in.u, up.u);
        line.v[k] = colour(in.v, up.v);
    }
}

// A line between two lines of the new field. What is still stays from the previous field at full sharpness,
// and where there is motion, lines are drawn along the most similar direction.
void Picture::between(const Row &above, const Row &middle, const Row &below, float noise, Yuv &out) const {
    const auto &a = above.now.y, &b = below.now.y;
    std::array<float, kWidth> best, value;
    for (size_t k = 0; k < kWidth; k++) best[k] = std::fabs(a[k] - b[k]) * 3, value[k] = 0.5f * (a[k] + b[k]);
    for (int d = 1; d <= 4; d++)
        for (const int way : {d, -d})
            for (int k = 6; k < kWidth - 6; k++) {
                const auto at = static_cast<size_t>(k);
                const float *const p = &a[at] + way, *const q = &b[at] - way;
                const float cost = std::fabs(p[-1] - q[-1]) + std::fabs(p[0] - q[0]) + std::fabs(p[1] - q[1]) + 4.f * static_cast<float>(d) + 2 * noise;
                const bool better = cost < best[at];
                value[at] = better ? 0.5f * (p[0] + q[0]) : value[at];
                best[at] = better ? cost : best[at];
            }
    const float still = 3 + 2.5f * noise, range = 1 / (4 + 2 * noise);
    const float have = middle.filled ? 1.f : 0.f;
    for (size_t k = 0; k < kWidth; k++) {
        const float moved = std::max(above.moved[k], below.moved[k]);
        const float weave = have * std::clamp(1 - (moved - still) * range, 0.f, 1.f);
        out.y[k] = value[k] + weave * (middle.now.y[k] - value[k]);
        const float u = 0.5f * (above.now.u[k] + below.now.u[k]), v = 0.5f * (above.now.v[k] + below.now.v[k]);
        out.u[k] = u + weave * (middle.now.u[k] - u);
        out.v[k] = v + weave * (middle.now.v[k] - v);
    }
}

void Picture::convert(const Yuv &line, uint8_t *out) const {
    const float black = options_.auto_levels ? black_ : standard_->setup_ire, white = options_.auto_levels ? white_ : 100;
    const float gain = 255 / (white - black);
    const float rv = gain / 0.877f, gu = -0.39473f * gain, gv = -0.58081f * gain, bu = gain / 0.492f;
    std::array<uint32_t, kWidth> pixels;
    const auto level = [](float v) { return static_cast<uint32_t>(static_cast<int32_t>(std::clamp(v, 0.f, 255.f) + 0.5f)); };
    for (size_t k = 0; k < kWidth; k++) {
        const float y = (line.y[k] - black) * gain;
        pixels[k] = level(y + rv * line.v[k]) | level(y + gu * line.u[k] + gv * line.v[k]) << 8 | level(y + bu * line.u[k]) << 16 | 0xFF000000u;
    }
    std::copy_n(reinterpret_cast<const uint8_t *>(pixels.data()), sizeof pixels, out);
}

void Picture::row(int number, Yuv &line, float noise, float colour_noise, bool interlaced) {
    const auto at = static_cast<size_t>(number);
    Row *const above = number >= 2 && rows_[at - 2].filled ? &rows_[at - 2] : nullptr;
    if (options_.noise_filter && options_.comb && noise > 0.7f) smooth(line, above, noise, colour_noise);

    for (size_t k = 40; k < kWidth - 40; k += 4) {
        const float b = std::clamp((line.y[k] - kFrom) / kStep, 0.f, 127.f);
        histogram_[static_cast<size_t>(b)]++;
    }

    Row &here = rows_[at];
    std::array<float, kWidth + 4> change{};
    for (size_t k = 0; k < kWidth; k++) change[k + 2] = std::fabs(line.y[k] - here.now.y[k]);
    for (size_t k = 0; k < kWidth; k++)
        here.moved[k] = here.filled ? 0.25f * (change[k] + change[k + 4]) + 0.5f * std::max(change[k + 1], std::max(change[k + 2], change[k + 3])) : 1e3f;
    here.now = line;
    here.filled = true;

    const size_t stride = size_t{kWidth} * 4;
    if (options_.smooth_lines && above) {
        Yuv middle;
        between(*above, rows_[at - 1], here, noise, middle);
        convert(middle, out_.data());
        convert(line, out_.data() + stride);
        sink_(out_.data(), number - 1, number + 1);
    } else {
        convert(line, out_.data());
        const bool twice = !interlaced && number + 1 < standard_->height;
        if (twice) std::copy_n(out_.data(), stride, out_.data() + stride);
        sink_(out_.data(), number, number + (twice ? 2 : 1));
    }
}

}  // namespace vrx::analog
