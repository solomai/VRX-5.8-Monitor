// SPDX-License-Identifier: GPL-2.0-only
// Simulator or file → queues → decoder → frame.
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <thread>
#include <vector>

#include "analog/decoder.h"
#include "analog/front_end.h"
#include "check.h"
#include "pipeline/pipeline.h"
#include "source/file_source.h"
#include "source/sim_signal.h"
#include "source/sim_source.h"

using namespace vrx;

namespace {

struct Result {
    PipelineStats stats;
    SourceStatus source;
    std::vector<uint8_t> pixels;
    vrx_rows rows{sizeof(vrx_rows), 0, 0, 0, 0, 0};

    std::array<int, 3> at(double x, double y) const {  // a 9×9 average around a frame point
        std::array<int, 3> sum{};
        const int cx = static_cast<int>(x * rows.width), cy = static_cast<int>(y * rows.height);
        for (int j = -4; j <= 4; j++)
            for (int i = -4; i <= 4; i++)
                for (size_t c = 0; c < 3; c++) sum[c] += pixels[(size_t(cy + j) * rows.width + size_t(cx + i)) * 4 + c];
        for (int &v : sum) v /= 81;
        return sum;
    }
};

// Processes the whole source without pacing and losses. The state is taken as soon as the source has ended.
Result process(BankSource &source, const vrx_picture &picture = {}) {
    VideoFeed feed;
    Pipeline pipeline(feed, nullptr, {.lossless = true});
    pipeline.set_picture(picture);
    std::atomic<bool> over{false};
    source.start([&](const uint64_t *w, size_t n, const BankInfo &i) { pipeline.push(w, n, i); },
                 [&] {
                     const auto link = source.status().link;
                     if (link == VRX_LINK_ENDED || link == VRX_LINK_FAILED) over = true;
                 });
    while (!over) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    Result r{pipeline.stats(), source.status(), {}};
    source.stop();
    uint64_t seen = 0;
    if (feed.read(seen, nullptr, 0, r.rows) == VRX_ROWS_RESIZED) {
        r.pixels.resize(size_t{r.rows.width} * r.rows.height * 4);
        feed.read(seen, r.pixels.data(), r.rows.width * 4, r.rows);
    }
    return r;
}

SimSource::Faults fast(double seconds) { return {.paced = false, .limit_s = seconds}; }

bool near(std::array<int, 3> a, std::array<int, 3> b, int by) {
    const bool ok = std::abs(a[0] - b[0]) <= by && std::abs(a[1] - b[1]) <= by && std::abs(a[2] - b[2]) <= by;
    if (!ok) std::printf("  color %d %d %d, should be %d %d %d\n", a[0], a[1], a[2], b[0], b[1], b[2]);
    return ok;
}

void check_bars(const Result &r, int by) {
    CHECK(!r.pixels.empty());
    if (r.pixels.empty()) return;
    CHECK(near(r.at(0.09, 0.3), {195, 195, 195}, by));
    CHECK(near(r.at(0.22, 0.3), {195, 195, 0}, by));
    CHECK(near(r.at(0.36, 0.3), {0, 195, 195}, by));
    CHECK(near(r.at(0.50, 0.3), {0, 195, 0}, by));
    CHECK(near(r.at(0.64, 0.3), {195, 0, 195}, by));
    CHECK(near(r.at(0.78, 0.3), {195, 0, 0}, by));
    CHECK(near(r.at(0.92, 0.3), {0, 0, 195}, by));
}

}  // namespace

// NTSC raises black by 7.5 IRE, so dark channels are a bit lighter
constexpr int kNtscBy = 32, kPalBy = 20;

TEST("NTSC: standard, size, 60 fields/s and colors") {
    SimSource source({.snr_db = 30}, fast(1));
    const Result r = process(source);
    CHECK(r.stats.signal && r.stats.standard == VRX_STANDARD_NTSC);
    CHECK(r.rows.width == 720 && r.rows.height == 484);
    CHECK(r.stats.fields >= 45 && r.stats.fields <= 60);
    CHECK(r.stats.demod_lost == 0 && r.stats.decode_lost == 0);
    check_bars(r, kNtscBy);
}

TEST("PAL: standard, size, 50 fields/s and colors") {
    SimSource source({.pal = 1, .snr_db = 30}, fast(1));
    const Result r = process(source);
    CHECK(r.stats.signal && r.stats.standard == VRX_STANDARD_PAL);
    CHECK(r.rows.width == 720 && r.rows.height == 576);
    CHECK(r.stats.fields >= 37 && r.stats.fields <= 50);
    check_bars(r, kPalBy);
}

// After a channel change reception starts at a random place in the frame. Once every tenth start stayed without color forever.
TEST("color is there after 40 ms from any place in the frame") {
    std::atomic<int> next{0}, grey{0};
    std::array<std::thread, 4> threads;
    for (std::thread &t : threads)
        t = std::thread([&] {
            for (int k; (k = next++) < 48;) {
                const bool pal = k % 2;
                SimSignal signal(pal);
                signal.skip(static_cast<size_t>(k) * 66'733 + 1'000);  // evenly across two fields
                analog::Hints hints;
                analog::FrontEnd front(SimSignal::kSampleRate, 0);
                analog::Decoder decoder([](const analog::Decoder::Rows &) {}, hints);
                decoder.set_picture({});
                std::vector<uint64_t> words(kBankSamples);
                std::vector<float> video;
                for (int b = 0; b < 200; b++) {
                    signal.next(words.data(), words.size(), {.snr_db = 30});
                    front.process(words.data(), words.size(), {VRX_ANTENNA_COMBINED, true}, hints, video);
                    decoder.decode(video.data(), video.size(), front.gone(), 0, b == 0);
                }
                grey += !decoder.stats().colour;
            }
        });
    for (std::thread &t : threads) t.join();
    CHECK(grey == 0);
}

TEST("all decoder settings and combining two receivers") {
    SimSource source({.pal = 1, .snr_db = 30}, fast(1));
    const Result r = process(source, {VRX_ANTENNA_COMBINED, 1, 1, 1, 1, 1, 1, 1});
    CHECK(r.stats.signal && r.stats.standard == VRX_STANDARD_PAL);
    CHECK(r.stats.fields >= 37);
    CHECK(!r.pixels.empty());
    if (r.pixels.empty()) return;
    const auto grey = r.at(0.09, 0.3), red = r.at(0.78, 0.3);
    CHECK(std::abs(grey[0] - grey[2]) < 20 && red[0] > 150 && red[1] < 50 && red[2] < 50);
}

TEST("the transmitter is shifted 5 MHz from the band center") {
    SimSource source({.snr_db = 30, .offset_hz = -5e6}, fast(0.6));
    const Result r = process(source);
    CHECK(r.stats.signal);
    check_bars(r, kNtscBy);
}

TEST("a weak 3 dB signal is still video, pure noise is not") {
    SimSource weak({.snr_db = 3}, fast(1));
    CHECK(process(weak).stats.signal);
    SimSource noise({.muted = 1}, fast(1));
    const Result r = process(noise);
    CHECK(!r.stats.signal && r.stats.fields == 0);
}

TEST("'weak signal' holds video at -8 dB, but does not see it in pure noise") {
    const vrx_picture weak_on{.weak_signal = 1};
    SimSource off({.pal = 1, .snr_db = -8}, fast(1)), on({.pal = 1, .snr_db = -8}, fast(1)), noise({.muted = 1}, fast(1));
    CHECK(!process(off).stats.signal);
    const Result r = process(on, weak_on);
    CHECK(r.stats.signal && r.stats.standard == VRX_STANDARD_PAL && r.stats.sync_snr > 5);
    CHECK(!process(noise, weak_on).stats.signal);
}

TEST("1 % of banks lost: the picture holds, the losses are counted") {
    SimSource::Faults f = fast(1);
    f.lose = 0.01;
    SimSource source({.snr_db = 30}, f);
    const Result r = process(source);
    CHECK(r.stats.signal && r.stats.fields >= 45);
    CHECK(r.stats.banks_lost >= 20 && r.stats.banks_lost <= 90);
}

TEST("a .cs16 file decodes the same as the simulator") {
    const auto base = std::filesystem::temp_directory_path() / "vrx-decode-test";
    {
        SimSignal signal(true);
        std::vector<uint64_t> words(kBankSamples);
        std::ofstream data(base.string() + ".cs16", std::ios::binary);
        for (int bank = 0; bank < 3000; bank++) {
            signal.next(words.data(), words.size(), {.pal = 1, .snr_db = 25, .offset_hz = 2e6});
            for (const uint64_t w : words) {
                const int16_t iq[2] = {static_cast<int16_t>((w & 0xFFF) << 4), static_cast<int16_t>((w >> 12 & 0xFFF) << 4)};
                data.write(reinterpret_cast<const char *>(iq), 4);
            }
        }
        std::ofstream(base.string() + ".json") << R"({"sample_rate": 40000000, "centre_hz": 5800000000, "vtx_hz": 5802000000})";
    }
    FileSource source(base.string() + ".cs16", {.paced = false});
    const Result r = process(source);
    CHECK(r.source.link == VRX_LINK_ENDED);
    CHECK(r.stats.signal && r.stats.standard == VRX_STANDARD_PAL);
    CHECK(r.stats.centre_hz == 5802e6 && r.stats.banks == 3000);
    check_bars(r, kPalBy);
    std::filesystem::remove(base.string() + ".cs16");
    std::filesystem::remove(base.string() + ".json");
}

TEST("a missing file and a foreign format give an error code") {
    FileSource none("vrx-no-such-file.cs16", {.paced = false});
    const Result a = process(none);
    CHECK(a.source.link == VRX_LINK_FAILED && a.source.error == VRX_ERROR_FILE_OPEN);
    const auto base = std::filesystem::temp_directory_path() / "vrx-format-test";
    std::ofstream(base.string() + ".cs16") << "1234";
    std::ofstream(base.string() + ".json") << "{}";
    FileSource bad(base.string() + ".cs16", {.paced = false});
    const Result b = process(bad);
    CHECK(b.source.link == VRX_LINK_FAILED && b.source.error == VRX_ERROR_FILE_FORMAT);
    std::filesystem::remove(base.string() + ".cs16");
    std::filesystem::remove(base.string() + ".json");
}
