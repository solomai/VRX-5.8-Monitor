// SPDX-License-Identifier: GPL-2.0-only
// Queues and threads between the source and the screen. The tests set the capture time themselves and wait for a result
// for seconds, so a slow or busy computer gives the same answers.
#include "pipeline/pipeline.h"

#include <atomic>
#include <thread>
#include <vector>

#include "check.h"
#include "source/sim_signal.h"
#include "source/sim_source.h"

using namespace std::chrono_literals;
using namespace vrx;

namespace {

template <class Done>
bool wait(Done done, Clock::duration most = 10s) {
    for (const Time end = Clock::now() + most; Clock::now() < end; std::this_thread::sleep_for(1ms))
        if (done()) return true;
    return done();
}

// Reads new lines into a whole frame, as the screen does
struct Reader {
    std::vector<uint8_t> pixels;
    std::vector<Time> captured;
    vrx_rows rows{.size = sizeof rows};
    uint64_t seen = 0;
    bool read(const VideoFeed &feed) {
        vrx_rows_result result = feed.read(seen, pixels.data(), rows.width * 4, rows, &captured);
        if (result == VRX_ROWS_RESIZED) {
            pixels.assign(size_t{rows.width} * rows.height * 4, 0);
            result = feed.read(seen, pixels.data(), rows.width * 4, rows, &captured);
        }
        return result == VRX_ROWS_NEW;
    }
};

struct Transmitter {
    SimSignal signal{true};
    std::vector<uint64_t> words = std::vector<uint64_t>(kBankSamples);
    void send(Pipeline &pipeline, Time captured, double snr_db = 30) {
        signal.next(words.data(), words.size(), {.pal = 1, .snr_db = snr_db});
        BankInfo info;
        info.sample_rate = 40e6, info.centre_hz = 5.8e9, info.captured = captured;
        pipeline.push(words.data(), words.size(), info);
    }
};

}  // namespace

TEST("Q1: every line keeps the time its bank was captured, however long it was processed") {
    VideoFeed feed;
    Pipeline pipeline(feed, nullptr, {.lossless = true});
    Transmitter transmitter;
    const Time base = Clock::now() - 1h;
    constexpr int kBanks = 500;
    for (int bank = 0; bank < kBanks; bank++) transmitter.send(pipeline, base + bank * 200us);
    Reader reader;
    size_t lines = 0, wrong = 0;
    Time newest = base;
    const bool finished = wait([&] {
        if (reader.read(feed))
            for (const Time t : reader.captured) lines++, wrong += t < base || t > base + kBanks * 200us, newest = std::max(newest, t);
        return wrong > 0 || newest > base + (kBanks - 20) * 200us;
    });
    CHECK(finished && lines > 288 && wrong == 0);
}

TEST("whole fields: the screen gets the lines of one field at a time, all of them, right after the last one") {
    VideoFeed feed;
    const Time base = Clock::now() - 1h;  // a bank is 0.2048 ms
    std::mutex mutex;
    Reader reader;
    int fields = 0, few = 0, mixed = 0;
    Pipeline pipeline(feed, [&] {
        std::lock_guard lock(mutex);
        if (!reader.read(feed)) return;
        const auto [first, last] = std::minmax_element(reader.captured.begin(), reader.captured.end());
        fields++, few += fields > 2 && reader.captured.size() < 560, mixed += *last - *first > 19ms;
    }, {.lossless = true});
    pipeline.set_picture({.antenna = VRX_ANTENNA_A, .smooth_lines = 1, .whole_fields = 1});
    Transmitter transmitter;
    for (int bank = 0; bank < 1500; bank++) transmitter.send(pipeline, base + bank * 204800ns);  // 15 fields
    CHECK(wait([&] { std::lock_guard lock(mutex); return fields >= 11; }));
    std::lock_guard lock(mutex);
    std::printf("  %d fields\n", fields);
    CHECK(fields <= 16 && few == 0 && mixed == 0);
}

TEST("the last lines are announced too, when nothing follows them") {
    VideoFeed feed;
    Reader told;
    std::mutex mutex;
    Pipeline *running = nullptr;
    Pipeline pipeline(feed, [&] {
        if (!running->stats().signal) return;  // that announces the end of the signal, a quarter of a second later
        std::lock_guard lock(mutex);
        told.read(feed);
    }, {.lossless = true});
    running = &pipeline;
    Transmitter transmitter;
    for (int bank = 0; bank < 400; bank++) transmitter.send(pipeline, Clock::now());
    // The last lines may also be announced on time by chance, and a busy computer may stop a thread, so there are several rounds
    Reader all;
    int whole = 0;
    for (int round = 0; round < 8; round++) {
        for (int bank = 0; bank < 60; bank++) transmitter.send(pipeline, Clock::now());
        Time last = Clock::now();
        wait([&] {
            if (all.read(feed)) last = Clock::now();
            return Clock::now() - last > 50ms;
        });
        whole += wait([&] {
            std::lock_guard lock(mutex);
            return !all.pixels.empty() && told.pixels == all.pixels;
        }, 150ms);
    }
    std::printf("  %d rounds of 8\n", whole);
    CHECK(whole >= 6);
}

TEST("recording gets the same frame as the screen, to the last line") {
    VideoFeed feed;
    std::atomic<int> frames{0}, different{0};
    Pipeline pipeline(feed, nullptr, {.lossless = true, .frame = [&](const FramePtr &frame) {
        Reader screen;
        screen.read(feed);
        frames++, different += frame->pixels != screen.pixels;
    }});
    Transmitter transmitter;
    for (int bank = 0; bank < 1500 && frames < 12; bank++) transmitter.send(pipeline, Clock::now());
    CHECK(wait([&] { return frames >= 12; }));
    CHECK(different == 0);
}

TEST("metrics: every bank, line and loss is counted, and whoever reads them meanwhile does not disturb") {
    VideoFeed feed;
    constexpr int kBanks = 1500;
    std::atomic<bool> stop{false};
    Pipeline pipeline(feed, nullptr, {.lossless = true});
    Metrics &m = pipeline.metrics();
    uint64_t seen[4] = {}, troubles = 0;
    std::thread reader([&] {
        while (!stop) {
            for (size_t k = 0; const Troubles *from : {&m.usb.troubles, &m.demod.troubles, &m.decode.troubles, &m.decode.blind}) from->read(seen[k++], [&](const Trouble &) { troubles++; });
            m.demod.longest.take(), m.taken();
            std::this_thread::sleep_for(1ms);
        }
    });
    Transmitter transmitter;
    for (int bank = 0; bank < kBanks; bank++) transmitter.send(pipeline, Clock::now());
    const uint64_t signal = kBanks * 204800ull;
    CHECK(wait([&] { return m.decode.signal.get() == signal; }, 60s));
    stop = true, reader.join();
    std::printf("  %llu fields, %llu lines, %llu troubles\n", static_cast<unsigned long long>(m.decode.fields.get()), static_cast<unsigned long long>(m.decode.lines.get()), static_cast<unsigned long long>(troubles));
    CHECK(m.usb.banks.get() == kBanks && m.usb.lost.get() == 0 && m.demod.signal.get() == signal);
    CHECK(m.decode.fields.get() >= 11 && m.decode.fields.get() <= 16 && m.decode.lines.get() >= 11 * 288 && m.decode.lines.get() <= 16 * 320 && m.decode.broken.get() < 200);
    CHECK(m.demod.busy.get() > 0 && m.decode.busy.get() > 0 && m.demod.weak.get() == 0 && m.demod.weak_turns.get() == 0);
    // One bank of 61 is taken apart, and its parts cannot take longer than all the work
    const uint64_t probed = kBanks / 61 * 204800ull;
    CHECK(m.demod.probed.get() == probed && m.decode.probed.get() == probed);
    uint64_t demod = 0, decode = 0;
    for (size_t k = 0; k < m.parts.size(); k++) (k < analog::kSyncPart ? demod : decode) += m.parts[k].get();
    CHECK(demod > 0 && demod < m.demod.busy.get() && decode > 0 && decode < m.decode.busy.get());
}

TEST("Q2: after a stop of the decoder old data is dropped, not shown late") {
    for (const bool heavy : {false, true}) {  // heavy: too much work for one thread, so it is the queue of the second one that grows old
        VideoFeed feed;
        std::atomic<bool> stuck{false}, released{false};
        const auto work = [&] {
            for (const Time end = Clock::now() + 1500us; heavy && Clock::now() < end;) std::this_thread::yield();
        };
        Pipeline pipeline(feed, work, {.frame = [&](const FramePtr &) {
            stuck = true;
            while (!released) std::this_thread::sleep_for(1ms);
        }});
        SimSource source({.pal = 1, .snr_db = 30});
        source.start([&](const uint64_t *w, size_t n, const BankInfo &i) { pipeline.push(w, n, i); }, [] {});
        CHECK(wait([&] { return stuck.load(); }));
        const auto lost = [&] {
            const PipelineStats s = pipeline.stats();
            return s.demod_lost + s.decode_lost;
        };
        const uint64_t before = lost();
        std::this_thread::sleep_for(300ms);
        released = true;
        CHECK(wait([&] { return lost() > before; }, 3s));
        source.stop();
    }
}

TEST("one thread or two, as the load changes: only one of them decodes at a time") {
    VideoFeed feed;
    std::atomic<bool> inside{false};
    std::atomic<int> calls{0}, together{0};
    Pipeline pipeline(feed, [&] {
        together += inside.exchange(true);
        const bool heavy = calls++ / 10 % 2;
        for (const Time end = Clock::now() + (heavy ? 1500us : 50us); Clock::now() < end;) std::this_thread::yield();
        inside = false;
    }, {});
    SimSource source({.pal = 1, .snr_db = 30});
    source.start([&](const uint64_t *w, size_t n, const BankInfo &i) { pipeline.push(w, n, i); }, [] {});
    CHECK(wait([&] { return calls >= 300; }));
    source.stop();
    CHECK(together == 0);
}

TEST("the CPU constantly lags behind: the weak signal mode turns off, although it is chosen") {
    VideoFeed feed;
    Pipeline pipeline(feed, nullptr, {});
    pipeline.set_picture({.weak_signal = 1});
    Transmitter transmitter;
    // At -8 dB there is a picture only in this mode. The banks always come 10 ms late, as from a full queue
    Time next = Clock::now();
    const auto signal = [&](bool wanted) {
        for (const Time end = Clock::now() + 15s; Clock::now() < end; std::this_thread::sleep_for(1ms)) {
            for (int burst = 0; burst < 40 && next < Clock::now(); burst++, next += 500us) transmitter.send(pipeline, Clock::now() - 10ms, -8);
            if (pipeline.stats().signal == wanted) return true;
        }
        return false;
    };
    CHECK(signal(true));
    CHECK(signal(false));
    CHECK(pipeline.stats().weak_rests);  // the log says that it was not the user
}
