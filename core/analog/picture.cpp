// SPDX-License-Identifier: GPL-2.0-only
#include "analog/picture.h"

#include <algorithm>
#include <cmath>

#include "analog/simd.h"

namespace vrx::analog {
using namespace simd;
namespace {

constexpr float kFrom = -20, kStep = 1.25f;  // luma histogram, IRE
constexpr size_t kWhole = 2 * kLanes;        // 16-bit numbers in a register
constexpr int kGap = 24;                     // lines in a row that can be restored

// The last pixels need two more color samples
void extend(auto &colour) { colour[kColours] = colour[kColours + 1] = colour[kColours - 1]; }

// Neighbor weight: a similar one within the noise is averaged, a different one does not cross the edge
inline V alike(V difference, float inverse) {
    const V t = most(all(0), 1 - difference * difference * inverse);
    return t * t;
}

// The mean of 33 points: over a gap of many lines single points would leave stripes
auto wide(const auto &moved) {
    constexpr int kAround = 16;
    auto out = moved;
    int sum = 0;
    for (int k = 0; k < kAround; k++) sum += moved.by[static_cast<size_t>(k)];
    for (int k = 0; k < kWidth; k++) {
        if (k + kAround < kWidth) sum += moved.by[static_cast<size_t>(k + kAround)];
        if (k > kAround) sum -= moved.by[static_cast<size_t>(k - kAround - 1)];
        out.by[static_cast<size_t>(k)] = static_cast<int16_t>(sum / (std::min(k + kAround, kWidth - 1) - std::max(k - kAround, 0) + 1));
    }
    return out;
}

}  // namespace

void Picture::start(const Standard &s) {
    standard_ = &s;
    Row none;
    none.moved.by.fill(kAll);
    rows_.assign(static_cast<size_t>(s.height), none);
    last_ = -1;
    histogram_.fill(0);
    black_ = s.setup_ire, white_ = 100;
    out_.resize((size_t{2} * kWidth + kRoom) * 4);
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
    last_ = -1;
}

// above: the line above in this field. before: this line in the previous frame
void Picture::smooth(Yuv &line, const Row *above, const Row *before, float noise, float colour_noise) {
    const float inverse = 1 / (9 * noise * noise), colour_inverse = 1 / (9 * colour_noise * colour_noise + 1);
    const Yuv in = line;
    const auto floats = [](const Line &from, Yuv &to) {
        const auto all_of = [](const auto &x, float *out, size_t n) {
            for (size_t k = 0; k < n; k += kWhole) {
                const S v = load<S>(&x[k]);
                store(out + k, widen_low(v) / float{kUnit}), store(out + k + kLanes, widen_high(v) / float{kUnit});
            }
        };
        all_of(from.y, to.y.data(), kWidth), all_of(from.u, to.u.data(), kColourRoom), all_of(from.v, to.v.data(), kColourRoom);
    };
    Yuv up = in, old = in;
    if (above) floats(above->now, up);
    // Where nothing has changed since the previous frame, it counts as much as all the neighbors together. The change is averaged
    // with its sign: over nine points noise cancels out and even faint motion does not, three points keep thin things
    alignas(32) std::array<float, kWidth> same{};
    alignas(32) std::array<float, kColourRoom> same_colour{};
    if (before) {
        floats(before->now, old);
        const auto near_zero = [](V sum, float points, float limit) { return most(all(0), 1 - sum * sum * (1 / (points * points * limit * limit))); };
        alignas(32) std::array<float, kWidth + 2 * kLanes> change{};
        for (size_t k = 0; k < kWidth; k += kLanes) store(&change[k + 4], load(&in.y[k]) - load(&old.y[k]));
        for (size_t k = 0; k < kWidth; k += kLanes) {
            const auto at = [&](size_t offset) { return load(&change[k + offset]); };
            const V three = at(3) + at(4) + at(5), nine = three + at(0) + at(1) + at(2) + at(6) + at(7) + at(8), n = near_zero(nine, 9, noise);
            store(&same[k], n * n * near_zero(three, 3, 1.7f * noise));
        }
        for (size_t k = 0; k < kColours; k += kLanes) {
            const V u = load(&in.u[k]) - load(&old.u[k]), v = load(&in.v[k]) - load(&old.v[k]);
            store(&same_colour[k], evens(load(&same[2 * k]), load(&same[2 * k + kLanes])) * near_zero(u, 1, 1.5f * colour_noise + 1) * near_zero(v, 1, 1.5f * colour_noise + 1));
        }
    }
    // The weight between two points of the line is the same for both, so it is computed once: near[d][k] is between k and k + step
    const auto weights = [](const float *x, size_t from, size_t to, size_t step, float share, float limit, float *near) {
        for (size_t k = from - step; k < to; k += kLanes) store(near + k, share * alike(load(x + k + step) - load(x + k), limit));
    };
    alignas(32) std::array<std::array<float, kWidth>, 3> near;
    constexpr size_t kFirst = 8, kLast = kWidth - 8;
    constexpr float kShare[3] = {1, 0.8f, 0.5f};
    for (size_t d = 0; d < 3; d++) weights(in.y.data(), kFirst, kLast, d + 1, kShare[d], inverse, near[d].data());
    for (size_t k = kFirst; k < kLast; k += kLanes) {
        const V y = load(&in.y[k]);
        V sum = y, weight = all(1);
        for (size_t d = 1; d <= 3; d++) {
            const V before = load(&near[d - 1][k - d]), after = load(&near[d - 1][k]);
            sum += before * load(&in.y[k - d]) + after * load(&in.y[k + d]), weight += before + after;
        }
        const auto take = [&](size_t at, float share) {
            const V x = load(&up.y[at]), w = share * alike(x - y, inverse);
            sum += w * x, weight += w;
        };
        take(k, 1), take(k - 1, 0.7f), take(k + 1, 0.7f);
        const V s = load(&same[k]) * weight;
        store(&line.y[k], (sum + s * load(&old.y[k])) / (weight + s));
    }
    // Color has a narrow band anyway, it needs more distant neighbors
    const auto colour = [&](const auto &x, const auto &over, const auto &was, auto &out) {
        constexpr size_t kFrom = kFirst / 2, kTo = kLast / 2;
        weights(x.data(), kFrom, kTo, 2, 1, colour_inverse, near[0].data());
        weights(x.data(), kFrom, kTo, 4, 1, colour_inverse, near[1].data());
        for (size_t k = kFrom; k < kTo; k += kLanes) {
            const V v = load(&x[k]), o = load(&over[k]), d = 3 * alike(o - v, colour_inverse);
            const V a = load(&near[0][k - 2]), b = load(&near[0][k]), e = load(&near[1][k - 4]), f = load(&near[1][k]);
            const V sum = v + a * load(&x[k - 2]) + b * load(&x[k + 2]) + d * o + e * load(&x[k - 4]) + f * load(&x[k + 4]);
            const V weight = 1 + a + b + d + e + f, s = load(&same_colour[k]) * weight;
            store(&out[k], (sum + s * load(&was[k])) / (weight + s));
        }
    };
    colour(in.u, up.u, old.u, line.u), colour(in.v, up.v, old.v, line.v);
}

// The line into its place in the frame, and how much its luma has changed there. The change keeps its sign until neighboring
// points are added up: noise cancels out there, motion does not. A sharp edge trembles from frame to frame even where nothing
// moves, so a shift by 0.4 of a pixel does not count
void Picture::keep(const Yuv &line, Row &row) {
    constexpr float kMost = 240 * kUnit, kMostColour = 100 * kUnit;  // sums still fit 16 bits
    const auto whole = [](const float *from, float limit) {
        const auto one = [&](const float *x) { return least(most(load(x) * float{kUnit}, all(-limit)), all(limit)); };
        return narrow(one(from), one(from + kLanes));
    };
    alignas(32) std::array<int16_t, kWidth + 2 * kWhole> change{}, was{}, is{};  // halves, from the third element on
    for (size_t k = 0; k < kWidth; k += kWhole) {
        const S now = whole(&line.y[k], kMost);
        const S old = load<S>(&row.now.y[k]);
        store(&was[k + 2], old >> 1), store(&is[k + 2], now >> 1);
        store(&change[k + 2], S((now >> 1) - (old >> 1)));
        store(&row.now.y[k], now);
    }
    for (size_t k = 0; k < kColourRoom; k += kWhole) store(&row.now.u[k], whole(&line.u[k], kMostColour)), store(&row.now.v[k], whole(&line.v[k], kMostColour));
    extend(row.now.u), extend(row.now.v);
    if (row.filled) {
        for (size_t k = 0; k < kWidth; k += kWhole) {
            const auto at = [&](size_t offset) { return load<S>(&change[k + offset]); };
            const S three = (at(1) >> 2) + (at(2) >> 1) + (at(3) >> 2), five = (at(0) >> 2) + (at(4) >> 2) + (three >> 1);
            const auto slope = [&](const auto &x) {  // the steepest of three points
                const auto y = [&](size_t offset) { return load<S>(&x[k + offset]); };
                return most(distance(y(2), y(0)), most(distance(y(3), y(1)), distance(y(4), y(2))));
            };
            const S trembles = part_of(least(slope(was), slope(is)), all16(static_cast<int16_t>(0.4f * 32768)));
            store(&row.moved.by[k], most(S((most(distance(three, S{}), distance(five, S{})) << 1) - trembles), S{}));
        }
    }
    row.filled = true;
}

// A line between two lines of the new field. What is still stays at full sharpness, and where there is motion, lines are drawn
// along the most similar direction. A wrong one would make bright and dark dots, so a point does not go beyond its neighbors
// above and below
void Picture::between(const Line &above, const Line &still, const Line &below, const Moved &moved, float noise, Line &out) {
    const int16_t *const a = above.y.data(), *const b = below.y.data();
    // Two points opposite each other along every direction, four pixels aside at most: their difference and sum. The first is straight
    constexpr int kAside = 4;
    struct Direction {
        S penalty;
        alignas(32) std::array<int16_t, kRoom + 2 * kWhole> apart, sum;
    };
    std::array<Direction, 2 * kAside + 1> directions;
    for (size_t n = 0; n < directions.size(); n++) {
        Direction &to = directions[n];
        const int aside = static_cast<int>(n + 1) / 2, way = n % 2 ? aside : -aside;
        to.penalty = n ? all16(static_cast<int16_t>((7 * static_cast<float>(aside) + 5 * noise) * kUnit)) : S{};
        for (size_t k = 0; k < 2 * kWhole; k += kWhole) store(&to.apart[k], S{}), store(&to.sum[k], S{});
        for (int k = kAside; k < kWidth; k += static_cast<int>(kWhole)) {
            const S x = load<S>(a + k + way), y = load<S>(b + k - way);
            store(&to.apart[kWhole + static_cast<size_t>(k)], distance(x, y)), store(&to.sum[kWhole + static_cast<size_t>(k)], S(x + y));
        }
    }
    static constexpr auto kInside = [] {  // directions are not searched for at the very edge
        std::array<int16_t, kRoom> inside{};
        for (size_t k = 8; k < kWidth - 8; k++) inside[k] = -1;
        return inside;
    }();

    const S full = all16(static_cast<int16_t>((2.5f + noise) * kUnit));  // up to this change everything is still
    const float width = (3 + 1.2f * noise) * kUnit;                       // ... and beyond this one more it moves
    int shift = 0;
    while (static_cast<int>(width) << (shift + 1) < 32768) shift++;
    const S limit = add_within(full, all16(static_cast<int16_t>(width))), most_still = all16(static_cast<int16_t>(width));
    const S to_share = all16(static_cast<int16_t>(16383.f * 32768 / static_cast<float>(static_cast<int>(width) << shift)));
    const S beyond = all16(5 * kUnit);
    alignas(32) std::array<int16_t, kRoom + kWhole> weave{};
    for (size_t k = 0; k < kWidth; k += kWhole) {
        const auto cost = [&](const Direction &way) {
            const auto apart = [&](size_t offset) { return load<S>(&way.apart[kWhole - 2 + k + offset]); };
            return add_within(add_within(add_within(apart(0), apart(1)), add_within(apart(2), apart(3))), add_within(apart(4), way.penalty));
        };
        const S x = load<S>(a + k), y = load<S>(b + k);
        S best = cost(directions[0]) & load<S>(&kInside[k]), sum = x + y;
        for (size_t n = 1; n < directions.size(); n++) {
            const S here = cost(directions[n]);
            sum = here < best ? load<S>(&directions[n].sum[kWhole + k]) : sum;
            best = least(here, best);
        }
        const S stays = least(most(S(limit - load<S>(&moved.by[k])), S{}), most_still);
        const S share = S(part_of(S(stays << shift), to_share) << 1);
        store(&weave[k], share);
        const S value = least(most(S(sum >> 1), S(least(x, y) - beyond)), S(most(x, y) + beyond));
        store(&out.y[k], S(value + part_of(load<S>(&still.y[k]) - value, share)));
    }
    const auto colour = [&](const auto &x, const auto &old, const auto &y, auto &to) {
        for (size_t k = 0; k < kColours; k += kWhole) {
            const S value = S(load<S>(&x[k]) + load<S>(&y[k])) >> 1;
            store(&to[k], S(value + part_of(load<S>(&old[k]) - value, evens(load<S>(&weave[2 * k]), load<S>(&weave[2 * k + kWhole])))));
        }
        extend(to);
    };
    colour(above.u, still.u, below.u, out.u), colour(above.v, still.v, below.v, out.v);
}

void Picture::convert(const Line &line, uint8_t *out) const {
    const float black = options_.auto_levels ? black_ : standard_->setup_ire, white = options_.auto_levels ? white_ : 100;
    const float gain = 255 / (white - black);
    // Sums are in units of 1/16 of a level. Values are multiplied by 2 and by 4 first: this way they use all 16 bits
    constexpr float kSixteenths = 16.f / kUnit * 32768;
    const auto times = [](float x) { return all16(static_cast<int16_t>(std::lround(x))); };
    const S y_gain = times(gain * kSixteenths / 2), zero = times(black * kUnit);
    const S rv = times(gain / 0.877f * kSixteenths / 4), gu = times(-0.39473f * gain * kSixteenths / 4), gv = times(-0.58081f * gain * kSixteenths / 4),
            bu = times(gain / 0.492f * kSixteenths / 4);
    const auto level = [](S x) { return least(most(S(add_within(x, all16(8)) >> 4), S{}), all16(255)); };
    S last_u = all16(line.u[0]), last_v = all16(line.v[0]);
    for (size_t k = 0; k < kRoom; k += 2 * kWhole) {
        // A pixel between two color samples: four of them around it with weights -1, 9, 9, -1 of 16
        const auto spread = [&](const auto &c, S &last) {
            const S here = load<S>(&c[k / 2]);
            const S near = S(here + load<S>(&c[k / 2 + 1])) >> 1, far = S(previous(last, here) + load<S>(&c[k / 2 + 2])) >> 1;
            const S middle = near + (S(near - far) >> 3);
            last = here;
            return std::array{zip_low(here << 2, middle << 2), zip_high(here << 2, middle << 2)};
        };
        const auto u = spread(line.u, last_u), v = spread(line.v, last_v);
        for (size_t half = 0; half < 2; half++) {
            const size_t at = k + half * kWhole;
            const S y = part_of(S((load<S>(&line.y[at]) - zero) << 1), y_gain);
            const S red = level(add_within(y, part_of(v[half], rv)));
            const S green = level(add_within(add_within(y, part_of(u[half], gu)), part_of(v[half], gv)));
            const S blue = level(add_within(y, part_of(u[half], bu)));
            const S rg = red | green << 8, bx = blue | all16(static_cast<int16_t>(0xFF00));
            store(out + 4 * at, zip_low(rg, bx)), store(out + 4 * at + sizeof(S), zip_high(rg, bx));
        }
    }
}

void Picture::row(int number, Yuv &line, float noise, float colour_noise, bool interlaced) {
    const auto at = static_cast<size_t>(number);
    const bool follows = last_ >= 0 && number == last_ + 2;
    if (options_.noise_filter && options_.comb && noise > 0.7f) {
        const Timed timed(probe_, kNoisePart);
        smooth(line, follows ? &rows_[at - 2] : nullptr, rows_[at].filled ? &rows_[at] : nullptr, noise, colour_noise);
        noise *= 0.45f;  // so much is left where nothing moves
    }

    for (size_t k = 40 + at * 5 % 16; k < kWidth - 40; k += 16) {
        const float b = std::clamp((line.y[k] - kFrom) / kStep, 0.f, 127.f);
        histogram_[static_cast<size_t>(b)]++;
    }

    keep(line, rows_[at]);
    const bool gap = last_ >= 0 && number > last_ + 2 && number <= last_ + 2 + 2 * kGap;
    if (gap) {
        // A line at the edge of a gap has one neighbor less to take the color out, and letters look different there: only what
        // has changed at both edges moves
        const Moved a = wide(rows_[static_cast<size_t>(last_)].moved), b = wide(rows_[at].moved);
        Moved moved;
        for (size_t k = 0; k < kRoom; k++) moved.by[k] = std::min(a.by[k], b.by[k]);
        restore(last_, number, moved, noise);
        for (int lost = last_ + 2; lost < number; lost += 2) draw(lost, true, noise, interlaced);
    }
    last_ = number;
    draw(number, follows || gap, noise, interlaced);
}

// The lines lost between two others of the same field, the one in the middle first. What is still comes from the previous frame
void Picture::restore(int above, int below, const Moved &moved, float noise) {
    const int middle = above + (below - above) / 4 * 2;
    if (middle == above) return;
    Row &lost = rows_[static_cast<size_t>(middle)];
    Line line;
    if (lost.filled) lost.moved = moved;
    {
        const Timed timed(probe_, kLinesPart);
        between(rows_[static_cast<size_t>(above)].now, lost.now, rows_[static_cast<size_t>(below)].now, lost.moved, noise, line);
    }
    lost.now = line;
    lost.filled = true;
    restore(above, middle, moved, noise), restore(middle, below, moved, noise);
}

// follows: the line above in the same field is there, so the one between them can be drawn too
void Picture::draw(int number, bool follows, float noise, bool interlaced) {
    const auto at = static_cast<size_t>(number);
    const Row &here = rows_[at];
    const size_t stride = size_t{kWidth} * 4;
    if (options_.smooth_lines && follows) {
        const Row &above = rows_[at - 2], &still = rows_[at - 1];
        Moved moved;
        // The line of the previous field has its own change too: a thing that was only there leaves no trace
        for (size_t k = 0; k < kWidth; k += kWhole)
            store(&moved.by[k], most(load<S>(&still.moved.by[k]), most(load<S>(&above.moved.by[k]), load<S>(&here.moved.by[k]))));
        Line middle;
        {
            const Timed timed(probe_, kLinesPart);
            between(above.now, still.now, here.now, moved, noise, middle);
        }
        const Timed timed(probe_, kOutputPart);
        convert(middle, out_.data());
        convert(here.now, out_.data() + stride);
        sink_(out_.data(), number - 1, number + 1);
    } else {
        const Timed timed(probe_, kOutputPart);
        convert(here.now, out_.data());
        const bool twice = !interlaced && number + 1 < standard_->height;
        if (twice) std::copy_n(out_.data(), stride, out_.data() + stride);
        sink_(out_.data(), number, number + (twice ? 2 : 1));
    }
}

}  // namespace vrx::analog
