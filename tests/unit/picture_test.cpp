// SPDX-License-Identifier: GPL-2.0-only
// Picture quality. Every scene is generated, so the true picture is known, and each number is an error from it: 0 is ideal.
// - Only an upper limit: a better picture never fails. A limit is a quality floor between the working code and the same
//   code with a filter broken on purpose (tests/mutants.py), it does not record what the picture looks like today.
// - Errors are never compared with another output of the decoder: that one may improve too.
// - One thread, no clock, our own noise: every run on every system gives the same numbers.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>
#include <numbers>
#include <vector>

#include "analog/colour.h"
#include "analog/decoder.h"
#include "analog/front_end.h"
#include "analog/picture.h"
#include "analog/sparkles.h"
#include "check.h"
#include "source/bank.h"
#include "source/sim_signal.h"

using namespace vrx;
using namespace vrx::analog;

namespace {

constexpr double kTurns = 2 * std::numbers::pi;
constexpr double kLevels = 2.55;  // brightness levels of 255 per IRE

void within(const char *what, double error, double limit) {
    std::printf("  %-52s %7.3f, limit %.3f\n", what, error, limit);
    CHECK(error <= limit);  // false for NaN too
}

// Normal noise out of integers and additions: std::normal_distribution gives other numbers in another C++ library
class Noise {
public:
    explicit Noise(uint64_t seed) : state_(seed) {}
    float operator()() {
        double sum = 0;
        for (int k = 0; k < 6; k++) {
            const uint64_t v = next();
            sum += static_cast<double>(v >> 32) + static_cast<double>(v & 0xFFFFFFFF);
        }
        return static_cast<float>(sum / 4294967296.0 - 6);
    }

    uint64_t next() {  // SplitMix64
        uint64_t z = state_ += 0x9E3779B97F4A7C15u;
        z = (z ^ z >> 30) * 0xBF58476D1CE4E5B9u;
        z = (z ^ z >> 27) * 0x94D049BB133111EBu;
        return z ^ z >> 31;
    }

private:
    uint64_t state_;
};

struct Error {  // root mean square
    double sum = 0, count = 0;
    void add(double off) { sum += off * off, count++; }
    double rms() const { return count > 0 ? std::sqrt(sum / count) : NAN; }
};

struct Ire {
    float y, u = 0, v = 0;
};
using Scene = std::function<Ire(int row, double x)>;  // x: frame pixels

// OSD letters: strokes 3 pixels wide
bool letter(int row, double x) {
    const int y = row / 2 % 14;
    x = std::fmod(x, 24);
    return (x < 3 && y < 12) || (y < 2 && x < 14) || (x >= 11 && x < 14 && y < 7);
}

struct Frame {
    std::vector<uint8_t> pixels = std::vector<uint8_t>(size_t{kWidth} * 576 * 4);
    void show(const uint8_t *rows, int y0, int y1) { std::copy_n(rows, size_t(y1 - y0) * kWidth * 4, &pixels[size_t(y0) * kWidth * 4]); }
    int at(int row, int x, int channel = 1) const { return pixels[size_t(row * kWidth + x) * 4 + size_t(channel)]; }
    // Error of green, the main part of brightness, against the scene in the given rows, levels
    double error(const Scene &truth, int from, int to, int step = 1, int left = 24, int right = 696) const {
        Error e;
        for (int row = from; row < to; row += step)
            for (int x = left; x < right; x++) {
                const Ire p = truth(row, x);
                e.add(at(row, x) - kLevels * static_cast<double>(p.y - 0.39473f * p.u - 0.58081f * p.v));  // BT.470
            }
        return e.rms();
    }
};

// Fields of a scene straight into the picture stage, in IRE
struct Screen {
    Frame frame;
    Picture picture{[this](const uint8_t *rows, int y0, int y1) { frame.show(rows, y0, y1); }};
    Noise noise;
    int fields = 0;
    explicit Screen(const vrx_picture &p, uint64_t seed) : noise(seed) { picture.start(kPal), picture.set(p); }
    // luma, colour: noise added to the scene, IRE. The picture stage is told the truth about it, as the decoder measures it
    void field(const Scene &scene, float luma, float colour = 0) {
        const auto line = std::make_unique<Yuv>();
        for (int row = fields % 2; row < 576; row += 2) {
            for (size_t k = 0; k < kWidth; k++) {
                const Ire p = scene(row, static_cast<double>(k));
                line->y[k] = p.y + luma * noise(), line->u[k] = p.u + colour * noise(), line->v[k] = p.v + colour * noise();
            }
            picture.row(row, *line, luma, colour, true);
        }
        picture.field_end();
        fields++;
    }
};

}  // namespace

TEST("noise filter: less noise, letters and faint detail stay") {
    constexpr float kNoise = 4;  // IRE
    const vrx_picture on{.comb = 1, .noise_filter = 1};
    const auto left = [&](const Scene &scene, uint64_t seed) {  // a fraction of the noise that was added
        Screen s(on, seed);
        s.field(scene, kNoise);
        return s.frame.error(scene, 20, 560, 2) / (kNoise * kLevels);
    };
    within("noise left on a flat field", left([](int, double) { return Ire{50}; }, 1), 0.62);
    within("noise and blur on letters", left([](int row, double x) { return Ire{letter(row, x) ? 90.f : 30.f}; }, 2), 0.64);

    const auto stripes = [](double x) { return std::fmod(x, 180) < 90 ? 25.f : -5.f; };
    Screen colour(on, 3);
    colour.field([&](int, double x) { return Ire{50, 0, stripes(x)}; }, 1, kNoise);
    Error red;
    for (int row = 20; row < 560; row += 2)
        for (int x = 24; x < 696; x++) red.add(colour.frame.at(row, x, 0) - kLevels * (50 + static_cast<double>(stripes(x)) / 0.877));
    within("noise and blur of color", red.rms() / (kNoise * kLevels / 0.877), 0.63);

    const Scene faint = [](int row, double x) { return Ire{50 + 6 * static_cast<float>(std::sin(kTurns * (x + row * 0.75) / 14))}; };
    Screen clean(on, 4);
    clean.field(faint, 0.3f);
    within("faint detail of a clean picture, levels", clean.frame.error(faint, 20, 560, 2), 2);
}

TEST("smooth lines: full sharpness where still, no combing where moving") {
    const vrx_picture on{.smooth_lines = 1};
    // Eight fields of a moving scene. The error of the in-between lines of the last one, levels
    const auto between = [&](const std::function<Ire(int field, int row, double x)> &scene, uint64_t seed) {
        Screen s(on, seed);
        for (int f = 0; f < 8; f++) s.field([&](int row, double x) { return scene(f, row, x); }, 1);
        return s.frame.error([&](int row, double x) { return scene(7, row, x); }, 20, 550, 2);
    };
    const auto bar = [](int field, double x) { return x >= 100 + 20 * field && x < 200 + 20 * field; };
    within("still: detail one line high", between([](int, int row, double) { return Ire{row % 4 < 2 ? 70.f : 30.f}; }, 1), 10);
    within("moving bar", between([&](int f, int, double x) { return Ire{bar(f, x) ? 70.f : 30.f}; }, 2), 8);
    within("moving bar, faint", between([&](int f, int, double x) { return Ire{bar(f, x) ? 65.f : 50.f}; }, 3), 5);
    within("moving slanted edge", between([](int f, int row, double x) { return Ire{std::fmod(x + 2 * row + 17 * f, 180) < 90 ? 80.f : 20.f}; }, 4), 6);
    // A known defect, so there is no limit: it would call the defect normal. The line of the previous field stays on screen
    std::printf("  thin fast line, known to leave a trace, no limit     %7.3f\n",
                between([](int f, int row, double x) { return Ire{std::fmod(x + 2 * row + 17 * f, 90) < 5 ? 80.f : 20.f}; }, 5));
}

TEST("auto levels: a dim camera gets brighter, a normal and a dark scene stay") {
    const auto after = [](float white, uint64_t seed) {  // black, a ramp, white; 2 s
        Screen s({.auto_levels = 1}, seed);
        const Scene scene = [white](int, double x) { return Ire{white * static_cast<float>(std::clamp((x - 120) / 480, 0., 1.))}; };
        for (int f = 0; f < 100; f++) s.field(scene, 0.5f);
        return s.frame;
    };
    const auto white = [](const Frame &f) {
        double sum = 0;
        for (int row = 20; row < 560; row++)
            for (int x = 620; x < 690; x++) sum += f.at(row, x);
        return sum / (540 * 70);
    };
    within("normal camera: error of the scale, levels", after(100, 1).error([](int, double x) { return Ire{100 * static_cast<float>(std::clamp((x - 120) / 480, 0., 1.))}; }, 20, 560), 10);
    within("dim camera: white is short of 255 by", 255 - white(after(80, 2)), 20);
    within("dark scene: the brightest place", white(after(40, 3)), 170);
}

namespace {

// Lines on the grid straight into the color stage. hue_error: of the picture against the burst, turns
void lines(const Standard &s, uint64_t seed, double hue_error, const std::function<Ire(int x)> &scene, const std::function<void(const Yuv &)> &take) {
    const auto colour = std::make_unique<Colour>();
    const auto last = std::make_unique<std::array<GridLine, 8>>();
    const auto out = std::make_unique<Yuv>();
    Noise noise(seed);
    colour->start(s);
    const int apart = colour->lines_apart();
    const double cycle = s.subcarrier_mhz / kGridMhz;
    double phase = 0.3;
    for (int n = 0; n < 700; n++, phase = std::fmod(phase + cycle * s.samples, 1.0)) {
        const auto line = [&](int number) { return &(*last)[size_t(number) % 8]; };
        GridLine &g = *line(n);
        g.number = n, g.missing = g.torn = false;
        const bool plain = n % 2 == 0;
        const double burst = !s.pal ? 0.5 : plain ? 0.375 : 0.625;
        for (size_t k = 0; k < g.x.size(); k++) {
            const double at = static_cast<double>(k) - kPad, us = at / kGridMhz, turns = phase + cycle * at;
            g.x[k] = noise();
            if (us > s.burst_us && us < s.burst_us + 2.4) g.x[k] += s.burst_ire * static_cast<float>(std::sin(kTurns * (turns + burst)));
            if (const int x = static_cast<int>(k) - kPad - s.active; x >= 0 && x < kWidth) {
                const Ire p = scene(x);
                const auto sine = static_cast<float>(std::sin(kTurns * (turns + hue_error))), cosine = static_cast<float>(std::cos(kTurns * (turns + hue_error)));
                g.x[k] += p.y + p.u * sine + (s.pal && !plain ? -p.v : p.v) * cosine;
            }
        }
        colour->add(g, true);
        if (n < 2 * apart) continue;
        colour->split(*line(n - apart), line(n - 2 * apart), line(n), true, *out);
        if (n > 400) take(*out);
    }
}

}  // namespace

TEST("color: no false color on fine detail, true hue, sharp edges") {
    for (const Standard *s : {&kPal, &kNtsc}) {
        Error e;
        const double near = (s->subcarrier_mhz - 0.3) / kGridMhz;  // vertical stripes almost as fine as the subcarrier
        lines(*s, 1, 0, [&](int x) { return Ire{50 + 15 * static_cast<float>(std::cos(kTurns * near * x))}; }, [&](const Yuv &o) {
            for (size_t k = 60; k < 660; k++) e.add(std::hypot(o.u[k], o.v[k]));
        });
        within(s->pal ? "PAL: false color, IRE" : "NTSC: false color, IRE", e.rms(), s->pal ? 0.45 : 0.6);
    }
    Error hue;
    lines(kPal, 2, 15. / 360, [](int) { return Ire{50, 20, 15}; }, [&](const Yuv &o) {
        double u = 0, v = 0;
        for (size_t k = 60; k < 660; k++) u += static_cast<double>(o.u[k]), v += static_cast<double>(o.v[k]);
        hue.add((std::atan2(v, u) - std::atan2(15, 20)) / kTurns * 360);
    });
    within("PAL: hue when the phase is 15° off, degrees", hue.rms(), 3);

    std::array<double, kWidth> mean{};
    lines(kPal, 3, 0, [](int x) { return Ire{50, x < 360 ? -20.f : 20.f}; }, [&](const Yuv &o) {
        for (size_t k = 0; k < kWidth; k++) mean[k] += static_cast<double>(o.u[k]);
    });
    const auto reaches = [&](double share) {  // where the edge passes this share of its height
        const double level = mean[200] + share * (mean[520] - mean[200]);
        size_t k = 320;
        while (k < 400 && mean[k + 1] < level) k++;
        return static_cast<double>(k) + (level - mean[k]) / (mean[k + 1] - mean[k]);
    };
    within("edge between two colors, pixels", reaches(0.9) - reaches(0.1), 6.9);
}

namespace {

// Video and its IQ at 20 MS/s with noise. holes: in every 101 samples the carrier vanishes for 2 to 7 of them
struct Air {
    std::vector<float> truth, i, q, video;  // MHz; IQ with one sample before the first; demodulated
    static bool hole(size_t k) { return k % 101 >= 40 && k % 101 < 42 + k / 101 % 6; }
    Air(size_t count, uint64_t seed, float noise_level, bool holes, const std::function<double(double)> &mhz) {
        Noise noise(seed);
        double turns = 0;
        for (size_t k = 0; k <= count; k++) {
            if (k > 0) truth.push_back(static_cast<float>(mhz(static_cast<double>(k)))), turns = std::fmod(turns + static_cast<double>(truth.back()) / kVideoMhz, 1.0);
            const float level = holes && hole(k) ? 0.05f : 1.f;
            i.push_back(level * static_cast<float>(std::cos(kTurns * turns)) + noise_level * noise());
            q.push_back(level * static_cast<float>(std::sin(kTurns * turns)) + noise_level * noise());
        }
        for (size_t k = 1; k <= count; k++)
            video.push_back(std::atan2(q[k] * i[k - 1] - i[k] * q[k - 1], i[k] * i[k - 1] + q[k] * q[k - 1]) * static_cast<float>(kVideoMhz / kTurns));
    }
    std::vector<float> repaired() const {
        Sparkles s;
        s.tune(static_cast<float>(kPal.subcarrier_mhz));
        std::vector<float> out = video;
        s.repair(i.data() + 1, q.data() + 1, out.size(), 1, out.data());
        return out;
    }
};

}  // namespace

TEST("specks: found, restored close to the truth, letters are not taken for them") {
    const double subcarrier = kPal.subcarrier_mhz / kVideoMhz;
    const Air holes(60000, 1, 0.03f, true, [&](double k) { return 0.3 + std::sin(kTurns * k / 90) + 0.2 * std::sin(kTurns * subcarrier * k); });
    const auto filled = holes.repaired();
    double off = 0, count = 0;  // not squared: one unlucky speck out of 600 would decide the result
    for (size_t k = 30; k + 30 < filled.size(); k++)
        if (Air::hole(k) || Air::hole(k + 1)) off += static_cast<double>(std::fabs(filled[k] - holes.truth[k])), count++;
    within("error in the restored places, MHz", off / count, 0.15);

    const Air weak(200000, 2, 0.42f, false, [&](double k) { return 0.3 + 1.5 * std::sin(kTurns * k / 70) + 1.5 * std::sin(kTurns * subcarrier * k); });
    const auto cleaned = weak.repaired();
    int before = 0, after = 0;
    for (size_t k = 0; k < cleaned.size(); k++) before += std::fabs(weak.video[k] - weak.truth[k]) > 4, after += std::fabs(cleaned[k] - weak.truth[k]) > 4;
    CHECK(before > 1000);
    within("fraction of specks left on a weak signal", static_cast<double>(after) / before, 0.5);

    // Letters jump by the whole range in one sample
    const Air letters(60000, 3, 0.05f, false, [](double k) { return std::fmod(k, 24) < 4 || std::fmod(k, 131) < 9 ? 4. : -1.; });
    const auto same = letters.repaired();
    Error own, touched;
    for (size_t k = 0; k < same.size(); k++) own.add(static_cast<double>(letters.video[k] - letters.truth[k])), touched.add(static_cast<double>(same[k] - letters.truth[k]));
    within("clean letters: error added, MHz", touched.rms() - own.rms(), 0.02);
}

namespace {

// A PAL camera with a transmitter and the receiver's noise, 40 MS/s. A half-line is a whole number of samples.
class Camera {
public:
    static constexpr size_t kHalf = 1280, kHalves = 625;  // samples per half-line, half-lines per field
    // Color goes round in 8 fields: a scene that repeats needs that many, a black-and-white one needs 2
    Camera(int fields, bool colour, const std::function<Ire(int field, int row, double x)> &scene) : mhz_(size_t(fields) * kHalves * kHalf) {
        for (size_t half = 0; half < size_t(fields) * kHalves; half++) {
            const auto d = static_cast<int>(half % kHalves);  // half-lines since the vertical sync
            const bool starts = half % 2 == 0;
            const double sync_us = d < 5 ? 27.3 : d < 10 || d >= 620 ? 2.35 : starts ? kSyncUs : 0;
            float *const out = &mhz_[half * kHalf];
            for (size_t k = 0; k < kHalf; k++) {  // edges of 0.2 µs, the middle of the first one is sample 4
                const double fall = std::clamp(static_cast<double>(k) / 8, 0., 1.), rise = std::clamp((static_cast<double>(k) - sync_us * 40) / 8, 0., 1.);
                out[k] += sync_us > 0 ? -kPal.sync_ire * static_cast<float>(fall - rise) : 0;
            }
            if (!starts || d < 15 || d >= 620) continue;
            const int row = d - kPal.first_row;
            const float v_sign = half / 2 % 2 == 0 ? 1 : -1;
            for (size_t k = 0; k < 2 * kHalf; k++) {
                const double us = (static_cast<double>(k) - 4) / 40, x = us * kGridMhz - kPal.active;
                const bool burst = colour && us >= kPal.burst_us && us < kPal.burst_us + 10 / kPal.subcarrier_mhz;
                const bool visible = row >= 0 && row < kPal.height && us >= 10.5 && us < 62.5;
                if (!burst && !visible) continue;
                const double turns = kPal.subcarrier_mhz / 40 * static_cast<double>(half * kHalf + k);
                if (burst) out[k] += kPal.burst_ire * static_cast<float>(std::sin(kTurns * (std::fmod(turns, 1.0) + 0.5 - 0.125 * static_cast<double>(v_sign))));
                if (!visible) continue;
                const Ire p = scene(static_cast<int>(half / kHalves), row, x);
                out[k] += p.y;
                if (p.u != 0 || p.v != 0)
                    out[k] += p.u * static_cast<float>(std::sin(kTurns * std::fmod(turns, 1.0))) + v_sign * p.v * static_cast<float>(std::cos(kTurns * std::fmod(turns, 1.0)));
            }
        }
        for (float &v : mhz_) v = v * 0.056f - 1.6f;  // 8 MHz from the sync tip to white
    }

    // What the receiver shows after this many fields. snr_db: in the 40 MHz band; faded: whether the carrier is gone
    Frame receive(const vrx_picture &p, int fields, double snr_db, const std::function<bool(int field, int half)> &faded = {}) const {
        Frame frame;
        Hints hints;
        const auto decoder = std::make_unique<Decoder>([&](const Decoder::Rows &r) { frame.show(r.data, r.y0, r.y1); }, hints);
        decoder->set_picture(p);
        FrontEnd front(40e6, 0);
        static const Tables tables;
        Noise pick(7);
        const float ratio = static_cast<float>(std::pow(10, -snr_db / 20)), level = 1000 / std::max(1.f, 1.5f * ratio), rms = level * ratio / std::numbers::sqrt2_v<float>;
        const auto rails = std::make_unique<Rails>();
        std::vector<uint64_t> words(kBankSamples);
        std::vector<float> video;
        uint32_t phase = 0;
        const size_t all = size_t(fields) * kHalves * kHalf;
        for (size_t at = 0; at + kBankSamples <= all; at += kBankSamples) {
            for (size_t done = 0; done < kBankSamples; done += kPart) {
                const float *const noise = &tables.noise[pick.next() % (tables.noise.size() - 2 * kPart)];
                const size_t half = (at + done) / kHalf;
                const float now = faded && faded(static_cast<int>(half / kHalves), static_cast<int>(half % kHalves)) ? 0.f : level;
                rails->clear();
                for (size_t k = 0; k < kPart; k++) {
                    phase += static_cast<uint32_t>(static_cast<int32_t>(mhz_[(at + done + k) % mhz_.size()] * static_cast<float>(4294967296. / 40)));
                    rails->ai[k] = now * tables.wave[(phase >> 20) + 1024] + rms * noise[k];
                    rails->aq[k] = now * tables.wave[phase >> 20] + rms * noise[k + kPart];
                }
                rails->pack(&words[done], kPart);
            }
            front.process(words.data(), words.size(), {VRX_ANTENNA_A, p.weak_signal != 0, p.sparkles != 0}, hints, video);
            decoder->decode(video.data(), video.size(), front.gone(), 0, false);
        }
        return frame;
    }

private:
    static constexpr size_t kPart = 512;
    struct Tables {
        std::vector<float> wave, noise;
        Tables() {
            for (int k = 0; k < 4096 + 1024; k++) wave.push_back(static_cast<float>(std::sin(kTurns * k / 4096)));
            Noise normal(8);
            for (int k = 0; k < 1 << 17; k++) noise.push_back(normal());
        }
    };
    std::vector<float> mhz_;
};

}  // namespace

TEST("from IQ to the frame: every setting removes its own defect") {
    // Top: two colors, bottom: vertical stripes almost as fine as the subcarrier
    const auto card = [](int, int row, double x) {
        if (row < 288) return x < 360 ? Ire{50, 15, 10} : Ire{40, -10, 15};
        return Ire{50 + 15 * static_cast<float>(std::cos(kTurns * 4.13 / kGridMhz * x))};
    };
    const Camera still(8, true, card);
    const auto false_colour = [](const Frame &f) {
        Error e;
        for (int row = 390; row < 560; row++)
            for (int x = 40; x < 680; x++) e.add(f.at(row, x, 0) - f.at(row, x, 2));
        return e.rms();
    };
    const auto flat = [&](const Frame &f) {
        const Scene truth = [&](int row, double x) { return card(0, row, x); };
        return std::hypot(f.error(truth, 20, 190, 1, 40, 330), f.error(truth, 20, 190, 1, 390, 680)) / std::numbers::sqrt2;
    };
    const auto specks = [&](const Frame &f) {  // points of the flat colors off by a third of the range, per 1000
        int count = 0;
        for (int row = 20; row < 190; row++)
            for (int x = 40; x < 680; x++) count += (x < 330 || x >= 390) && std::abs(f.at(row, x) - (x < 360 ? 98 : 90)) > 90;
        return count / (170 * 0.58);
    };
    const auto fade = [](int field, int half) { return field >= 5 && half >= 44 + 40 * (field - 4) && half < 60 + 40 * (field - 4); };
    within("comb: false color, levels", false_colour(still.receive({.comb = 1}, 8, 35)), 5);
    within("noise_filter: noise at 14 dB, levels", flat(still.receive({.comb = 1, .noise_filter = 1}, 8, 14)), 4.5);
    within("sparkles: specks at 0 dB, per 1000 points", specks(still.receive({.sparkles = 1}, 8, 0)), 17);
    within("weak_signal: noise at -2 dB, levels", flat(still.receive({.weak_signal = 1}, 8, -2)), 40);
    within("hold_torn: short fades, levels", flat(still.receive({.hold_torn = 1}, 8, 30, fade)), 15);

    const auto bar = [](int field, int, double x) { return Ire{x >= 100 + 20 * field && x < 300 + 20 * field ? 70.f : 30.f}; };
    const Camera moving(8, false, bar);
    within("smooth_lines: combing on motion, levels", moving.receive({.smooth_lines = 1}, 8, 35).error([&](int row, double x) { return bar(7, row, x); }, 20, 500), 8);

    const Camera dim(2, false, [](int, int, double x) { return Ire{x > 300 ? 75.f : 0.f}; });
    within("auto_levels: a dim camera is short of 255 by", 255 - dim.receive({.auto_levels = 1}, 30, 35).at(300, 500), 40);
}
