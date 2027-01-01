// SPDX-License-Identifier: GPL-2.0-only
// Only vrx/core.h and the real library: what the app sees.
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>
#include <utility>
#include <vector>
#ifndef _WIN32
#include <signal.h>
#endif
#ifdef __linux__
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#include "check.h"
#include "vrx/core.h"

namespace {

struct Core {
    vrx_core *core = nullptr;
    std::atomic<int> changes{0};
    explicit Core(const char *log = std::getenv("VRX_TEST_LOG")) {  // log folder: why a case fails
        const vrx_config config{sizeof config, log};
        vrx_create(&config, &core);
        vrx_on_change(core, [](void *self) { static_cast<Core *>(self)->changes++; }, this);
    }
    ~Core() { vrx_destroy(core); }
    void send(vrx_command c) {
        c.size = sizeof c;
        CHECK(vrx_send(core, &c) == VRX_OK);
    }
    vrx_state state() {
        vrx_state s{};
        s.size = sizeof s;
        CHECK(vrx_get_state(core, &s) == VRX_OK);
        return s;
    }
    template <class Done>
    bool wait(Done done, int ms = 4000) {
        for (int i = 0; i < ms / 5; i++) {
            if (done(state())) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return false;
    }
};
const auto kSignal = [](const vrx_state &s) { return s.signal != 0; };
const auto kNoSignal = [](const vrx_state &s) { return s.signal == 0; };

vrx_command open_sim(uint32_t pal) {
    vrx_command c{};
    c.type = VRX_COMMAND_OPEN, c.source = VRX_SOURCE_SIM;
    c.sim.pal = pal, c.sim.snr_db = 30;
    return c;
}

vrx_command open_air(int32_t channel) {
    vrx_command c = open_sim(0);
    c.source = VRX_SOURCE_AIR, c.channel = channel;
    return c;
}

}  // namespace

TEST("wrong arguments return a code, not a crash") {
    vrx_core *core = nullptr;
    CHECK(vrx_create(nullptr, &core) == VRX_BAD_ARGUMENT);
    const vrx_config zero{0};
    CHECK(vrx_create(&zero, &core) == VRX_BAD_ARGUMENT);
    vrx_destroy(nullptr);
    Core c;
    CHECK(vrx_send(c.core, nullptr) == VRX_BAD_ARGUMENT);
    vrx_command unknown{};
    unknown.size = sizeof unknown, unknown.type = 99;
    CHECK(vrx_send(c.core, &unknown) == VRX_BAD_ARGUMENT);
    vrx_command no_path{};
    no_path.size = sizeof no_path, no_path.type = VRX_COMMAND_OPEN, no_path.source = VRX_SOURCE_FILE;
    CHECK(vrx_send(c.core, &no_path) == VRX_BAD_ARGUMENT);
    CHECK(vrx_get_state(c.core, nullptr) == VRX_BAD_ARGUMENT);
}

TEST("frequency, gain, channel and interval out of range are not accepted") {
    Core c;
    vrx_command radio{};
    radio.size = sizeof radio, radio.type = VRX_COMMAND_OPEN, radio.source = VRX_SOURCE_ADAPTER;
    radio.channel = VRX_CHANNELS;
    CHECK(vrx_send(c.core, &radio) == VRX_BAD_ARGUMENT);
    radio.type = VRX_COMMAND_RADIO;
    for (const double mhz : {2400., 4900., 6200., std::nan("")}) {
        radio.radio.freq_hz = mhz * 1e6;
        CHECK(vrx_send(c.core, &radio) == VRX_BAD_ARGUMENT);
    }
    radio.radio = {.freq_hz = 5917e6, .rate = 9, .manual_gain = 0, .gain_db = 0};
    CHECK(vrx_send(c.core, &radio) == VRX_BAD_ARGUMENT);
    radio.radio = {.freq_hz = 5917e6, .rate = 0, .manual_gain = 1, .gain_db = 60};
    CHECK(vrx_send(c.core, &radio) == VRX_BAD_ARGUMENT);
    radio.radio.gain_db = 20;
    CHECK(vrx_send(c.core, &radio) == VRX_OK);
    vrx_command other{};
    other.size = sizeof other, other.type = VRX_COMMAND_CHANNEL, other.channel = -1;
    CHECK(vrx_send(c.core, &other) == VRX_BAD_ARGUMENT);
    other.type = VRX_COMMAND_INTERVAL;
    CHECK(vrx_send(c.core, &other) == VRX_BAD_ARGUMENT);
    vrx_event event{};
    event.size = sizeof event;
    CHECK(vrx_next_event(c.core, &event) == 0 && vrx_next_event(c.core, nullptr) == 0);
    CHECK(c.state().link == VRX_LINK_CLOSED);  // without an open adapter nothing turns on
}

TEST("an older app with a shorter struct gets only its own fields") {
    Core c;
    unsigned char raw[sizeof(vrx_state)];
    std::memset(raw, 0xAB, sizeof raw);
    const uint32_t size = 8;
    std::memcpy(raw, &size, 4);
    CHECK(vrx_get_state(c.core, reinterpret_cast<vrx_state *>(raw)) == VRX_OK);
    CHECK(raw[0] == 8 && raw[4] == 0 && raw[8] == 0xAB);
}

TEST("V11: the warning comes while the picture is still there, with any decoder settings") {
    for (const uint32_t weak_signal : {0u, 1u}) {
        Core c;
        vrx_command picture{};
        picture.type = VRX_COMMAND_PICTURE, picture.picture.weak_signal = weak_signal, picture.picture.sparkles = 1;
        c.send(picture);
        c.send(open_sim(1));
        CHECK(c.wait(kSignal));
        std::this_thread::sleep_for(std::chrono::milliseconds(2600));  // reception has to stay good for a while
        vrx_command sim{};
        sim.type = VRX_COMMAND_SIM, sim.sim.pal = 1;
        double warned = 99, gone = 99;
        for (double snr = 8; snr > -16 && gone > 90; snr -= 1) {  // the transmitter moves away
            sim.sim.snr_db = snr;
            c.send(sim);
            std::this_thread::sleep_for(std::chrono::milliseconds(300));
            const vrx_state s = c.state();
            if (warned > 90 && s.weak) warned = s.snr_db;
            if (!s.signal) gone = snr + 3.5;  // within the receiver band
        }
        std::printf("  'weak signal' %u: warning at %.1f dB, the picture disappears at %.1f dB\n", weak_signal, warned, gone);
        CHECK(warned < 9.5 && warned > gone + 4);
    }
}

TEST("simulator: signal, lines, standard change, transmitter off, close") {
    Core c;
    CHECK(c.state().link == VRX_LINK_CLOSED);
    c.send(open_sim(0));
    CHECK(c.wait(kSignal));
    CHECK(c.state().standard == VRX_STANDARD_NTSC && c.changes > 0);

    uint64_t seen = 0;
    vrx_rows rows{.size = sizeof rows};
    c.wait([](const vrx_state &s) { return s.fields > 2; });
    CHECK(vrx_read_rows(c.core, &seen, nullptr, 0, &rows) == VRX_ROWS_RESIZED);
    CHECK(rows.width == 720 && rows.height == 484);
    std::vector<uint8_t> pixels(size_t{rows.width} * rows.height * 4);
    CHECK(vrx_read_rows(c.core, &seen, pixels.data(), rows.width * 4, &rows) == VRX_ROWS_NEW);
    CHECK(rows.age_ms >= 0 && rows.age_ms < 100);
    CHECK(vrx_read_rows(c.core, &seen, pixels.data(), 100, &rows) == VRX_ROWS_NONE);  // the line stride is too small

    vrx_command change = open_sim(1);
    change.type = VRX_COMMAND_SIM;
    c.send(change);
    CHECK(c.wait([](const vrx_state &s) { return s.signal && s.standard == VRX_STANDARD_PAL; }));
    change.sim.muted = 1;
    c.send(change);
    CHECK(c.wait(kNoSignal));
    change.sim.muted = 0;
    c.send(change);
    CHECK(c.wait(kSignal));

    vrx_command close{};
    close.type = VRX_COMMAND_CLOSE;
    c.send(close);
    CHECK(c.wait([](const vrx_state &s) { return s.link == VRX_LINK_CLOSED && !s.signal; }));
}

TEST("something new: no more often than once per 2 ms, latency measured") {
    Core c;
    c.send(open_sim(1));
    CHECK(c.wait(kSignal));
    CHECK(c.state().delay_ms == 0);
    std::vector<uint8_t> pixels(720 * 576 * 4);
    uint64_t seen = 0;
    vrx_rows rows{.size = sizeof rows};
    const auto start = std::chrono::steady_clock::now();
    const auto passed = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count(); };
    const int before = c.changes;
    for (int last = before; passed() < 0.6;) {  // draw as soon as the core says there is something new
        if (last == c.changes) {
            std::this_thread::sleep_for(std::chrono::microseconds(100));
            continue;
        }
        last = c.changes;
        if (vrx_read_rows(c.core, &seen, pixels.data(), 720 * 4, &rows) == VRX_ROWS_RESIZED)
            vrx_read_rows(c.core, &seen, pixels.data(), 720 * 4, &rows);
        vrx_rows_shown(c.core);
    }
    const double rate = (c.changes - before) / passed();
    CHECK(rate > 100 && rate < 520);
    const vrx_state s = c.state();
    CHECK(s.delay_ms > 0 && s.delay_ms < 20 && s.delay_p99_ms >= s.delay_ms);
}

TEST("channel map: the scan goes round by itself, choosing a channel brings the picture back") {
    Core c;
    std::vector<vrx_channel> channels(VRX_CHANNELS);
    channels[0].size = sizeof(vrx_channel);
    CHECK(vrx_get_channels(c.core, channels.data(), VRX_CHANNELS) == VRX_CHANNELS);  // the table exists even without a source
    CHECK(!std::strcmp(channels[0].name, "R1") && channels[7].mhz == 5917 && channels[47].mhz == 5621 && channels[7].state == VRX_CHANNEL_UNCHECKED);
    vrx_command map{};
    map.type = VRX_COMMAND_MAP, map.map = 1;
    c.send(map);  // nothing to scan with

    const vrx_command open = open_air(7);
    c.send(open);
    CHECK(c.wait(kSignal));
    CHECK(!c.state().scanning && c.state().channel == 7);
    c.send(map);
    // When the CPU is busy, the simulator skips banks: what is lost in the first pass the next ones add
    vrx_signal signals[8]{};
    signals[0].size = sizeof signals[0];
    CHECK(c.wait([&](const vrx_state &s) { return s.scanning == VRX_SCAN_MAP && s.scan_passes >= 1 && s.scan_checked == VRX_CHANNELS && vrx_get_signals(c.core, signals, 8) == 4; }, 10000));
    const vrx_state s = c.state();
    CHECK(s.scan_checked == VRX_CHANNELS && s.scan_steps >= 31 && s.link == VRX_LINK_RUNNING);
    vrx_get_channels(c.core, channels.data(), VRX_CHANNELS);
    CHECK(channels[7].state == VRX_CHANNEL_VIDEO && channels[3].state == VRX_CHANNEL_VIDEO && channels[1].state == VRX_CHANNEL_DIGITAL);
    CHECK(channels[7].level_db > channels[3].level_db);
    CHECK(signals[0].kind == VRX_CHANNEL_VIDEO && signals[0].channel == 7 && signals[1].size == sizeof signals[0]);
    std::vector<float> db(VRX_SPECTRUM_POINTS);
    CHECK(vrx_get_spectrum(c.core, db.data(), VRX_SPECTRUM_POINTS) == VRX_SPECTRUM_POINTS);
    bool whole = true;
    for (const float v : db) whole &= std::isfinite(v);
    CHECK(whole);
    CHECK(vrx_get_channels(c.core, nullptr, 48) == 0 && vrx_get_signals(nullptr, signals, 8) == 0);

    // The source was opened again in the middle of a scan: viewing, not a scan
    c.send(open);
    CHECK(c.wait([](const vrx_state &v) { return !v.scanning && v.signal; }));
    c.send(map);
    CHECK(c.wait([](const vrx_state &v) { return v.scanning && v.scan_steps >= 3; }));

    // R4 was selected: there is a transmitter of another standard there
    vrx_command tune{};
    tune.type = VRX_COMMAND_CHANNEL, tune.channel = 3;
    c.send(tune);  // closes the map by itself
    CHECK(c.wait([](const vrx_state &v) { return !v.scanning && v.signal && v.standard == VRX_STANDARD_PAL && v.centre_hz == 5769e6; }));
    CHECK(c.state().channel_keep == 3);
    tune.type = VRX_COMMAND_RADIO, tune.radio.freq_hz = 5362e6;  // an exact frequency
    c.send(tune);
    CHECK(c.wait([](const vrx_state &v) { return !v.signal && v.channel == 40; }));
}

TEST("first run: the core finds the strongest transmitter by itself, auto search stays off") {
    Core c;
    c.send(open_air(-1));
    CHECK(c.wait([](const vrx_state &v) { return v.scanning == VRX_SCAN_SEARCH; }));
    CHECK(c.state().channel_keep == -1);
    CHECK(c.wait([](const vrx_state &v) { return !v.scanning && v.signal && v.channel == 7 && v.centre_hz == 5917e6; }, 10000));
    CHECK(c.state().channel_keep == 7 && !c.state().search && c.state().search_in_s < 0);
    vrx_event event{};
    event.size = sizeof event;
    CHECK(vrx_next_event(c.core, &event) == 0);  // there was no picture yet, nothing to compare with
}

TEST("auto search: moves to a stronger one, counts down, turns off on the last channel") {
    Core c;
    c.send(open_air(3));  // R4, 5 dB weaker than R8 with its 30 dB
    CHECK(c.wait([](const vrx_state &v) { return v.signal && v.channel == 3; }));
    vrx_command louder = open_air(3);
    louder.type = VRX_COMMAND_SIM, louder.sim.snr_db = 36;
    c.send(louder);
    vrx_command search{};
    search.type = VRX_COMMAND_INTERVAL, search.interval_s = 1;
    c.send(search);
    search.type = VRX_COMMAND_SEARCH, search.search = 1;
    c.send(search);
    CHECK(c.wait([](const vrx_state &v) { return v.scanning == VRX_SCAN_SEARCH && v.search && v.search_alive; }));
    CHECK(c.wait([](const vrx_state &v) { return !v.scanning && v.signal && v.channel == 7; }, 10000));
    vrx_event event{};
    event.size = sizeof event;
    CHECK(vrx_next_event(c.core, &event) == 1 && event.type == VRX_EVENT_STRONGER && event.channel == 7);
    CHECK(vrx_next_event(c.core, &event) == 0);
    CHECK(c.wait([](const vrx_state &v) { return v.search_in_s >= 0 && v.search_in_s <= 1; }));
    CHECK(c.wait([](const vrx_state &v) { return v.scanning == VRX_SCAN_SEARCH; }));  // by itself, after a second
    search.search = 0;
    c.send(search);
    CHECK(c.wait([](const vrx_state &v) { return !v.scanning && !v.search && v.signal && v.channel == 7; }));
}

TEST("color matrix: in the middle changes nothing, gray stays gray") {
    float m[12];
    const auto apply = [&](float r, float g, float b) {
        std::array<float, 3> out{};
        for (size_t i = 0; i < 3; i++) out[i] = m[4 * i] * r + m[4 * i + 1] * g + m[4 * i + 2] * b + m[4 * i + 3];
        return out;
    };
    const auto near = [](float a, float b) { return std::fabs(a - b) < 1e-4f; };
    vrx_colour_matrix(0, 0, 0, m);
    CHECK(near(apply(.2f, .5f, .9f)[0], .2f) && near(apply(.2f, .5f, .9f)[1], .5f) && near(apply(.2f, .5f, .9f)[2], .9f));
    vrx_colour_matrix(0, 1, 0, m);  // contrast: around the middle
    CHECK(near(apply(.5f, .5f, .5f)[0], .5f) && near(apply(.75f, .75f, .75f)[1], 1));
    vrx_colour_matrix(0, 0, -1, m);  // no color
    CHECK(near(apply(1, 0, 0)[0], .299f) && near(apply(1, 0, 0)[2], .299f));
    vrx_colour_matrix(0, 0, 1, m);
    CHECK(near(apply(.4f, .4f, .4f)[2], .4f));
    vrx_colour_matrix(.5f, 0, 0, m);
    CHECK(apply(0, 0, 0)[0] > 0.1f);
    vrx_colour_matrix(9, 9, 9, nullptr);
}

TEST("closing the core mid-work and frequent switching") {
    for (uint32_t i = 0; i < 6; i++) {
        Core c;
        for (uint32_t n = 0; n < i; n++) c.send(open_sim(n % 2));
        std::this_thread::sleep_for(std::chrono::milliseconds(30 * i));
    }
    CHECK(true);
}

namespace {

struct Recording : Core {
    std::string folder;
    explicit Recording(const char *name, uint32_t before_s = 0) {
        const auto path = std::filesystem::temp_directory_path() / ("vrx-core-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())) / name;
        std::filesystem::remove_all(path);
        folder = path.generic_string();
        vrx_command c{};
        c.type = VRX_COMMAND_RECORDING;
        c.recording = {8000, before_s, folder.c_str(), folder.c_str()};
        send(c);
        CHECK(wait([](const vrx_state &s) { return s.encoder != VRX_ENCODER_NONE; }, 15000));  // hardware ones are checked within a second
    }
    ~Recording() {
        vrx_destroy(std::exchange(core, nullptr));  // finish the files first
        std::error_code error;
        std::filesystem::remove_all(std::filesystem::path(folder).parent_path(), error);
    }
    void record(uint32_t on) {
        vrx_command c{};
        c.type = VRX_COMMAND_RECORD, c.record = on;
        send(c);
    }
    vrx_event event(uint32_t type) {
        vrx_event e{};
        e.size = sizeof e;
        for (int i = 0; i < 1000; i++) {
            while (vrx_next_event(core, &e))
                if (e.type == type) return e;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        CHECK(!"the event did not come");
        return e;
    }
    static uintmax_t size(const char *path) {
        std::error_code error;
        const auto bytes = std::filesystem::file_size(std::u8string(path, path + std::strlen(path)), error);
        return error ? 0 : bytes;
    }
};
// While a new source starts, the state still has the old signal
auto fresh(uint32_t source) {
    return [source](const vrx_state &s) { return s.source == source && s.link == VRX_LINK_RUNNING && s.signal && s.fields > 5; };
}
const auto kRecording = [](const vrx_state &s) { return s.recording != 0; };
// A shorter recording may end before a hardware encoder opens: on a busy graphics card that takes over 0.3 s
constexpr std::chrono::milliseconds kSomeVideo{1200};

}  // namespace

TEST("recording: settings out of range are not accepted, does not start without a picture") {
    Core c;
    vrx_command bad{};
    bad.size = sizeof bad, bad.type = VRX_COMMAND_RECORDING;
    for (const vrx_recording r : {vrx_recording{100, 0, "a", "b"}, {8000, 61, "a", "b"}, {8000, 0, nullptr, "b"}, {8000, 0, "a", nullptr}}) {
        bad.recording = r;
        CHECK(vrx_send(c.core, &bad) == VRX_BAD_ARGUMENT);
    }
    Recording r("nothing");
    r.record(1);
    vrx_command shot{};
    shot.type = VRX_COMMAND_SHOT;
    r.send(shot);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    CHECK(!r.state().recording && !std::filesystem::exists(r.folder));
}

TEST("recording and screenshot from start to end, the name has the channel, another channel stops it") {
    Recording c("r8", 5);
    CHECK(c.state().disk_free > 0);
    c.send(open_air(7));
    CHECK(c.wait([](const vrx_state &s) { return s.signal && s.record_ready; }));
    std::this_thread::sleep_for(std::chrono::seconds(1));
    c.record(1);
    CHECK(c.wait([](const vrx_state &s) { return s.recording && s.record_s >= 0.9f; }));
    vrx_command shot{};
    shot.type = VRX_COMMAND_SHOT;
    c.send(shot);
    const vrx_event saved = c.event(VRX_EVENT_SHOT_SAVED);
    CHECK(std::strstr(saved.path, "_R8.png") && c.size(saved.path) > 10000);
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    vrx_command other{};
    other.type = VRX_COMMAND_CHANNEL, other.channel = 0;
    c.send(other);
    const vrx_event video = c.event(VRX_EVENT_VIDEO_SAVED);
    CHECK(video.reason == VRX_STOP_CHANNEL && std::strstr(video.path, "_R8.mp4") && c.size(video.path) > 100000);
    CHECK(!c.state().recording && !c.state().record_ready);  // the buffer from another channel is cleared
}

TEST("the map, closing the source and a standard change stop recording") {
    Recording c("stop");
    c.send(open_air(7));
    CHECK(c.wait(fresh(VRX_SOURCE_AIR)));
    c.record(1);
    CHECK(c.wait(kRecording));
    std::this_thread::sleep_for(kSomeVideo);
    vrx_command map{};
    map.type = VRX_COMMAND_MAP, map.map = 1;
    c.send(map);
    CHECK(c.event(VRX_EVENT_VIDEO_SAVED).reason == VRX_STOP_MAP);

    c.send(open_sim(0));
    CHECK(c.wait(fresh(VRX_SOURCE_SIM)));
    c.record(1);
    CHECK(c.wait(kRecording));
    std::this_thread::sleep_for(kSomeVideo);
    vrx_command pal = open_sim(1);
    pal.type = VRX_COMMAND_SIM;
    c.send(pal);
    CHECK(c.event(VRX_EVENT_VIDEO_SAVED).reason == VRX_STOP_STANDARD);
    CHECK(c.wait([](const vrx_state &s) { return s.signal && !s.recording && s.standard == VRX_STANDARD_PAL; }));

    c.record(1);
    CHECK(c.wait(kRecording));
    std::this_thread::sleep_for(kSomeVideo);
    vrx_command close{};
    close.type = VRX_COMMAND_CLOSE;
    c.send(close);
    CHECK(c.event(VRX_EVENT_VIDEO_SAVED).reason == VRX_STOP_CHANNEL);
}

TEST("a line of the drawing thread gets into the log although no source is open") {
    namespace fs = std::filesystem;
    const fs::path folder = fs::temp_directory_path() / "vrx-core-quiet";
    fs::remove_all(folder);
    const std::string dir = folder.string();
    const vrx_config config{sizeof config, dir.c_str()};
    vrx_core *core = nullptr;
    CHECK(vrx_create(&config, &core) == VRX_OK);
    std::this_thread::sleep_for(std::chrono::milliseconds(300));  // everything has calmed down
    std::thread([] {
        vrx_thread_priority(1);
        vrx_log("qt: the graphics card is lost");
    }).join();
    const auto there = [&] {  // without vrx_log_flush: the process may be killed at any moment
        std::ifstream in(folder / "vrx.log", std::ios::binary);
        return std::string{std::istreambuf_iterator<char>(in), {}}.find("the graphics card is lost\n") != std::string::npos;
    };
    for (int k = 0; k < 750 && !there(); k++) std::this_thread::sleep_for(std::chrono::milliseconds(4));
    CHECK(there());
    vrx_destroy(core);
    std::error_code error;
    fs::remove_all(folder, error);
}

TEST("the log tells about a viewing: readings, a picture, a recording, and nothing gets stuck after it") {
    namespace fs = std::filesystem;
    const fs::path folder = fs::temp_directory_path() / "vrx-core-viewing";
    fs::remove_all(folder);
    const auto log_to = [](const std::string &where) {  // empty: nowhere
#ifdef _WIN32
        _putenv_s("VRX_TEST_LOG", where.c_str());
#else
        where.empty() ? unsetenv("VRX_TEST_LOG") : setenv("VRX_TEST_LOG", where.c_str(), 1);
#endif
    };
    const char *const set = std::getenv("VRX_TEST_LOG");
    const std::string usual = set ? set : "";
    log_to(folder.string());
    const auto text = [&] {
        std::ifstream in(folder / "vrx.log", std::ios::binary);
        return std::string{std::istreambuf_iterator<char>(in), {}};
    };
    {
        Recording c("log", 1);
#ifndef _WIN32
        struct sigaction now{};
        CHECK(sigaction(SIGSEGV, nullptr, &now) == 0 && (now.sa_flags & SA_SIGINFO) && (now.sa_flags & SA_ONSTACK));  // the reason of a crash will be there
#endif
        c.send(open_air(7));
        CHECK(c.wait([](const vrx_state &s) { return s.signal && s.record_ready; }));
        c.record(1);
        CHECK(c.wait(kRecording));
        vrx_command shot{};
        shot.type = VRX_COMMAND_SHOT;
        c.send(shot);
        c.event(VRX_EVENT_SHOT_SAVED);
        std::this_thread::sleep_for(kSomeVideo);
        c.record(0);
        const vrx_event video = c.event(VRX_EVENT_VIDEO_SAVED);
        vrx_command close{};
        close.type = VRX_COMMAND_CLOSE;
        c.send(close);
        CHECK(c.wait([](const vrx_state &one) { return one.source == VRX_SOURCE_NONE; }));
        std::this_thread::sleep_for(std::chrono::milliseconds(270));  // the control thread has just fallen asleep for good
        std::thread([] { vrx_thread_priority(1), vrx_log("qt: last"); }).join();
        for (int k = 0; k < 500 && text().find("qt: last\n") == std::string::npos; k++) std::this_thread::sleep_for(std::chrono::milliseconds(4));
        const std::string all = text();
        CHECK(all.find("  qt: last\n") != std::string::npos);
        const auto line = [&](const std::string &start) {
            const size_t at = all.find(start);
            return at == std::string::npos ? "" : all.substr(at, all.find('\n', at) - at);
        };
        const auto wide = [](const std::string &text, const char *before) {  // the size of the picture comes after this
            const size_t at = text.find(before);
            unsigned width = 0, height = 0;
            return at != std::string::npos && std::sscanf(&text[at + std::strlen(before)], "%ux%u", &width, &height) == 2 && height > 200 && width > height;
        };
        const char *const name = std::strstr(video.path, "VRX_");
        const std::string record = line(std::string("  record: ") + (name ? name : "?") + ", ");
        CHECK(wide(record, " MB, ") && record.ends_with(", stopped by the user"));
        CHECK(wide(line("  shot: VRX_"), ".png, "));
        // The numbers come once a minute, and for the last time when the source closes
        double time = 0, rate = 0, mhz = 0, signal = 0, demod = 0, decode = 0, demod_most = 0, decode_most = 0;
        const std::string perf = line("  perf: "), reception = line("  reception: "), filters = line("  filters: ");
        CHECK(std::sscanf(perf.c_str(), "  perf: %lf s at %lf MS/s, %lf MHz, signal %lf s; load demod %lf %%, decode %lf %%", &time, &rate, &mhz, &signal, &demod, &decode) == 6);
        CHECK(perf.find(", longest ") != std::string::npos && std::sscanf(&perf[perf.find(", longest ")], ", longest %lf and %lf ms; lost ", &demod_most, &decode_most) == 2);
        // Not how well the computer keeps up, only that every number is in its place
        CHECK(time >= 1 && rate >= 20 && rate <= 40 && std::abs(mhz - 5917) < 30 && signal >= 1 && signal <= time && demod > 0 && decode > 0 && demod_most > 0 && decode_most > 0);
        CHECK(perf.find(" fields/s") != std::string::npos);
        double low = 0, middle = 0, high = 0;
        CHECK(std::sscanf(reception.c_str(), "  reception: SNR %lf/%lf/%lf dB", &low, &middle, &high) == 3 && low <= middle && middle <= high && std::abs(middle - 30) < 6);
        CHECK(filters.find("; cost channel ") != std::string::npos || filters.find(" a field; cost") != std::string::npos);
        // The C function for the exits of the app
        std::thread([] {
            vrx_thread_priority(1), vrx_log("qt: flushed");
#ifndef _WIN32
            stack_t stack{};
            CHECK(sigaltstack(nullptr, &stack) == 0 && !(stack.ss_flags & SS_DISABLE));  // a full stack will have a reason too
#endif
        }).join();
        CHECK(vrx_log_flush(5000) == 1 && text().ends_with("  qt: flushed\n"));
    }
    CHECK(text().ends_with("  core: stopped\n"));
    log_to(usual);
    std::error_code error;
    fs::remove_all(folder, error);
}

TEST("U6: the log in one file: versions, readings, state changes, no addresses") {
    namespace fs = std::filesystem;
    const fs::path folder = fs::temp_directory_path() / "vrx-core-log", file = folder / "report.txt";
    fs::remove_all(folder);
    const std::string dir = folder.string(), path = file.string();
    vrx_config config{sizeof config, dir.c_str(), nullptr, nullptr, "VRX 9.8 (fcae7c9)\nSystem: test"};
    vrx_core *core = nullptr;
    CHECK(vrx_create(&config, &core) == VRX_OK);
    vrx_command open{};
    open.size = sizeof open, open.type = VRX_COMMAND_OPEN, open.source = VRX_SOURCE_AIR, open.channel = 7, open.sim.snr_db = 30;
    CHECK(vrx_send(core, &open) == VRX_OK);
    vrx_state s{};
    s.size = sizeof s;
    for (int k = 0; k < 400 && !s.signal; k++) std::this_thread::sleep_for(std::chrono::milliseconds(10)), vrx_get_state(core, &s);
    std::this_thread::sleep_for(std::chrono::milliseconds(400));  // state changes are written 5 times a second
    vrx_log("qt: address 00:e0:4c:81:92:ab\nqt: second line");
    CHECK(vrx_save_log(core, path.c_str(), "VRX 9.9\nSystem: test") == VRX_OK);
    CHECK(vrx_save_log(core, (folder / "none" / "x.txt").string().c_str(), nullptr) == VRX_FAILED);
    CHECK(vrx_save_log(core, nullptr, "") == VRX_BAD_ARGUMENT && vrx_save_log(nullptr, path.c_str(), "") == VRX_BAD_ARGUMENT);
    std::array<vrx_adapter, 4> adapters{};
    adapters[0].size = sizeof adapters[0];
    CHECK(vrx_get_adapters(core, adapters.data(), 4) == 0 && vrx_get_adapters(nullptr, adapters.data(), 4) == 0);
    vrx_destroy(core);

    std::ifstream in(file, std::ios::binary);
    const std::string text{std::istreambuf_iterator<char>(in), {}};
    CHECK(text.starts_with("VRX 9.9\nSystem: test\nperf: ") || text.starts_with("VRX 9.9\nSystem: test\nstutters: "));
    CHECK(text.find("\nstutters: ") < text.find("\nstate: "));
    CHECK(text.find("\nstate: viewing R8, recording off, stream 40 MS/s, rate auto, gain auto\n") < text.find("core: started\n"));  // above the log
    CHECK(text.find("  core: started\n") != std::string::npos && text.find("did not finish") == std::string::npos);
    for (const char *one : {"mode: closed -> viewing R8, source opened\n", "signal: ", "qt: address <hidden>\n", "qt: second line\n"}) CHECK(text.find(one) != std::string::npos);
    CHECK(text.find("81:92") == std::string::npos);
    in.close();
    vrx_log("after the core is closed the log still takes lines");
    // Under a line of dashes what is running is the first thing in the log. Without the caller's words, also from an older one, it is the version of the
    // core, and here a release names its commit too
    const auto first = [](const fs::path &where) {
        std::ifstream log(where / "vrx.log", std::ios::binary);
        std::string line;
        std::getline(log, line);
        CHECK(line == std::string(23, '-'));
        std::getline(log, line);
        return line.substr(std::min<size_t>(line.size(), 25));
    };
    CHECK(first(folder) == "VRX 9.8 (fcae7c9)");
    const std::string version = vrx_version(), number = version.substr(0, version.find(" ("));
    for (const bool older : {false, true}) {
        const fs::path next = folder / (older ? "older" : "none");
        const std::string name = next.string();
        config = {older ? static_cast<uint32_t>(offsetof(vrx_config, log_about)) : static_cast<uint32_t>(sizeof config), name.c_str(), nullptr, nullptr, older ? "not to be read" : nullptr};
        CHECK(vrx_create(&config, &core) == VRX_OK);
        vrx_destroy(core);
        const std::string line = first(next);
        CHECK(line.starts_with("VRX " + number + " (") && line.ends_with(")") && line.size() > number.size() + 7);
    }
    std::error_code error;
    fs::remove_all(folder, error);
}

TEST("the log shows the mode: a scan is not a lost signal, a channel chosen on the map is one change") {
    namespace fs = std::filesystem;
    const fs::path folder = fs::temp_directory_path() / "vrx-core-mode";
    fs::remove_all(folder);
    {
        Core c(folder.string().c_str());
        const auto pause = [] { std::this_thread::sleep_for(std::chrono::milliseconds(400)); };  // states are written 5 times a second
        c.send(open_air(7));
        CHECK(c.wait(kSignal));
        pause();
        vrx_command map{}, channel{}, search{};
        map.type = VRX_COMMAND_MAP, map.map = 1;
        c.send(map);
        CHECK(c.wait([](const vrx_state &s) { return s.scanning == VRX_SCAN_MAP && s.scan_passes >= 1; }, 10000));
        channel.type = VRX_COMMAND_CHANNEL, channel.channel = 3, map.map = 0;
        c.send(channel), c.send(map);  // the app closes the map after the choice
        CHECK(c.wait([](const vrx_state &s) { return !s.scanning && s.signal && s.standard == VRX_STANDARD_PAL; }));
        pause();
        search.type = VRX_COMMAND_SEARCH, search.search = 1;
        c.send(search);
        CHECK(c.wait([](const vrx_state &s) { return s.scanning == VRX_SCAN_SEARCH; }));
        CHECK(c.wait([](const vrx_state &s) { return !s.scanning && s.signal; }, 20000));
        search.search = 0;
        c.send(search);
        pause();
        channel.channel = 0;  // nobody is there
        c.send(channel);
        CHECK(c.wait(kNoSignal));
        pause();
    }
    std::ifstream in(folder / "vrx.log", std::ios::binary);
    const std::string text{std::istreambuf_iterator<char>(in), {}};
    std::string modes, signals, after;  // without the time
    for (size_t at = 0, end; (end = text.find('\n', at)) != std::string::npos; at = end + 1) {
        const std::string line = text.substr(at, end - at) + "\n";
        if (const size_t mode = line.find("  mode: "); mode != std::string::npos) modes += line.substr(mode + 8);
        if (const size_t signal = line.find("  signal: "); signal != std::string::npos) {
            const size_t comma = std::min(line.find(", ", signal), line.size() - 1);
            signals += line.substr(signal + 10, comma - signal - 10) + "\n", after += line.substr(comma);
        }
    }
    CHECK(modes.starts_with("closed -> viewing R8, source opened\nviewing R8 -> map, map opened\nmap -> viewing R4, channel chosen\n"
                            "viewing R4 -> searching (auto search), auto search turned on\n"));
    CHECK(modes.find("\nsearching (auto search) -> viewing ") != std::string::npos && modes.find(", auto search turned off\n") != std::string::npos);
    CHECK(modes.ends_with(" -> viewing R1, channel chosen\nviewing R1 -> closed, source closed\n"));
    CHECK(signals.starts_with("NTSC\nPAL\n") && signals.find("lost\n") == signals.size() - 5);  // the only loss is the real one
    CHECK(after.find(" s after the source opened\n") != std::string::npos && after.find(" s after the scan\n") != std::string::npos);  // how long the picture took
    CHECK(text.find("  scan: ") != std::string::npos);
    std::error_code error;
    fs::remove_all(folder, error);
}

#ifdef __linux__
namespace {
// A switch brings the program down: a process of its own. See the test below
const bool crashed = [] {
    const char *const where = std::getenv("VRX_CRASH_CORE");
    if (!where) return false;
    prctl(PR_SET_DUMPABLE, 0);  // no system report
    Core c(where);
    vrx_command picture{};
    picture.type = VRX_COMMAND_PICTURE, picture.picture.saturation = 0.25f;
    c.send(picture), c.send(open_air(7));
    c.wait(kSignal);
    picture.picture.comb = 1;
    c.send(picture);
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    std::raise(SIGSEGV);
    return true;
}();
}  // namespace

TEST("a crash right after a switch: the log has the line about it") {
    (void)crashed;
    namespace fs = std::filesystem;
    const fs::path folder = fs::temp_directory_path() / "vrx-core-switch";
    setenv("VRX_CRASH_CORE", folder.c_str(), 1);
    const int code = std::system(("exec '" + fs::read_symlink("/proc/self/exe").string() + "'").c_str());
    unsetenv("VRX_CRASH_CORE");
    CHECK(WIFSIGNALED(code) && WTERMSIG(code) == SIGSEGV);
    std::ifstream in(folder / "vrx.log", std::ios::binary);
    const std::string text{std::istreambuf_iterator<char>(in), {}};
    const size_t line = text.find("  pipeline: comb off -> on\n");
    CHECK(line != std::string::npos && line < text.find("  crash: SIGSEGV"));
    std::error_code error;
    fs::remove_all(folder, error);
}

namespace {
// The core that does not start is the first one in its process: there is no thread of the log either. See the test below
const bool alone = [] {
    const char *const where = std::getenv("VRX_NO_THREADS");
    if (!where) return false;
    rlimit none{};
    getrlimit(RLIMIT_NPROC, &none), none.rlim_cur = 0;
    setrlimit(RLIMIT_NPROC, &none);
    const vrx_config config{sizeof config, where, nullptr, nullptr, nullptr};
    vrx_core *core = nullptr;
    std::_Exit(vrx_create(&config, &core) == VRX_FAILED && !core ? 42 : 43);
}();
}  // namespace

TEST("the core does not start: the reason is in the log when vrx_create returns, since the process ends right after") {
    if (geteuid() == 0) return;  // the limit below does not apply to root
    namespace fs = std::filesystem;
    const fs::path folder = fs::temp_directory_path() / "vrx-core-none";
    fs::remove_all(folder);
    const std::string dir = folder.string();
    const vrx_config config{sizeof config, dir.c_str(), nullptr, nullptr, nullptr};
    vrx_core *core = nullptr;
    CHECK(vrx_create(&config, &core) == VRX_OK);  // the thread of the log lives on
    vrx_destroy(core);
    rlimit usual{};
    CHECK(getrlimit(RLIMIT_NPROC, &usual) == 0);
    const rlimit none{0, usual.rlim_max};  // not one more thread
    for (int k = 0; k < 10; k++) {
        CHECK(setrlimit(RLIMIT_NPROC, &none) == 0);
        const vrx_result result = vrx_create(&config, &core);
        std::ifstream in(folder / "vrx.log", std::ios::binary);
        const std::string text{std::istreambuf_iterator<char>(in), {}};
        setrlimit(RLIMIT_NPROC, &usual);
        CHECK(result == VRX_FAILED && !core);
        const size_t at = text.rfind("core: started\n");
        CHECK(at != std::string::npos && text.find("  core: does not start: ", at) != std::string::npos);
    }
    fs::remove_all(folder);
    setenv("VRX_NO_THREADS", dir.c_str(), 1);
    const int code = std::system(("exec '" + fs::read_symlink("/proc/self/exe").string() + "'").c_str());
    unsetenv("VRX_NO_THREADS");
    CHECK(WIFEXITED(code) && WEXITSTATUS(code) == 42);
    std::ifstream in(folder / "vrx.log", std::ios::binary);
    const std::string text{std::istreambuf_iterator<char>(in), {}};
    const size_t started = text.find("  core: started\n"), reason = text.find("  core: does not start: ");
    CHECK(text.find("  VRX ") == 24 + 23 && reason != std::string::npos && started < reason);  // after the line of dashes and the time
    std::error_code error;
    fs::remove_all(folder, error);
}
#endif
