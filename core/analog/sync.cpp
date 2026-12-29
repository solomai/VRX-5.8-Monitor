// SPDX-License-Identifier: GPL-2.0-only
#include "analog/sync.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include "analog/front_end.h"
#include "analog/simd.h"

namespace vrx::analog {
using namespace simd;
namespace {

constexpr float kHole = 1e9f;  // no sample

float mean(const float *from, const float *to) {
    float sum = 0;
    for (const float *x = from; x < to; x++) sum += *x;
    return sum / static_cast<float>(to - from);
}

}  // namespace

void Samples::forget(int64_t before) {
    const int64_t n = before - begin();
    if (n > 1 << 16) data_.erase(data_.begin(), data_.begin() + n);
}

void LineSearch::push(const float *x, size_t n) {
    size_t k = 0;
    const auto one = [&] {
        sum_ += x[k++];
        if (++part_ == kStep) data_.push_back(sum_ / kStep), sum_ = 0, part_ = 0;
    };
    while (part_ && k < n) one();
    size_t made = data_.size();
    constexpr size_t kGroup = kStep * kLanes;
    data_.resize(made + (n - k) / kGroup * kLanes);
    for (; k + kGroup <= n; k += kGroup, made += kLanes) {
        V steps[kLanes];
        for (size_t s = 0; s < kLanes; s++) {
            steps[s] = load(x + k + s * kStep);
            if constexpr (kLanes < kStep) steps[s] += load(x + k + s * kStep + kLanes);
        }
        store(&data_[made], totals(steps) / static_cast<float>(kStep));
    }
    while (k < n) one();
    if (data_.size() > 2 * kKeep) {
        const size_t gone = data_.size() - kKeep;
        data_.erase(data_.begin(), data_.begin() + static_cast<std::ptrdiff_t>(gone));
        begin_ += static_cast<int64_t>(gone) * kStep;
    }
}

void LineSearch::jump(int64_t lost) {
    const int64_t end = begin_ + static_cast<int64_t>(data_.size()) * kStep + part_ + lost;
    const int64_t holes = (part_ + lost) / kStep + 1;
    if (holes > static_cast<int64_t>(kKeep)) {
        data_.clear();
        begin_ = end;
        sum_ = 0, part_ = 0;
        return;
    }
    data_.insert(data_.end(), static_cast<size_t>(holes), kHole);
    // Then exactly by kStep again: extra samples of the last hole are skipped within the search error
    begin_ += end - (begin_ + static_cast<int64_t>(data_.size()) * kStep);
    sum_ = 0, part_ = 0;
}

std::optional<LineSearch::Found> LineSearch::fold(const Standard &s, int lines) const {
    const double period = s.line_us * kVideoMhz / kStep;  // in data_ samples
    const auto n = static_cast<size_t>(period * lines);
    if (data_.size() < n) return {};
    const size_t from = data_.size() - n;
    std::array<double, kBins> sum{}, squares{};
    std::array<int, kBins> count{};
    double phase = 0;
    const double step = kBins / period;
    for (size_t k = from; k < data_.size(); k++) {
        const auto bin = static_cast<size_t>(phase);
        phase += step;
        if (phase >= kBins) phase -= kBins;
        const double v = data_[k];
        if (v == kHole) continue;
        sum[bin] += v, squares[bin] += v * v, count[bin]++;
    }
    std::array<double, 2 * kBins> level{}, spread{};
    for (size_t b = 0; b < kBins; b++) {
        if (count[b] < lines / 4) return {};
        level[b] = level[b + kBins] = sum[b] / count[b];
        spread[b] = spread[b + kBins] = std::max(0.0, squares[b] / count[b] - level[b] * level[b]) / count[b];
    }
    const double bin_us = s.line_us / kBins;
    const auto bins = [bin_us](double us) { return static_cast<int>(std::lround(us / bin_us)); };
    const auto average = [](const auto &x, int a, int b) {
        double v = 0;
        for (int k = a; k < b; k++) v += x[static_cast<size_t>((k + kBins) % kBins)];
        return v / (b - a);
    };
    double best = 0, best_tip = 0, best_blank = 0;
    int at = -1;
    for (int k = 0; k < kBins; k++) {
        const double tip = average(level, k + 1, k + bins(kSyncUs)), before = average(level, k - bins(1.3), k - 1),
                     after = average(level, k + bins(5.2), k + bins(9.0));
        // The blanking level must be the same on both sides of the pulse
        const double depth = (before + after) / 2 - tip, score = depth - std::fabs(before - after) / 2;
        if (score > best) best = score, best_tip = tip, best_blank = (before + after) / 2, at = k;
    }
    if (at < 0 || best < 0.8 || best > 6) return {};
    const double error = std::sqrt(average(spread, at + 1, at + bins(kSyncUs)) / bins(4) + average(spread, at + bins(5.2), at + bins(9.0)) / bins(4));
    Found f{&s, 0, static_cast<float>(best_tip), static_cast<float>(best_blank), static_cast<float>(best / std::max(error, 1e-4))};
    // A more precise edge: where the level crosses the middle between blanking and the tip
    const double middle = (best_tip + best_blank) / 2;
    double edge = at;
    for (int k = at - 2; k <= at + 2; k++) {
        const double a = level[static_cast<size_t>((k + kBins) % kBins)], b = level[static_cast<size_t>((k + 1 + kBins) % kBins)];
        if (a >= middle && b < middle) edge = k + (a - middle) / (a - b);
    }
    f.at = static_cast<double>(begin_) + (static_cast<double>(from) + edge / step) * kStep + (kStep - 1) / 2.0;
    return f;
}

std::optional<LineSearch::Found> LineSearch::find(bool weak) const {
    // A strong signal is visible after 48 lines (3 ms), a weak one after 200 (13 ms)
    for (const int lines : {48, 200}) {
        if (lines > 48 && !weak) break;
        const auto ntsc = fold(kNtsc, lines), pal = fold(kPal, lines);
        const auto &best = !pal || (ntsc && ntsc->sureness > pal->sureness) ? ntsc : pal;
        if (best && best->sureness > kSure) return best;
    }
    return {};
}

void LineTracker::start(const LineSearch::Found &f) {
    // The last line that started at the found place; decode will catch up with the next ones
    at_ = f.at;
    period_ = usual_ = f.standard->line_us * kVideoMhz;
    p_at_ = 16, p_both_ = 0, p_period_ = 0.02;
    error_ = 4;
    tip_ = f.tip, blank_ = f.blank;
    mean_ = depth(), variance_ = mean_ * mean_ / 4, snr_ = 4;
    torn_ = false;
    before_.reset();
}

void LineTracker::spread() {
    p_at_ += 2 * p_both_ + p_period_ + 0.0004;  // the camera's own jitter: ~1 ns per line
    p_both_ += p_period_;
    p_period_ += 1e-8;
}

namespace {
constexpr auto us = [](double v) { return static_cast<int64_t>(std::lround(v * kVideoMhz)); };
}

LineTracker::Levels LineTracker::levels(const Samples &samples) const {
    const float *const x = samples.at(static_cast<int64_t>(std::llround(at_)));
    const float back = mean(x + us(5.1), x + us(9.0)), front = mean(x - us(1.25), x - us(0.25));
    return {mean(x + us(0.6), x + us(4.1)), 0.8f * back + 0.2f * front};
}

// Quality: whether the pulse is really here. On pure noise the mean depth tends to zero, while the spread does not
void LineTracker::judge(float deep) {
    mean_ += 0.04f * (deep - mean_);
    variance_ += 0.04f * ((deep - mean_) * (deep - mean_) - variance_);
    snr_ = mean_ <= 0 ? 0 : std::min(999.f, mean_ * mean_ / std::max(variance_, 1e-6f));
}

bool LineTracker::coast(const Samples &samples, bool plain) {
    torn_ = false;
    broad_ = {};
    if (!samples.has(at_ - kReach, at_ + period_ + 2 * kVideoMhz)) return false;
    if (!before_) before_ = {mean_, variance_, snr_};
    const Levels now = levels(samples);
    if (plain) judge(now.blank - now.tip);
    return true;
}

bool LineTracker::measure(const Samples &samples, bool plain, bool faded) {
    if (before_ && !faded) mean_ = (*before_)[0], variance_ = (*before_)[1], snr_ = (*before_)[2];
    before_.reset();
    if (!samples.has(at_ - 2 * kVideoMhz, at_ + period_ + 2 * kVideoMhz)) return false;
    const auto p = static_cast<int64_t>(std::llround(at_));
    const float *const x = samples.at(p);

    const auto [tip, blank] = levels(samples);
    const float deep = blank - tip;

    // Edge by area: how much time around it the level is still above the middle
    const int64_t half = us(1.2);
    const float base = tip_, scale = 1 / std::max(depth(), 0.1f);
    float area = 0;
    for (int64_t k = -half; k < half; k++) area += std::clamp((x[k] - base) * scale, -0.5f, 1.5f);
    const double error = static_cast<double>(p - half) - 0.5 + area - at_;

    const double expected = p_at_ + error_;
    const double limit = 3 * std::sqrt(expected);
    // A broken line: the edge is misplaced or the pulse has the wrong depth, and noise cannot explain it
    torn_ = plain && snr_ > 20 && (std::fabs(error) > std::max(4.0, 2 * limit) || std::fabs(deep - depth()) > std::max(0.5f * depth(), 5 * std::sqrt(variance_)));
    const double used = std::clamp(error, -limit, limit);
    error_ += 0.03 * (std::clamp(used * used - p_at_, 0.002, 60.0) - error_);
    const double gain = p_at_ / expected, gain_period = p_both_ / expected;
    at_ += gain * used;
    period_ = std::clamp(period_ + gain_period * used, 0.98 * usual_, 1.02 * usual_);  // the checks of the buffer count on it
    p_period_ -= gain_period * p_both_;
    p_both_ -= gain * p_both_;
    p_at_ -= gain * p_at_;

    if (plain) {
        judge(deep);
        if (!torn_) {
            const float quick = snr_ > 300 ? 0.15f : 0.04f;
            tip_ += 0.04f * (tip - tip_);
            blank_ += quick * (blank - blank_);
        }
    }
    const float half_line = static_cast<float>(period_ / 2);
    for (size_t h = 0; h < 2; h++) {
        const float *const y = x + (h ? static_cast<int64_t>(half_line) : 0);
        broad_[h] = std::clamp((blank_ - mean(y + us(5.2), y + us(26.5))) * scale, -0.5f, 1.2f);
    }
    return samples.has(at_ - kReach, at_ + period_ + kReach);  // the correction may have moved the line to the edge of the buffer
}

bool FieldTracker::near_sync(int64_t half) const {
    if (!locked_) return false;
    const int64_t d = (half - start_) % standard_->field_halves;
    return d < 2 * standard_->broad + 2 || d > standard_->field_halves - standard_->broad - 4;
}

void FieldTracker::push(float broad) {
    last_[static_cast<size_t>(half_ % 8)] = broad;
    half_++;
    float sum = 0;
    const int m = standard_->broad;
    for (int k = 1; k <= m; k++) sum += last_[static_cast<size_t>((half_ - k + 8) % 8)];
    if (sum > best_ && sum > 0.6f * static_cast<float>(m)) {
        best_ = sum;
        best_at_ = half_ - m;
    } else if (best_ > 0 && half_ - best_at_ - m >= 3) {
        accept(best_at_, best_);
        best_ = 0;
    }
    if (locked_ && half_ > start_ + standard_->field_halves + 12) {  // pulses are not visible: keep counting on our own
        start_ += standard_->field_halves;
        if (++missed_ > 50) locked_ = false;
    }
}

void FieldTracker::accept(int64_t at, float sum) {
    const int64_t length = at - start_;
    const bool expected = locked_ && std::abs(length - standard_->field_halves) <= 2;
    const bool repeated = std::abs(at - stray_at_ - standard_->field_halves) <= 2;
    if (!locked_ || expected || repeated || sum > 0.85f * static_cast<float>(standard_->broad)) {
        // An interlaced field has an odd number of half-lines. An even number in several fields in a row: a progressive camera
        same_ = expected ? (length % 2 == 0 ? std::min(same_ + 1, 8) : 0) : same_;
        start_ = at;
        locked_ = true;
        missed_ = 0;
    } else {
        stray_at_ = at;
    }
}

}  // namespace vrx::analog
