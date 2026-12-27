// SPDX-License-Identifier: GPL-2.0-only
// Y, U, V lines into an RGBX frame: black and white levels, noise reduction, in-between lines between fields.
#pragma once
#include <array>
#include <cstdint>
#include <functional>
#include <vector>

#include "analog/colour.h"
#include "vrx/core.h"

namespace vrx::analog {

class Picture {
public:
    // rows: lines [y0, y1) of the frame, kWidth RGBX pixels in each
    using Sink = std::function<void(const uint8_t *rows, int y0, int y1)>;
    explicit Picture(Sink sink) : sink_(std::move(sink)) {}

    void start(const Standard &s);
    void set(const vrx_picture &options) { options_ = options; }
    // noise, colour_noise: luma and color noise, IRE. interlaced: adjacent lines belong to the other field
    void row(int row, Yuv &line, float noise, float colour_noise, bool interlaced);
    void field_end();  // levels for the next field

private:
    // Whole numbers of 1 / kUnit IRE: twice as many points in one register, and the frame takes three times less memory
    static constexpr int kUnit = 64;
    static constexpr size_t kRoom = kWidth + 16, kColourRoom = kRoom / 2;  // so that whole registers fit
    struct Line {
        alignas(32) std::array<int16_t, kRoom> y{};
        alignas(32) std::array<int16_t, kColourRoom + 16> u{}, v{};
    };
    struct Row {
        Line now;
        alignas(32) std::array<int16_t, kRoom> moved{};  // luma change since the previous frame
        bool filled = false;
    };
    static void smooth(Yuv &line, const Row *above, float noise, float colour_noise);
    static void keep(const Yuv &line, Row &row);
    static void between(const Row &above, const Row &middle, const Row &below, float noise, Line &out);
    void convert(const Line &line, uint8_t *out) const;  // writes kRoom pixels

    const Sink sink_;
    const Standard *standard_ = &kNtsc;
    vrx_picture options_{};
    std::vector<Row> rows_;
    std::array<uint32_t, 128> histogram_{};
    float black_ = 0, white_ = 100;
    std::vector<uint8_t> out_;
};

}  // namespace vrx::analog
