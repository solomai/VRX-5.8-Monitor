// SPDX-License-Identifier: GPL-2.0-only
#include "analog/decoder.h"

#include <algorithm>
#include <cmath>
#include <optional>

#include "analog/math.h"
#include "analog/simd.h"

namespace vrx::analog {
using namespace simd;
namespace {

constexpr float kSureSync = 1.5f;     // below this we search for sync again
constexpr int kPoorLines = 24;        // 1,5 ms
constexpr int kBlindLines = 2;        // beyond this the transmitter is no longer visible: the screen keeps the last frame, not noise
constexpr int kGiveUpLines = 8000;    // 0.5 s
// How many lines without a carrier can be hidden in a row. The reserve grows back by one line per kFadedRest good ones:
// when the signal is on the edge all the time, such lines occur scattered, and without this the picture would quietly
// freeze.
constexpr int kFadedLines = 24, kFadedRest = 2;
constexpr int kSettleLines = 120;      // the line period is refined for this many lines. Until then the color phase moves, although it is steady in the signal
constexpr int64_t kSearchEvery = 40000;  // 2 ms
constexpr double kMargin = 2 * kVideoMhz;
static_assert(kMargin > LineTracker::kReach);

}  // namespace

Decoder::Decoder(std::function<void(const Rows &)> sink, Hints &hints)
    : sink_(std::move(sink)), hints_(hints), kernel_(kPhases),
      picture_([this](const uint8_t *rows, int y0, int y1) { sink_({rows, kWidth, standard_->height, y0, y1}); }) {
    // Conversion from 20 MS/s to the 13.5 MHz grid: a 6 MHz filter for each fractional shift
    constexpr int kFine = static_cast<int>(kPhases * kTaps);
    const auto h = low_pass(kFine + 1, 6 / kVideoMhz / kPhases, 4);
    for (size_t p = 0; p < kPhases; p++) {
        float sum = 0;
        for (size_t t = 0; t < kTaps; t++) sum += kernel_[p].h[t] = h[(t + 1) * kPhases - p];
        for (float &tap : kernel_[p].h) tap /= sum;
    }
}

void Decoder::set_picture(const vrx_picture &options) {
    options_ = options;
    picture_.set(options);
}

Decoder::Stats Decoder::stats() const {
    Stats s;
    s.fields = fields_, s.lines = lines_due_, s.broken = broken_;
    if (!standard_) return s;
    s.standard = standard_;
    s.sync_snr = tracker_.snr();
    s.line_us = tracker_.line_us();
    s.colour = colour_.on();
    return s;
}

void Decoder::decode(const float *mhz, size_t count, const std::vector<uint8_t> &gone, uint64_t lost, bool restart, Probe *probe) {
    probe_ = probe, picture_.watch(probe);
    if (restart) {
        samples_ = {}, search_ = {};
        holes_.clear();
        searched_ = 0;
        standard_ = nullptr;
        hints_.line = 0, hints_.centre_mhz = 0;
    } else if (lost) {
        samples_.jump(static_cast<int64_t>(lost));
        search_.jump(static_cast<int64_t>(lost));
    }
    std::erase_if(holes_, [this](const Hole &hole) { return hole.at < samples_.begin(); });
    for (size_t piece = 0; piece < gone.size(); piece++)
        if (gone[piece] != FrontEnd::kHere)
            holes_.push_back({samples_.end() + static_cast<int64_t>(piece * FrontEnd::kPiece + CarrierFollower::kDelay), gone[piece] == FrontEnd::kBroken});
    samples_.push(mhz, count);
    search_.push(mhz, count);
    if (!standard_ || poor_ > kPoorLines) search();
    if (!standard_) return samples_.forget(samples_.end() - 40000);
    while (standard_ && tracker_.at() + tracker_.period() + kMargin < static_cast<double>(samples_.end())) line();
    if (standard_) samples_.forget(static_cast<int64_t>(tracker_.at() - 2 * kMargin));
}

void Decoder::search() {
    if (samples_.end() - searched_ < kSearchEvery) return;
    searched_ = samples_.end();
    const auto found = search_.find(++searches_ % 4 == 0);
    if (!found) return;
    if (standard_ == found->standard) {  // whether this is the same sync we are already tracking
        const double off = std::remainder(found->at - tracker_.at(), tracker_.period());
        if (std::fabs(off) < kVideoMhz) return;
    }
    start(*found);
}

void Decoder::start(const LineSearch::Found &found) {
    const bool same = standard_ == found.standard;
    tracker_.start(found);
    // Lines still in the buffer are shown immediately
    while (tracker_.at() < static_cast<double>(samples_.begin()) + kMargin) tracker_.next();
    poor_ = 0;
    standard_ = found.standard;
    field_.start(*standard_, 2 * tracker_.line());
    settled_ = tracker_.line() + kSettleLines;
    colour_.start(*standard_);
    if (!same) picture_.start(*standard_);
    for (auto &l : lines_) l.number = -1, l.torn = l.missing = true;
    noise_ = 0;
    in_field_ = false;
}

void Decoder::line() {
    const int64_t number = tracker_.line();
    const bool plain = !field_.near_sync(2 * number);
    GridLine &g = lines_[static_cast<size_t>(number) % kLines];
    const bool fade = faded();
    dark_ = fade ? dark_ + 1 : 0;
    std::optional<Timed> timed(std::in_place, probe_, kSyncPart);
    const bool have = fade && dark_ <= kFadedLines ? tracker_.coast(samples_, plain) : tracker_.measure(samples_, plain, fade);
    g.number = number;
    g.missing = !have;
    const bool hide = fade && faded_ < kFadedLines * kFadedRest;
    faded_ = std::max(0, faded_ + (hide ? kFadedRest : fade ? 0 : -1));
    g.torn = !have || tracker_.torn() || hide;
    if (have) {
        grid(g);
        field_.push(tracker_.broad()[0]);
        field_.push(tracker_.broad()[1]);
        poor_ = tracker_.snr() < kSureSync ? poor_ + 1 : 0;
    } else {
        field_.skip();
        field_.skip();
        poor_++;
    }
    timed.emplace(probe_, kColourPart);
    // In the first lines after vertical sync there is no burst yet
    const int64_t row = field_.row(2 * number);
    colour_.add(g, have && !fade && number >= settled_ && field_.locked() && row >= -8 && row < standard_->height);
    timed.reset();
    if (poor_ == 0) {
        const float white = tracker_.blank() + tracker_.depth() * 100 / standard_->sync_ire;
        hints_.centre_mhz = std::clamp((tracker_.tip() + white) / 2, -3.f, 3.f);
        hints_.line = static_cast<float>(tracker_.period());
        hints_.subcarrier_mhz = static_cast<float>(standard_->subcarrier_mhz);
    } else if (poor_ > kPoorLines) {
        hints_.line = 0;
    }
    tracker_.next();
    if (field_.locked()) show(number - (options_.comb ? colour_.lines_apart() : 0));
    if (poor_ > kGiveUpLines) {
        standard_ = nullptr;
        hints_.centre_mhz = 0;
    }
}

// No carrier for a quarter of a line or more, or it is broken anywhere in the line
bool Decoder::faded() {
    const auto from = static_cast<int64_t>(tracker_.at()), to = from + static_cast<int64_t>(tracker_.period());
    int64_t sum = 0;
    bool broken = false;
    for (const auto &[at, sure] : holes_) {
        const int64_t inside = std::max<int64_t>(0, std::min<int64_t>(to, at + FrontEnd::kPiece) - std::max(from, at));
        sum += inside, broken |= sure && inside > 0;
    }
    return broken || 4 * sum > to - from;
}

void Decoder::grid(GridLine &line) {
    static_assert(kPad * kPal.line_us * kVideoMhz / kPal.samples + kTaps / 2 < LineTracker::kReach);
    const double step = tracker_.period() / standard_->samples;
    const double first = tracker_.at() - kPad * step - (kTaps / 2 - 1);
    const auto whole = static_cast<int64_t>(std::floor(first));
    const float *const x = samples_.at(whole);
    const double start = first - static_cast<double>(whole) + 0.5 / kPhases;
    const float blank = tracker_.blank(), scale = standard_->sync_ire / std::max(tracker_.depth(), 0.1f);
    const auto count = static_cast<size_t>(standard_->samples + 2 * kPad);
    // Positions in the signal are whole numbers of 2⁻³² samples: the lower half selects the filter
    constexpr double kWhole = 4294967296;
    const auto from = static_cast<uint64_t>(start * kWhole), by = static_cast<uint64_t>(step * kWhole);
    for (size_t k = 0; k < count; k += kLanes) {
        const size_t group = std::min(k, count - kLanes);  // the last points may be computed twice
        uint64_t at = from + by * group;
        V points[kLanes];
        for (V &point : points) {
            const float *const in = x + (at >> 32), *const h = kernel_[(at & 0xFFFFFFFF) * kPhases >> 32].h.data();
            point = load(h) * load(in);
            for (size_t t = kLanes; t < kTaps; t += kLanes) point += load(h + t) * load(in + t);
            at += by;
        }
        store(&line.x[group], (totals(points) - blank) * scale);
    }
    // Noise is visible on the top of the sync pulse: there is no picture there
    const float *const tip = line.x.data() + kPad + 10;
    float mean = 0, square = 0;
    for (int k = 0; k < 42; k++) mean += tip[k];
    mean /= 42;
    for (int k = 0; k < 42; k++) square += (tip[k] - mean) * (tip[k] - mean);
    if (!line.torn) noise_ += 0.02f * (std::min(std::sqrt(square / 42), 60.f) - noise_);
}

void Decoder::show(int64_t number) {
    if (number < 0) return;
    const GridLine &line = lines_[static_cast<size_t>(number) % kLines];
    if (line.number != number) return;
    const int64_t row = field_.row(2 * number);
    if (row < 0) return;
    if (row >= standard_->height) {
        if (in_field_) fields_++, picture_.field_end();
        in_field_ = false;
        return;
    }
    in_field_ = true;
    lines_due_++, broken_ += line.torn || poor_ > kBlindLines;
    if (poor_ > kBlindLines) return;
    if (line.torn && (options_.hold_torn || line.missing)) return;  // the screen keeps the line of the previous frame
    const auto neighbour = [&](int64_t n) {
        const GridLine &l = lines_[static_cast<size_t>(n + kLines) % kLines];
        const int64_t r = field_.row(2 * n);
        return l.number == n && !l.torn && r >= 0 && r < standard_->height ? &l : nullptr;
    };
    const int apart = colour_.lines_apart();
    {
        const Timed timed(probe_, kColourPart);
        colour_.split(line, neighbour(number - apart), options_.comb ? neighbour(number + apart) : nullptr, options_.comb, yuv_);
    }
    picture_.row(static_cast<int>(row), yuv_, noise_, colour_.noise(), field_.interlaced());
}

}  // namespace vrx::analog
