// SPDX-License-Identifier: GPL-2.0-only
// A frame as the user sees it: V8 correction and 4:3 or 16:9 format. For files; the screen does the same with a shader.
#pragma once
#include <array>
#include <cstdint>
#include <vector>

#include "pipeline/frame_keeper.h"

namespace vrx {

using ColourMatrix = std::array<float, 12>;  // 3×4 by rows, for RGB from 0 to 1
ColourMatrix colour_matrix(float brightness, float contrast, float saturation);

struct Look {
    bool wide = false;
    ColourMatrix colour = colour_matrix(0, 0, 0);
};

struct Ratio {
    int num = 1, den = 1;
};
Ratio pixel_shape(uint32_t width, uint32_t height, bool wide);  // pixel width to its height

// Y, U, V 4:2:0 per BT.601, limited range. interleaved: U and V in one plane (NV12), otherwise in two
struct Planes {
    uint8_t *y, *u, *v;
    int y_stride, uv_stride;
    bool interleaved;
    uint32_t cut = 0;  // skip this many lines at the top and at the bottom, an even number
};
void to_yuv(const Frame &frame, const ColourMatrix &colour, const Planes &out);
// Planes one after another, rows lines in the first: bytes up to the last pixel, without the rest of its line
constexpr size_t yuv_bytes(size_t width, size_t height, size_t stride, size_t rows, bool interleaved) {
    const size_t luma = stride * rows, above = height / 2 - 1;
    return interleaved ? luma + above * stride + width : luma + luma / 4 + above * (stride / 2) + width / 2;
}

// A screenshot with square pixels: the lines are the same, the width changes. RGB without gaps
struct Still {
    uint32_t width = 0, height = 0;
    std::vector<uint8_t> rgb;
};
Still to_still(const Frame &frame, const Look &look);
std::vector<uint8_t> to_png(const Still &still);  // empty: out of memory

}  // namespace vrx
