// SPDX-License-Identifier: GPL-2.0-only
#include "scan/finder.h"

#include <algorithm>
#include <cmath>

#include "analog/front_end.h"
#include "analog/sync.h"
#include "source/bank.h"

namespace vrx::scan {
namespace {

constexpr double kZone = kStepMhz / 2 + 0.5;  // a signal on the boundary may get into both steps, but not into neither
constexpr double kChannelMhz = 18;            // the band in which the decoder measures SNR
constexpr float kQuiet = 1.15f;               // above this it is no longer noise: error of the median and of the filter shape
constexpr double kApart = 6;                  // two humps closer than this count as one transmitter

double cell_of(double mhz) { return mhz / kGridMhz + static_cast<double>(kCells) / 2; }
int whole_cell(double mhz) { return static_cast<int>(std::lround(cell_of(mhz))); }

float mean(const Cells &x, double from_mhz, double to_mhz) {
    const int a = std::clamp(whole_cell(from_mhz), 0, static_cast<int>(kCells)), b = std::clamp(whole_cell(to_mhz), a, static_cast<int>(kCells));
    float sum = 0;
    for (int c = a; c < b; c++) sum += x[static_cast<size_t>(c)];
    return b > a ? sum / static_cast<float>(b - a) : 0;
}

}  // namespace

float lost_sensitivity_db(float gain_db) {
    static constexpr float gain[] = {5, 10, 15, 20, 25, 30}, lost[] = {12, 8.1f, 6.4f, 5.3f, 3.6f, 0};
    if (gain_db < 0 || gain_db >= gain[5]) return 0;  // < 0: unknown
    for (size_t k = 1; k < std::size(gain); k++)
        if (gain_db <= gain[k]) return lost[k - 1] + (lost[k] - lost[k - 1]) * std::max(0.f, gain_db - gain[k - 1]) / (gain[k] - gain[k - 1]);
    return 0;
}

namespace {

float decibels(double ratio) { return static_cast<float>(10 * std::log10(std::max(ratio, 1e-3))); }

// Whether the signal at this frequency has PAL or NTSC lines. A mirror copy of a strong signal has no lines: in it the
// sync pulse points the other way.
bool has_lines(const StepBanks &banks, double offset_mhz, bool weak) {
    analog::FrontEnd front(40e6, offset_mhz * 1e6);
    const analog::Hints hints;
    analog::LineSearch search;
    std::vector<float> video;
    const analog::FrontEnd::Mode mode{banks.paths > 1 ? VRX_ANTENNA_COMBINED : VRX_ANTENNA_A, weak};
    for (size_t b = 0; b < banks.lost.size(); b++) {
        if (b > 0 && banks.lost[b]) front.cut(), search.jump(static_cast<int64_t>(banks.lost[b]) * static_cast<int64_t>(kBankSamples) / 2);
        front.process(banks.words.data() + b * kBankSamples, kBankSamples, mode, hints, video);
        search.push(video.data(), video.size());
    }
    return search.find().has_value();
}

// Harmonics of the adapter's own 40 MHz crystal: narrow lines that are not on the air. On the graph adjacent cells cover them.
void drop_crystal(Cells &x, double centre_mhz) {
    constexpr double kCrystal = 40;
    const double line = std::round(centre_mhz / kCrystal) * kCrystal - centre_mhz;
    const int at = whole_cell(line);
    constexpr int kWide = 2;  // ±0,5 MHz
    if (at < 2 * kWide || at + 2 * kWide >= static_cast<int>(kCells)) return;
    const float around = (x[static_cast<size_t>(at - kWide - 1)] + x[static_cast<size_t>(at + kWide + 1)]) / 2;
    for (int c = at - kWide; c <= at + kWide; c++) x[static_cast<size_t>(c)] = std::min(x[static_cast<size_t>(c)], around);
}

}  // namespace

StepResult Finder::analyse(const StepBanks &banks) {
    StepResult out;
    out.mhz = banks.mhz, out.wifi = banks.wifi;
    if (banks.gain_db >= 0) {
        // Noise at the receiver output follows the gain. Without the correction the first step after a quiet one would look fully occupied
        const auto noise_db = [](float gain) { return gain + lost_sensitivity_db(gain); };
        if (gain_db_ >= 0)
            for (float &f : floor_) f *= std::pow(10.f, (noise_db(banks.gain_db) - noise_db(gain_db_)) / 10);
        gain_db_ = banks.gain_db;
    }
    gram_.measure(banks.words.data(), banks.words.size(), banks.paths, floor_);
    out.steady = gram_.steady, out.low = gram_.low, out.loudest_db = gram_.loudest_db;
    drop_crystal(out.steady, out.mhz), drop_crystal(out.low, out.mhz);
    if (!out.wifi) find_video(banks, out);
    find_wifi(out);
    return out;
}

void Finder::find_video(const StepBanks &banks, StepResult &out) const {
    Cells over{};
    for (size_t c = 0; c < kCells; c++) over[c] = std::max(0.f, gram_.steady[c] - 1) * (gram_.steady[c] > kQuiet);
    const auto snr = [&](double mhz) { return static_cast<double>(mean(over, mhz - kChannelMhz / 2, mhz + kChannelMhz / 2)) * banks.paths; };

    // How much power is within ±4 MHz around each frequency: one transmitter gives one hump, whatever the picture
    constexpr int kWide = 16, kNear = 8;
    std::array<float, kCells> around{};
    for (int c = 0; c < static_cast<int>(kCells); c++)
        for (int d = -kWide; d <= kWide; d++)
            if (c + d >= 0 && c + d < static_cast<int>(kCells)) around[static_cast<size_t>(c)] += over[static_cast<size_t>(c + d)];
    std::vector<int> tops;
    for (int c = 0; c < static_cast<int>(kCells); c++) {
        bool top = around[static_cast<size_t>(c)] > 0;
        for (int d = -kNear; d <= kNear && top; d++)
            if (c + d >= 0 && c + d < static_cast<int>(kCells)) top = around[static_cast<size_t>(c)] >= around[static_cast<size_t>(c + d)];
        if (top) tops.push_back(c);
    }
    std::sort(tops.begin(), tops.end(), [&](int a, int b) { return around[static_cast<size_t>(a)] > around[static_cast<size_t>(b)]; });

    std::vector<double> known;  // together with those that belong to the adjacent step
    for (const int top : tops) {
        double mhz = cell_mhz(top);
        for (int round = 0; round < 8; round++) {  // middle of the power: in FM this is the mean frequency, that is the channel frequency
            double sum = 0, moment = 0;
            for (int c = std::max(0, whole_cell(mhz - 5)); c <= std::min(static_cast<int>(kCells) - 1, whole_cell(mhz + 5)); c++)
                sum += over[static_cast<size_t>(c)], moment += static_cast<double>(over[static_cast<size_t>(c)]) * cell_mhz(c);
            if (sum <= 0) break;
            const double better = moment / sum;
            if (std::fabs(better - mhz) < 0.05) break;
            mhz = better;
        }
        if (std::any_of(known.begin(), known.end(), [&](double k) { return std::fabs(k - mhz) < kApart; })) continue;
        const double level = snr(mhz);
        if (level < 1 || known.size() >= 4) break;  // only weaker ones follow
        known.push_back(mhz);
        if (std::fabs(mhz) > kZone || !has_lines(banks, mhz, level < 16)) continue;
        double half = 2;
        while (half < 12 && std::max(mean(gram_.steady, mhz - half - 1, mhz - half), mean(gram_.steady, mhz + half, mhz + half + 1)) > 4) half += 0.5;
        out.videos.push_back({VRX_CHANNEL_VIDEO, banks.mhz + mhz, static_cast<float>(half), decibels(level) + lost_sensitivity_db(banks.gain_db)});
    }
}

void Finder::find_wifi(StepResult &out) const {
    constexpr int kParts = 40, kHalf = kParts / 2;  // 1 MHz each
    constexpr float kBurst = 3, kOverPause = 2.5f;  // relative to noise and to the level in the pauses
    constexpr float kEdge = 4;                      // this many times between the sides of an edge, 6 dB
    constexpr int kLeast = 2;                       // two slices of 51 µs are enough
    using Parts = std::array<float, kParts>;
    const auto parts = [](const Cells &x) {
        Parts p{};
        for (size_t c = 0; c < kCells; c++) p[c * kParts / kCells] += x[c] * kParts / kCells;
        return p;
    };
    const Parts pause = parts(gram_.low);
    std::vector<Parts> slices;
    for (const Cells &s : gram_.slices) slices.push_back(parts(s));

    // An even burst in the band [a, b): mean power or 0
    const auto flat = [&](const Parts &s, int a, int b) {
        float sum = 0, least = 1e30f, quiet = 0;
        for (int p = a; p < b; p++) sum += s[static_cast<size_t>(p)], least = std::min(least, s[static_cast<size_t>(p)]), quiet += pause[static_cast<size_t>(p)];
        const auto n = static_cast<float>(b - a);
        return sum > n * kBurst && sum > kOverPause * quiet && least > sum / n / 4 ? sum / n : 0;
    };
    const auto level = [](const Parts &s, int a, int b) {
        float sum = 0;
        for (int p = a; p < b; p++) sum += s[static_cast<size_t>(p)];
        return sum / static_cast<float>(b - a);
    };
    // Median: a narrow steady line nearby will not throw it off
    const auto middle = [](const Parts &s, int a, int b) {
        Parts x;
        std::copy(s.begin() + a, s.begin() + b, x.begin());
        std::nth_element(x.begin(), x.begin() + (b - a) / 2, x.begin() + (b - a));
        return x[static_cast<size_t>((b - a) / 2)];
    };
    // The strongest separate frame in the channel with middle at: even across all 16 MHz, with quiet nearby. We count the
    // excess over the pauses averaged over the whole frame: the beacon of a distant access point is only a few dB above noise
    struct Slices {
        size_t from = 0, end = 0;
        float over = 0;
    };
    const auto frame = [&](int at) {
        constexpr size_t kShort = 4;    // a beacon at 6–12 Mb/s is longer than 0.2 ms
        constexpr float kFaint = 0.5f;  // -3 dB relative to noise
        const size_t n = slices.size();
        using Track = std::vector<float>;
        const auto track = [&](int a, int b, const auto &measure) {
            Track x(n);
            for (size_t s = 0; s < n; s++) x[s] = measure(slices[s], a, b);
            Track sorted = x;
            const auto tenth = sorted.begin() + static_cast<std::ptrdiff_t>(n / 10);
            std::nth_element(sorted.begin(), tenth, sorted.end());
            for (float &v : x) v -= *tenth;
            return x;
        };
        const auto average = [](const Track &x, size_t from, size_t end) {
            float sum = 0;
            for (size_t s = from; s < end; s++) sum += x[s];
            return sum / static_cast<float>(end - from);
        };
        Slices best;
        if (n < kShort) return best;
        const Track inside = track(at - 8, at + 8, level);
        std::vector<Track> beside, eighths;
        for (const int side : {at - 18, at + 11})
            if (const int a = std::max(side, 1), b = std::min(side + 7, kParts - 1); b - a >= 3) beside.push_back(track(a, b, middle));
        for (int part = at - 8; part < at + 8; part += 2) eighths.push_back(track(part, part + 2, level));
        const auto stands_out = [&](size_t from, size_t end, float times) {
            const float over = average(inside, from, end);
            return over > kFaint && std::all_of(beside.begin(), beside.end(), [&](const Track &x) { return times * average(x, from, end) < over; });
        };
        for (size_t s = 0, end; s < n; s = end + 1) {
            for (end = s; end < n && stands_out(end, end + 1, 2);) end++;
            if (end - s < kShort || !stands_out(s, end, kEdge)) continue;
            const float over = average(inside, s, end);
            const bool whole = std::all_of(eighths.begin(), eighths.end(), [&](const Track &x) {
                const float v = average(x, s, end);
                return v > over / 5 && v < over * 3;
            });
            if (whole && over > best.over) best = {s, end, over};
        }
        return best;
    };
    const int centre = static_cast<int>(std::lround(out.mhz)), zone = static_cast<int>(kStepMhz / 2);
    for (size_t g = 0; g < kWifi.size(); g++) {
        for (int k = 0; k < kWifi[g].channels; k++) {
            const int at = kWifi[g].edge_mhz(k) + 10 - centre + kHalf;  // middle of the channel
            if (std::abs(at - kHalf) > zone) continue;
            std::vector<std::pair<float, size_t>> loud;
            for (size_t s = 0; s < slices.size(); s++)
                if (const float power = flat(slices[s], at - 8, at + 8); power > 0) loud.push_back({power, s});
            const Slices found = frame(at);
            const bool burst = loud.size() >= kLeast;
            if (burst) {
                // Weaker bursts may belong to another transmitter: take the louder quarter
                std::sort(loud.rbegin(), loud.rend());
                loud.resize(std::max<size_t>(kLeast, loud.size() / 4));
            } else {
                loud.clear();
                for (size_t s = found.from; s < found.end; s++) loud.push_back({1 + found.over, s});
                if (loud.empty()) continue;
            }
            Cells sum{};
            float power = 0;
            for (const auto &[p, s] : loud) {
                power += p / static_cast<float>(loud.size());
                for (size_t c = 0; c < kCells; c++) sum[c] += gram_.slices[s][c] / static_cast<float>(loud.size());
            }
            const auto quarter = [&](int from) {
                float all = 0;
                for (int c = from * static_cast<int>(kCells) / kParts; c < (from + 4) * static_cast<int>(kCells) / kParts; c++) all += sum[static_cast<size_t>(c)];
                return all;
            };
            const float lean_db = 10 * std::log10(quarter(at + 4) / quarter(at - 8));
            if (burst) out.bursts.push_back({static_cast<int>(g), k, power, lean_db});
            if (found.over > 0) out.frames.push_back({static_cast<int>(g), k, 1 + found.over, lean_db});
            for (int p = std::max(0, at - 10); p < std::min(kParts, at + 10); p++)
                for (size_t c = static_cast<size_t>(p) * kCells / kParts; c < static_cast<size_t>(p + 1) * kCells / kParts; c++) out.burst[c] = std::max(out.burst[c], sum[c]);
        }
        for (int k = 0; k <= kWifi[g].channels; k++) {
            const int at = kWifi[g].edge_mhz(k) - centre + kHalf;
            if (std::abs(at - kHalf) > zone) continue;
            int up = 0, down = 0;
            float up_power = 0, down_power = 0;
            for (const Parts &s : slices) {
                const float below = level(s, at - 9, at - 2), above = level(s, at + 2, at + 9);
                if (above > kEdge * below && flat(s, at + 2, at + 9) > 0) up++, up_power = std::max(up_power, above);
                if (below > kEdge * above && flat(s, at - 9, at - 2) > 0) down++, down_power = std::max(down_power, below);
            }
            if (up >= kLeast) out.edges.push_back({static_cast<int>(g), k, true, up_power});
            if (down >= kLeast) out.edges.push_back({static_cast<int>(g), k, false, down_power});
        }
    }
}

}  // namespace vrx::scan
