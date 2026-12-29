// SPDX-License-Identifier: GPL-2.0-only
// Picture quality: every number is an error from the known picture of a generated scene, see scene.h.
#include "analog/colour.h"
#include "analog/picture.h"
#include "analog/sparkles.h"
#include "scene.h"

using namespace scene;

namespace {

// OSD letters: strokes 3 pixels wide
bool letter(int row, double x) {
    const int y = row / 2 % 14;
    x = std::fmod(x, 24);
    return (x < 3 && y < 12) || (y < 2 && x < 14) || (x >= 11 && x < 14 && y < 7);
}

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
                line->y[k] = p.y + luma * noise();
                if (k % 2 == 0) line->u[k / 2] = p.u + colour * noise(), line->v[k / 2] = p.v + colour * noise();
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

    const auto stripes = [](double x) { return 10 + 15 * static_cast<float>(std::tanh(10 * std::sin(kTurns * x / 180))); };  // no sharper than the color band lets through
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

TEST("noise filter: the previous frame takes noise away, not motion") {
    constexpr float kNoise = 5;
    const vrx_picture on{.comb = 1, .noise_filter = 1};
    // Colors and a faint fence: error of the rows of the last of 12 fields. Seen in the mean of all the rows, almost without noise
    const auto fence = [](double x) { return Ire{std::fmod(x, 72) < 36 ? 56.f : 46.f}; };
    const auto last = [&](double speed, uint64_t seed) {
        Screen s(on, seed);
        for (int f = 0; f < 12; f++) s.field([&](int, double x) { return fence(x + speed * f); }, kNoise, kNoise);
        return s.frame;
    };
    const auto trace = [&](double speed, uint64_t seed) {
        const Frame f = last(speed, seed);
        Error e;
        for (int x = 24; x < 696; x++) {
            double mean = 0;
            for (int row = 21; row < 551; row += 2) mean += f.at(row, x) / 265.;
            e.add(mean - kLevels * static_cast<double>(fence(x + speed * 11).y));
        }
        return e.rms();
    };
    within("still: a fraction of the noise left", last(0, 1).error([&](int, double x) { return fence(x); }, 21, 551, 2) / (kNoise * kLevels), 0.58);
    within("moving fast: a trace, levels", trace(17, 2), 3);
    within("moving slowly: a trace, levels", trace(1.5, 3), 3);
    // Only the color changes
    Screen turn(on, 4);
    for (int f = 0; f < 12; f++) turn.field([&](int, double) { return Ire{50, 0, f < 10 ? -20.f : 20.f}; }, kNoise, kNoise);
    double red = 0;
    for (int row = 21; row < 551; row += 2)
        for (int x = 24; x < 696; x++) red += turn.frame.at(row, x, 0) / (265. * 672);
    within("another color: the old one is still seen, levels", std::fabs(red - kLevels * (50 + 20 / 0.877)), 2);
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
    within("thin fast line leaves no trace", between([](int f, int row, double x) { return Ire{std::fmod(x + 2 * row + 17 * f, 90) < 5 ? 80.f : 20.f}; }, 5), 8);

    // With noise. Combing is counted on the mean of all the rows, where little noise is left
    constexpr float kNoise = 6;
    Screen fast(on, 6);
    const auto fence = [](int field, double x) { return Ire{std::fmod(x + 20 * field, 72) < 36 ? 60.f : 42.f}; };
    for (int f = 0; f < 8; f++) fast.field([&](int, double x) { return fence(f, x); }, kNoise);
    Error combing;
    for (int x = 24; x < 696; x++) {
        double mean = 0;
        for (int row = 20; row < 550; row += 2) mean += fast.frame.at(row, x) / 265.;
        combing.add(mean - kLevels * static_cast<double>(fence(7, x).y));
    }
    within("noisy: combing of a faint moving fence", combing.rms(), 6);
    Screen noisy(on, 7);
    const Scene rows = [](int row, double) { return Ire{row % 4 < 2 ? 70.f : 30.f}; };
    for (int f = 0; f < 8; f++) noisy.field(rows, kNoise);
    within("noisy, still: detail one line high", noisy.frame.error(rows, 20, 550, 2), 17.5);
}

TEST("smooth lines: no dots along slanted edges") {
    // Narrow dark gaps between white, from almost upright to flat ones
    const auto gaps = [](int row, double x) {
        static constexpr double kSlopes[] = {0.4, 0.8, 1.5, 2.5};  // pixels per line
        const double slope = kSlopes[static_cast<size_t>(std::clamp(x / 180, 0., 3.))];
        const double aside = std::fabs(std::fmod(x + slope * row + 9000, 40) - 20) / std::hypot(1, slope);
        return Ire{10 + 70 * static_cast<float>(std::clamp(aside - 1, 0., 1.))};
    };
    // Eight fields. A line of a real signal starts a little earlier or later every time
    const auto show = [](const Scene &scene, double speed, uint64_t seed) {
        Screen s({.smooth_lines = 1}, seed);
        Noise tremble(seed + 100);
        for (int f = 0; f < 8; f++) {
            std::array<double, 576> late;
            for (double &by : late) by = 0.15 * static_cast<double>(tremble());
            s.field([&](int row, double x) { return scene(row, x + speed * (f - 7) + late[static_cast<size_t>(row)]); }, 1);
        }
        return s.frame;
    };
    const Scene net = [&](int row, double x) { return Ire{std::min(gaps(row, x).y, gaps(600 - row, x).y)}; };
    within("still, crossed: levels", show(net, 0, 1).error(net, 20, 550, 2), 11);

    // Points of the in-between lines unlike the lines above and below where the scene has nothing like that, out of 1000
    const auto dots = [&](double speed, uint64_t seed) {
        const Frame f = show(gaps, speed, seed);
        const auto unlike = [](const auto &at, int row, int x) { return std::fabs(2 * at(row, x) - at(row - 1, x) - at(row + 1, x)) / 2; };
        const auto shown = [&](int row, int x) { return static_cast<double>(f.at(row, x)); };
        const auto truth = [&](int row, int x) { return kLevels * static_cast<double>(gaps(row, x).y); };
        int found = 0, all = 0;
        for (int row = 20; row < 550; row += 2)
            for (int x = 24; x < 696; x++, all++) {
                bool fine = false;
                for (int k = 0; k < 9 && !fine; k++) fine = unlike(shown, row, x) <= unlike(truth, row + k / 3 - 1, x + k % 3 - 1) + 15;
                found += !fine;
            }
        return 1000. * found / all;
    };
    within("moving slowly: dots out of 1000 points", dots(0.7, 2), 4);
    within("moving: dots out of 1000 points", dots(3, 3), 4);
}

TEST("far outside the scale: white stays white, black stays black") {  // a weak signal with shallow sync looks like this
    Screen s({.smooth_lines = 1, .noise_filter = 1}, 1);
    const Scene scene = [](int, double x) { return Ire{std::fmod(x, 90) < 45 ? 5000.f : -5000.f}; };
    for (int f = 0; f < 3; f++) s.field(scene, 1);
    int wrong = 0;
    for (int row = 20; row < 560; row++)
        for (int x = 45; x < 675; x++)
            if (x % 45 > 6 && x % 45 < 39) wrong += s.frame.at(row, x) != (x % 90 < 45 ? 255 : 0);
    CHECK(wrong == 0);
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
            for (size_t k = 30; k < 330; k++) e.add(std::hypot(o.u[k], o.v[k]));
        });
        within(s->pal ? "PAL: false color, IRE" : "NTSC: false color, IRE", e.rms(), s->pal ? 0.45 : 0.6);
    }
    Error hue;
    lines(kPal, 2, 15. / 360, [](int) { return Ire{50, 20, 15}; }, [&](const Yuv &o) {
        double u = 0, v = 0;
        for (size_t k = 30; k < 330; k++) u += static_cast<double>(o.u[k]), v += static_cast<double>(o.v[k]);
        hue.add((std::atan2(v, u) - std::atan2(15, 20)) / kTurns * 360);
    });
    within("PAL: hue when the phase is 15° off, degrees", hue.rms(), 3);

    std::array<double, kWidth> mean{};
    lines(kPal, 3, 0, [](int x) { return Ire{50, x < 360 ? -20.f : 20.f}; }, [&](const Yuv &o) {
        for (size_t c = 1; c + 2 < kColours; c++)  // as it is shown
            mean[2 * c] += static_cast<double>(o.u[c]), mean[2 * c + 1] += static_cast<double>(9 * (o.u[c] + o.u[c + 1]) - o.u[c - 1] - o.u[c + 2]) / 16;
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
        std::vector<float> out(video.size());
        s.demodulate(i.data() + 1, q.data() + 1, out.size(), 1, out.data());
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
    within("noise_filter: noise at 14 dB, levels", flat(still.receive({.comb = 1, .noise_filter = 1}, 8, 14)), 2.6);
    within("sparkles: specks at 0 dB, per 1000 points", specks(still.receive({.sparkles = 1}, 8, 0)), 17);
    within("weak_signal: noise at -2 dB, levels", flat(still.receive({.weak_signal = 1}, 8, -2)), 40);
    within("hold_torn: short fades, levels", flat(still.receive({.hold_torn = 1}, 8, 30, {.faded = fade})), 15);

    const auto bar = [](int field, int, double x) { return Ire{x >= 100 + 20 * field && x < 300 + 20 * field ? 70.f : 30.f}; };
    const Camera moving(8, false, bar);
    within("smooth_lines: combing on motion, levels", moving.receive({.smooth_lines = 1}, 8, 35).error([&](int row, double x) { return bar(7, row, x); }, 20, 500), 8);

    const Camera dim(2, false, [](int, int, double x) { return Ire{x > 300 ? 75.f : 0.f}; });
    within("auto_levels: a dim camera is short of 255 by", 255 - dim.receive({.auto_levels = 1}, 30, 35).at(300, 500), 40);
}

namespace {

// Top: black-and-white bars, bottom: two colors
Ire bars_and_colours(int, int row, double x) {
    if (row < 288) return {std::fmod(x, 120) < 60 ? 70.f : 30.f};
    return x < 360 ? Ire{50, 15, 10} : Ire{40, -10, 15};
}
const Scene kBars = [](int row, double x) { return bars_and_colours(0, row, x); };

// Mean color of the two halves against the sent one, the worst of R - G and B - G, levels. Averaging leaves no noise
double colour_off(const Frame &f) {
    double worst = 0;
    for (const int left : {40, 390}) {
        double red = 0, blue = 0, count = 0;
        for (int row = 300; row < 560; row++)
            for (int x = left; x < left + 290; x++, count++) red += f.at(row, x, 0) - f.at(row, x), blue += f.at(row, x, 2) - f.at(row, x);
        const Ire p = kBars(400, left);
        const double green = -0.39473 * p.u - 0.58081 * p.v;
        worst = std::max({worst, std::fabs(red / count - kLevels * (p.v / 0.877 - green)), std::fabs(blue / count - kLevels * (p.u / 0.492 - green))});
    }
    return worst;
}

}  // namespace

TEST("weak signal: noise, specks, edges and color") {
    const Camera camera(8, true, bars_and_colours);
    const auto specks = [](const Frame &f) {  // points of the flat colors with brightness off by a quarter of the range, per 1000
        double count = 0;
        for (int row = 300; row < 560; row++)
            for (int x = 40; x < 680; x++) {
                const double light = 0.299 * f.at(row, x, 0) + 0.587 * f.at(row, x, 1) + 0.114 * f.at(row, x, 2);
                count += (x < 330 || x >= 390) && std::fabs(light - kLevels * (x < 360 ? 50 : 40)) > 60;
            }
        return count * 1000 / (260 * 580);
    };
    const auto edges = [](const Frame &f) {  // mean of all the rows, so noise does not matter
        Error e;
        for (int x = 40; x < 680; x++) {
            double mean = 0;
            for (int row = 20; row < 280; row++) mean += f.at(row, x) / 260.;
            e.add(mean - kLevels * static_cast<double>(kBars(100, x).y));
        }
        return e.rms();
    };
    const Frame weak = camera.receive({.weak_signal = 1}, 8, -3), better = camera.receive({.weak_signal = 1}, 8, 1);
    within("-3 dB: specks, per 1000 points", specks(weak), 10);
    within("-3 dB: blur of edges, levels", edges(weak), 14);
    within("-3 dB: mean color, levels", colour_off(weak), 40);
    within("+1 dB: noise, levels", better.error(kBars, 300, 560, 1, 40, 330), 24);
    within("+1 dB: mean color, levels", colour_off(better), 25);
    for (const double off : {-2.5, 2.5}) within(off < 0 ? "-3 dB, 2.5 MHz below the channel: specks" : "-3 dB, 2.5 MHz above the channel: specks", specks(camera.receive({.weak_signal = 1}, 8, -3, {.offset_mhz = off})), 10);
}

TEST("lines stay in place: another crystal, gaps, no vertical sync, interference") {
    const Camera camera(2, false, bars_and_colours);
    const auto stripes = [](int, int, double x) { return Ire{50 + 30 * static_cast<float>(std::cos(kTurns * 3 / kGridMhz * x))}; };  // 3 MHz
    const Camera fine(2, false, stripes);
    for (const double ppm : {0., 90.}) {
        const Frame f = fine.receive({}, 6, 40, {.clock_ppm = ppm});
        within(ppm == 0 ? "3 MHz stripes, levels" : "3 MHz stripes, the camera is 90 ppm off", f.error([&](int row, double x) { return stripes(0, row, x); }, 20, 560), 5);
    }
    // Where the stripes of every row stand against their mean place. Along a row noise averages out
    const Frame noisy = fine.receive({}, 6, 8);
    double shift = 0;
    for (int row = 20; row < 560; row++) {
        double re = 0, im = 0;
        for (int x = 24; x < 696; x++) re += noisy.at(row, x) * std::cos(kTurns * 3 / kGridMhz * x), im += noisy.at(row, x) * std::sin(kTurns * 3 / kGridMhz * x);
        shift += std::pow(std::atan2(im, re) / kTurns * kGridMhz / 3, 2) / 540;
    }
    within("8 dB: lines jump sideways, pixels", std::sqrt(shift), 0.11);
    const Camera gray(2, false, [](int, int, double) { return Ire{50}; });
    within("a hum in the transmitter: bars of brightness, levels", gray.receive({}, 6, 30, {.hum_mhz = 0.4}).error([](int, double) { return Ire{50}; }, 20, 560), 12);
    const auto rows = [](int, int row, double) { return Ire{row % 4 < 2 ? 80.f : 30.f}; };
    within("every field draws its own rows, levels", Camera(2, false, rows).receive({}, 6, 35).error([&](int row, double x) { return rows(0, row, x); }, 20, 560), 5);

    double sum = 0;
    int fields = 0;
    const auto look = [&, next = 240.](const Frame &f, double ms) mutable {  // once per field, when no line is empty any more
        if (ms < next) return;
        sum += f.error(kBars, 20, 280), fields++, next += 20;
    };
    camera.receive({.hold_torn = 1}, 20, 25, {.lose = 9, .watch = look});
    within("a quarter of the signal lost in gaps: levels", sum / fields, 10);

    const auto no_sync = [](int field, int half) { return field >= 4 && (half < 16 || half >= 612); };
    Frame before;
    const Frame blind = camera.receive({.hold_torn = 1}, 12, 30, {.faded = no_sync, .watch = [&](const Frame &f, double ms) { if (ms < 160) before = f; }});
    int shown = 0;
    for (size_t row = 0; row < 576; row++) shown += blind.shown[row] - before.shown[row];
    within("no vertical sync: rows not shown, %", 100 - shown * 100. / (4 * 288), 10);
    within("no vertical sync: levels", blind.error(kBars, 20, 280), 10);

    const auto jammed = [](int field, int half) { return field >= 4 && half > 60 && half < 600 && half % 100 < 2; };
    within("another signal over single lines: levels", camera.receive({.hold_torn = 1}, 8, 30, {.jammed = jammed}).error(kBars, 40, 280), 14);
}

TEST("lost lines: restored from the lines around where it moves, from the previous frame where it is still") {
    // The error of the rows of the last field that were hit
    const auto left = [](const Camera &camera, const Scene &truth, const Where &hit, const Reception &air, bool weak = false) {
        const Frame f = camera.receive({.smooth_lines = 1, .hold_torn = 1, .weak_signal = weak, .sparkles = 1}, 8, weak ? 4 : 30, air);
        Error e;
        for (int row = 41; row < 540; row += 2)
            for (int x = 24; hit(7, row + 44) && x < 696; x++) e.add(f.at(row, x) - kLevels * static_cast<double>(truth(row, x).y));
        return e.rms();
    };
    const auto view = [](int field, int row, double x) {  // 14 pixels per field
        const double at = x + 14 * field;
        return Ire{50 + 20 * static_cast<float>(std::sin(kTurns * (at + 0.5 * row) / 72)) + 12 * static_cast<float>(std::sin(kTurns * (at - 0.3 * row) / 37.8947))};
    };
    const auto fine = [](int, int row, double) { return Ire{row % 4 < 2 ? 70.f : 30.f}; };
    const Camera moving(8, false, view), still(8, false, fine);
    const Scene moved = [&](int row, double x) { return view(7, row, x); }, stayed = [&](int row, double x) { return fine(0, row, x); };
    const auto of_30 = [](int count) { return [count](int field, int half) { return field >= 4 && half > 60 && half < 600 && (half / 2 + 7 * field) % 30 < count; }; };
    const Where one = of_30(1), four = of_30(4), piece = [&](int field, int half) { return half % 2 == 1 && one(field, half); };
    within("moving, no carrier in 1 line of 30: levels", left(moving, moved, one, {.faded = one}), 8);
    within("moving, no carrier in 4 lines of 30", left(moving, moved, four, {.faded = four}), 12);
    within("still, no carrier in 4 lines of 30", left(still, stayed, four, {.faded = four}), 6);
    within("moving, no carrier for 6 µs in 1 line of 30", left(moving, moved, one, {.hole = piece}), 6);
    within("moving, 6 µs of Wi-Fi in 1 line of 30", left(moving, moved, one, {.burst = piece}), 6);
    within("moving, weak signal, no carrier in 4 lines of 30", left(moving, moved, four, {.faded = four}, true), 52);
}

TEST("fades: on the edge of reception the picture moves, without a transmitter there is no snow") {
    const Camera camera(2, false, bars_and_colours);
    // Rows drawn since this moment
    const auto drawn = [&](const vrx_picture &p, int fields, double snr, double from_ms, const Where &gone, int least) {
        Frame before;
        const Frame f = camera.receive(p, fields, snr, {.faded = gone, .watch = [&](const Frame &now, double ms) { if (ms < from_ms) before = now; }});
        int rows = 0;
        for (size_t row = 0; row < 576; row++) rows += f.shown[row] - before.shown[row] >= least;
        return rows;
    };
    within("the edge of reception, 10 fields: rows drawn less than twice, %", 100 - drawn({.hold_torn = 1, .sparkles = 1}, 16, -2.5, 120, {}, 2) / 5.76, 2);
    within("weak signal, -9 dB, 10 fields: rows drawn less than twice, %", 100 - drawn({.hold_torn = 1, .weak_signal = 1}, 20, -9, 200, {}, 2) / 5.76, 2);
    const auto off = [](int field, int half) { return field > 4 || (field == 4 && half >= 100); };
    for (const bool weak : {false, true})
        within(weak ? "weak signal, the transmitter is off: rows of snow" : "the transmitter is off: rows of snow", drawn({.hold_torn = 1, .weak_signal = weak}, 12, 20, 84, off, 1), 4);
}

TEST("fades: noise is not taken for a weak signal, the picture stays in place") {
    const Scene truth = [](int row, double x) { return Ire{(row / 48 + static_cast<int>(x / 120)) % 2 ? 70.f : 30.f}; };  // a jump is visible both ways
    const Camera camera(2, false, [&](int, int row, double x) { return truth(row, x); });
    // No carrier for an eighth of the time, 2.6 ms at once, each time in another place. When it hides the vertical sync, some fields are lost anyway
    const auto fade = [](int field, int half) { return field >= 3 && Noise(static_cast<uint64_t>(field * 1000 + half / 80)).next() % 8 == 0; };
    int fields = 0, spoiled = 0;
    const auto look = [&, next = 100.](const Frame &f, double ms) mutable {  // once per field
        if (ms < next) return;
        spoiled += f.error(truth, 20, 556) > 30, fields++, next += 20;
    };
    camera.receive({.hold_torn = 1, .weak_signal = 1, .sparkles = 1}, 200, 30, {.faded = fade, .watch = look});
    within("a strong signal in fades: spoiled fields, %", 100. * spoiled / fields, 14);
}

TEST("fades: the high-pass filter of the receiver does not hide them") {
    const Scene truth = [](int row, double x) { return Ire{row / 48 % 2 ? 30.f + 40 * static_cast<float>(x) / 720 : 55.f}; };
    const Camera camera(2, false, [&](int, int row, double x) { return truth(row, x); });
    const auto fade = [](int, int half) { return half % 100 >= 60 && half % 100 < 72; };  // 6 lines of 50
    const auto error = [&](double offset_mhz) {
        return camera.receive({.smooth_lines = 1, .hold_torn = 1}, 14, 30, {.faded = fade, .offset_mhz = offset_mhz, .charge = 0.21}).error(truth, 20, 556);
    };
    within("the transmitter on its channel: levels", error(0), 8);
    within("1.6 MHz off it", error(1.6), 8);
}

TEST("the picture comes soon, wherever in the frame reception starts") {
    const Camera camera(2, false, bars_and_colours);
    for (const bool weak : {false, true}) {
        double worst = 0;
        for (size_t start = 0; start < 5; start++) {
            double first = 60;
            camera.receive({.weak_signal = weak}, 3, weak ? 0 : 30, {.from = 40000 + start * 177777, .watch = [&](const Frame &f, double ms) {
                if (first == 60 && std::count_if(f.shown.begin(), f.shown.end(), [](int n) { return n > 0; }) > 20) first = ms;
            }});
            worst = std::max(worst, first);
        }
        within(weak ? "weak signal: ms of signal before the first lines" : "ms of signal before the first lines", worst, 25);
    }
}
