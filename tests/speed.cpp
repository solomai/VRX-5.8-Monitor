// SPDX-License-Identifier: GPL-2.0-only
// How much of a core each stage takes on a synthetic signal: tests/speed.py builds this with two versions of the core
// and compares them. Uses only what both versions have. One line per stage: name, time per second of signal.
#include <chrono>
#include <cstdio>
#include <functional>
#include <limits>
#include <memory>
#include <vector>

#include "analog/decoder.h"
#include "analog/front_end.h"
#include "record/look.h"
#include "scan/spectrum.h"
#include "source/sim_signal.h"

using namespace vrx;
using namespace vrx::analog;

namespace {

constexpr int kBanks = 250, kRounds = 12;  // 51 ms of signal

double seconds(const std::function<void()> &work) {
    const auto start = std::chrono::steady_clock::now();
    work();
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}

// The fastest round: everything else on the computer can only slow a round down
void best(const char *name, double signal_s, const std::function<double()> &round) {
    double least = std::numeric_limits<double>::max();
    for (int k = 0; k < kRounds; k++) least = std::min(least, round());
    std::printf("%s\t%.5f\n", name, least / signal_s);
}

void reception(const char *demod, const char *decode, double snr_db, const vrx_picture &picture) {
    SimSignal signal(true);
    std::vector<std::vector<uint64_t>> banks(kBanks, std::vector<uint64_t>(kBankSamples));
    for (auto &bank : banks) signal.next(bank.data(), bank.size(), {.pal = 1, .snr_db = snr_db});
    Hints hints;
    FrontEnd front(40e6, 0);
    const auto decoder = std::make_unique<Decoder>([](const Decoder::Rows &) {}, hints);
    decoder->set_picture(picture);
    std::vector<float> video;
    double decoding = 0, least = std::numeric_limits<double>::max();
    const double signal_s = kBanks * static_cast<double>(kBankSamples) / 40e6;
    best(demod, signal_s, [&] {
        double demodulating = 0;
        decoding = 0;
        for (const auto &bank : banks) {
            demodulating += seconds([&] { front.process(bank.data(), bank.size(), {static_cast<vrx_antenna>(picture.antenna), picture.weak_signal != 0, picture.sparkles != 0}, hints, video); });
            decoding += seconds([&] { decoder->decode(video.data(), video.size(), front.gone(), 0, false); });
        }
        least = std::min(least, decoding);
        return demodulating;
    });
    std::printf("%s\t%.5f\n", decode, least / signal_s);
}

}  // namespace

int main() {
    const vrx_picture all{VRX_ANTENNA_COMBINED, 1, 1, 1, 1, 1, 1, 1};
    reception("demod, one antenna", "decode, no settings", 30, {});
    reception("demod, two antennas", "decode, all settings", 30, all);
    reception("demod, weak signal", "decode, weak signal", 0, all);

    SimSignal signal(true);
    std::vector<uint64_t> words(32 * kBankSamples);
    signal.next(words.data(), words.size(), {.pal = 1, .snr_db = 20});
    scan::Spectrogram gram;
    std::array<float, 2> floor{};
    best("spectrum of a scan step", static_cast<double>(words.size()) / 40e6, [&] { return seconds([&] { gram.measure(words.data(), words.size(), 2, floor); }); });

    Frame frame;
    frame.width = 720, frame.height = 576, frame.pixels.assign(size_t{720} * 576 * 4, 90);
    std::vector<uint8_t> y(size_t{720} * 576), uv(size_t{720} * 288);
    const ColourMatrix colours = colour_matrix(0.1f, 0.1f, 0.1f);
    best("recording colors, 50 frames/s", 1. / 50, [&] { return seconds([&] { to_yuv(frame, colours, {y.data(), uv.data(), nullptr, 720, 720, true}); }); });
}
