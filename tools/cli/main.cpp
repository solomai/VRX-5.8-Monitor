// SPDX-License-Identifier: GPL-2.0-only
// The core without a window. Uses only vrx/core.h, like the app.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#endif

#include "vrx/core.h"

namespace {

#ifdef VRX_DEV
constexpr bool kSimulator = true;
#define ADAPTER "sim|adapter"
#else
constexpr bool kSimulator = false;
#define ADAPTER "adapter"
#endif

const char *const kUsage =
    "vrx-cli %s\n\n"
#ifdef VRX_DEV
    "  vrx-cli sim  [options]                synthetic transmitter: --pal, --snr dB, --offset MHz, --muted (default NTSC, 30 dB)\n"
#endif
    "  vrx-cli file FILE [options]           IQ recording: .cs16 or .u64 with .json next to it\n"
    "  vrx-cli adapter CHANNEL [options]     RTL8812BU: R1..R8, F, A, B, E, L or a frequency in MHz\n"
    "  vrx-cli scan " ADAPTER " [options]    scan all channels\n"
    "  vrx-cli search " ADAPTER " [options]  look for the strongest transmitter, as on the first run, then auto search\n\n"
    "  --seconds N    how long to run (default 5)\n"
    "  --shot FILE    save the last frame as .bmp\n"
    "  --antenna a|b|ab   a receiver or both combined (default a)\n"
    "  --all          turn on all decoder settings\n"
    "  --loop         play the file in a loop\n"
    "  --rate auto|40|20, --gain dB   adapter: MS/s and manual gain from 0 to 49 (default auto)\n"
    "  --hop CHANNEL  every 3 s switch to another channel and back, show when the picture appears\n"
    "  --check        check the USB port (20 s)\n"
    "  --record PREFIX    write what is received to PREFIX.u64 and .json, 320 MB/s\n"
    "  --video FOLDER     record video from the first picture to the end, --png FOLDER: also a screenshot at the end\n"
    "  --h265, --mbps N, --wide, --before N   recording: codec, quality, 16:9, start after N s with a pre-record\n"
    "  --spectrum FILE    save the graph of the last pass as .csv: MHz, dB\n"
    "  --every N          auto search: scan every N s (default 5)\n"
    "  --go               after the scan switch to the strongest video, show when the picture appears\n"
    "  --log FOLDER       keep a log\n\n"
    "Exit code: 0 there is a video signal, 1 there is none, 2 error.\n";

double cpu_seconds() {
#ifdef _WIN32
    FILETIME created, ended, kernel, user;
    GetProcessTimes(GetCurrentProcess(), &created, &ended, &kernel, &user);
    const auto value = [](FILETIME t) { return (static_cast<double>(t.dwHighDateTime) * 4294967296.0 + t.dwLowDateTime) * 1e-7; };
    return value(kernel) + value(user);
#else
    timespec t{};
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &t);
    return static_cast<double>(t.tv_sec) + static_cast<double>(t.tv_nsec) * 1e-9;
#endif
}

struct Picture {
    uint64_t seen = 0;
    std::vector<uint8_t> pixels;
    vrx_rows rows{sizeof(vrx_rows), 0, 0, 0, 0, 0};

    void update(vrx_core *core) {
        while (vrx_read_rows(core, &seen, pixels.data(), rows.width * 4, &rows) == VRX_ROWS_RESIZED)
            pixels.assign(size_t{rows.width} * rows.height * 4, 0);
    }
    bool save(const std::string &path) const {
        if (pixels.empty()) return false;
        std::vector<uint8_t> file(54 + pixels.size());
        const auto put = [&](size_t at, uint32_t v) { std::memcpy(&file[at], &v, 4); };
        file[0] = 'B', file[1] = 'M';
        put(2, static_cast<uint32_t>(file.size()));
        put(10, 54), put(14, 40), put(18, rows.width);
        put(22, static_cast<uint32_t>(-static_cast<int32_t>(rows.height)));  // rows top to bottom
        file[26] = 1, file[28] = 32;
        for (size_t i = 0; i < pixels.size(); i += 4) {
            file[54 + i] = pixels[i + 2], file[55 + i] = pixels[i + 1], file[56 + i] = pixels[i];
        }
        return static_cast<bool>(std::ofstream(path, std::ios::binary).write(reinterpret_cast<char *>(file.data()), static_cast<std::streamsize>(file.size())));
    }
};

const char *name(uint32_t standard) {
    return standard == VRX_STANDARD_PAL ? "PAL" : standard == VRX_STANDARD_NTSC ? "NTSC" : "–";
}

const char *link_text(const vrx_state &s) {
    switch (s.link) {
    case VRX_LINK_OPENING: return "starting";
    case VRX_LINK_RUNNING: return "receiving";
    case VRX_LINK_RESTARTING: return "restarting";
    case VRX_LINK_ENDED: return "end of file";
    case VRX_LINK_FAILED: break;
    case VRX_LINK_WAITING: break;
    default: return "closed";
    }
    switch (s.error) {
    case VRX_ERROR_FILE_OPEN: return "the file or its .json does not open";
    case VRX_ERROR_FILE_FORMAT: return "unknown recording format";
    case VRX_ERROR_NO_ADAPTER: return "RTL8812BU adapter is not connected";
    case VRX_ERROR_NO_DRIVER: return "the adapter is there, but without the WinUSB driver";
    case VRX_ERROR_NO_ACCESS: return "no permission for the adapter";
    case VRX_ERROR_BUSY: return "the adapter is busy with another program";
    case VRX_ERROR_USB2: return "the adapter stayed on USB 2, a USB 3 port is needed";
    case VRX_ERROR_ADAPTER: return "the adapter does not start";
    default: return "internal source error";
    }
}

struct Close {
    void operator()(vrx_core *core) const { vrx_destroy(core); }
};
using Core = std::unique_ptr<vrx_core, Close>;

std::vector<vrx_channel> channels(vrx_core *core) {
    std::vector<vrx_channel> all(VRX_CHANNELS);
    all[0].size = sizeof all[0];
    all.resize(vrx_get_channels(core, all.data(), VRX_CHANNELS));
    return all;
}

// A channel (R8) or a frequency in MHz. 0: not parsed.
double frequency(vrx_core *core, const char *text) {
    for (const vrx_channel &c : channels(core))
        if (!std::strcmp(c.name, text)) return c.mhz * 1e6;
    return std::atof(text) * 1e6;
}

const char *mark(uint32_t state) {
    switch (state) {
    case VRX_CHANNEL_QUIET: return "·";
    case VRX_CHANNEL_VIDEO: return "VIDEO";
    case VRX_CHANNEL_NEAR: return "near";
    case VRX_CHANNEL_DIGITAL: return "DIGITAL";
    case VRX_CHANNEL_DIGITAL_NEAR: return "digital";
    case VRX_CHANNEL_WIFI: return "Wi-Fi";
    default: return "?";
    }
}

// After each pass: what is heard. At the end the channel map.
int scan(vrx_core *core, double seconds, const std::string &spectrum, bool go) {
    using Clock = std::chrono::steady_clock;
    const auto begin = Clock::now();
    const auto passed = [&] { return std::chrono::duration<double>(Clock::now() - begin).count(); };
    vrx_command map{};
    map.size = sizeof map, map.type = VRX_COMMAND_MAP, map.map = 1;
    vrx_send(core, &map);
    vrx_state state{};
    state.size = sizeof state;
    uint32_t passes = 0, link = VRX_LINK_CLOSED;
    double at = 0;
    bool started = false, video = false;
    int32_t best = -1;
    while (passed() < seconds) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        vrx_get_state(core, &state);
        if (state.link != link) std::printf("%5.1f  %s\n", passed(), link_text(state)), link = state.link;
        if (state.link == VRX_LINK_FAILED) return 2;
        if (!started && state.scan_steps > 0) started = true, at = passed();
        if (state.scan_passes == passes) continue;
        passes = state.scan_passes;
        const double now = passed();
        std::printf("%5.1f  pass %u: %.2f s, %.1f dB, lost %llu, restarts %u\n", now, passes, now - at, static_cast<double>(state.gain_db), static_cast<unsigned long long>(state.banks_lost), state.restarts);
        at = now;
        std::vector<vrx_signal> signals(64);
        signals[0].size = sizeof signals[0];
        signals.resize(vrx_get_signals(core, signals.data(), 64));
        const auto all = channels(core);
        video = false, best = -1;
        for (const vrx_signal &s : signals) {
            if (best < 0 && s.kind == VRX_CHANNEL_VIDEO) best = s.channel;
            std::printf("         %-7s %7.1f MHz ±%-4.1f %5.1f dB  %s\n", mark(s.kind), static_cast<double>(s.mhz), static_cast<double>(s.half_mhz), static_cast<double>(s.level_db), s.channel >= 0 ? all[static_cast<size_t>(s.channel)].name : "");
            video |= s.kind == VRX_CHANNEL_VIDEO;
        }
        std::fflush(stdout);
    }
    const auto all = channels(core);
    for (size_t k = 0; k < all.size(); k++) {
        std::printf("%s %u %s", all[k].name, all[k].mhz, mark(all[k].state));
        if (all[k].state > VRX_CHANNEL_QUIET) std::printf(" %.0f", static_cast<double>(all[k].level_db));
        std::printf(k % 8 == 7 ? "\n" : "\t");
    }
    if (!spectrum.empty()) {
        std::vector<float> db(VRX_SPECTRUM_POINTS);
        vrx_get_spectrum(core, db.data(), VRX_SPECTRUM_POINTS);
        std::ofstream file(spectrum);
        for (size_t k = 0; k < db.size(); k++) file << VRX_SPECTRUM_LOW_MHZ + VRX_SPECTRUM_STEP_MHZ * static_cast<double>(k) << ',' << db[k] << '\n';
        if (!file) return 2;
    }
    if (go && best >= 0) {  // like choosing a channel on the map, in the middle of a pass
        vrx_command c{};
        c.size = sizeof c, c.type = VRX_COMMAND_CHANNEL, c.channel = best;
        const double from = passed();
        vrx_send(core, &c);
        do {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
            vrx_get_state(core, &state);
        } while (passed() < from + 3 && (state.scanning || !state.signal || state.centre_hz != all[static_cast<size_t>(best)].mhz * 1e6));
        if (state.signal) std::printf("%s: picture after %.2f s\n", all[static_cast<size_t>(best)].name, passed() - from);
        else std::printf("%s: no picture\n", all[static_cast<size_t>(best)].name);
    }
    if (state.link == VRX_LINK_WAITING) return std::fprintf(stderr, "%s\n", link_text(state)), 2;
    return video ? 0 : 1;
}

// Every change with its time: scan, channel, picture. Shows how long the picture stands still during auto search.
int search(vrx_core *core, double seconds, uint32_t every) {
    using Clock = std::chrono::steady_clock;
    const auto begin = Clock::now();
    const auto passed = [&] { return std::chrono::duration<double>(Clock::now() - begin).count(); };
    const auto all = channels(core);
    vrx_state state{};
    state.size = sizeof state;
    uint32_t link = VRX_LINK_CLOSED, scanning = VRX_SCAN_NONE, weak = 0;
    double lost_at = 0, worst = 0;
    bool signal = false, asked = false;
    while (passed() < seconds) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        vrx_get_state(core, &state);
        const double now = passed();
        const char *const name = state.channel >= 0 ? all[static_cast<size_t>(state.channel)].name : "–";
        if (state.link != link) std::printf("%6.2f  %s\n", now, link_text(state)), link = state.link, lost_at = now;
        if (state.link == VRX_LINK_FAILED) return 2;
        vrx_event event{};
        event.size = sizeof event;
        while (vrx_next_event(core, &event))
            if (event.type == VRX_EVENT_STRONGER) std::printf("%6.2f  %s: stronger signal\n", now, all[static_cast<size_t>(event.channel)].name);
        if (state.scanning != scanning) {
            scanning = state.scanning;
            if (scanning && signal) lost_at = now, signal = false;
            std::printf("%6.2f  %s, channel %s\n", now, scanning ? "scanning" : "viewing", name);
        }
        // Old lines still count as a picture for a moment, so on a new channel we wait for its frequency
        const bool shown = !scanning && state.signal && state.channel >= 0 && state.centre_hz == all[static_cast<size_t>(state.channel)].mhz * 1e6;
        if (shown != signal && !scanning) {
            signal = shown;
            if (signal) std::printf("%6.2f  %s: picture, %.0f dB, after %.2f s without it\n", now, name, static_cast<double>(state.snr_db), now - lost_at), worst = std::max(worst, now - lost_at);
            else std::printf("%6.2f  %s: picture lost\n", now, name), lost_at = now;
        }
        if ((state.weak != 0) != (weak != 0)) std::printf("%6.2f  %s, %.0f dB\n", now, state.weak ? "weak reception" : "reception no longer weak", static_cast<double>(state.snr_db));
        weak = state.weak;
        if (signal && !asked) {  // the first search is over: now the mode
            asked = true;
            vrx_command c{};
            c.size = sizeof c, c.type = VRX_COMMAND_INTERVAL, c.interval_s = every;
            vrx_send(core, &c);
            c.type = VRX_COMMAND_SEARCH, c.search = 1;
            vrx_send(core, &c);
        }
        std::fflush(stdout);
    }
    std::printf("Longest without a picture: %.2f s\n", worst);
    if (state.link == VRX_LINK_WAITING) return std::fprintf(stderr, "%s\n", link_text(state)), 2;
    return asked ? 0 : 1;
}

// File events. Returns how many there were.
int print_files(vrx_core *core, double at) {
    vrx_event event{};
    event.size = sizeof event;
    int count = 0;
    while (vrx_next_event(core, &event)) {
        constexpr const char *kReasons[] = {"command", "map", "another channel", "standard changed", "no signal", "no space", "error"};
        if (event.type < VRX_EVENT_VIDEO_SAVED) continue;
        const bool video = event.type <= VRX_EVENT_VIDEO_FAILED, saved = event.type == VRX_EVENT_VIDEO_SAVED || event.type == VRX_EVENT_SHOT_SAVED;
        std::printf("%5.1f  %s %s", at, video ? "video" : "screenshot", saved ? "saved: " : "not saved");
        std::printf("%s%s%s%s\n", event.path, video ? " (" : "", video ? kReasons[event.reason] : "", video ? ")" : "");
        count++;
    }
    return count;
}

}  // namespace

int main(int argc, char **argv) {
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
#endif
#if defined(__x86_64__)
    if (!__builtin_cpu_supports("avx2") || !__builtin_cpu_supports("fma")) {
        std::fprintf(stderr, "A processor with AVX2 is required\n");
        return 2;
    }
#endif
    vrx_command open{};
    open.size = sizeof open;
    open.type = VRX_COMMAND_OPEN;
    open.sim.snr_db = 30;
    vrx_command picture{};
    picture.size = sizeof picture;
    picture.type = VRX_COMMAND_PICTURE;
    double seconds = 5;
    std::string shot, record, spectrum;
    double hop_hz = 0;
    std::string video, png;
    vrx_recording recording{VRX_CODEC_H264, 8000, 0, nullptr, nullptr};
    bool check = false, scanning = false, searching = false, go = false;
    uint32_t every = 5;
    vrx_config config{sizeof config, nullptr, nullptr, nullptr};
    for (int k = 1; k + 1 < argc; k++)  // the log starts together with the core
        if (!std::strcmp(argv[k], "--log")) config.log_dir = argv[k + 1];
    vrx_core *created = nullptr;
    if (vrx_create(&config, &created) != VRX_OK) {
        std::fprintf(stderr, "The core did not start\n");
        return 2;
    }
    Core owner(created);
    vrx_core *const core = created;

    int i = 1;
    const auto air = [&](int k) { return kSimulator && !std::strcmp(argv[k], "sim"); };
    if (argc > i && air(i)) {
        open.source = VRX_SOURCE_SIM, i++;
    } else if (argc > i + 1 && !std::strcmp(argv[i], "file")) {
        open.source = VRX_SOURCE_FILE, open.path = argv[i + 1], i += 2;
    } else if (argc > i + 1 && !std::strcmp(argv[i], "adapter")) {
        open.source = VRX_SOURCE_ADAPTER, open.radio.freq_hz = frequency(core, argv[i + 1]), i += 2;
        if (open.radio.freq_hz < 5e9 || open.radio.freq_hz > 6.1e9) {
            std::fprintf(stderr, "Unknown channel %s\n", argv[i - 1]);
            return 2;
        }
    } else if (argc > i + 1 && (!std::strcmp(argv[i], "scan") || !std::strcmp(argv[i], "search")) && (air(i + 1) || !std::strcmp(argv[i + 1], "adapter"))) {
        scanning = !std::strcmp(argv[i], "scan"), searching = !scanning;
        open.source = air(i + 1) ? VRX_SOURCE_AIR : VRX_SOURCE_ADAPTER, open.channel = scanning ? 7 : -1, i += 2;
    } else {
        std::printf(kUsage, vrx_version());
        return 2;
    }
    for (; i < argc; i++) {
        const std::string key = argv[i];
        const char *value = i + 1 < argc ? argv[i + 1] : "";
        if (key == "--seconds") seconds = std::atof(value), i++;
        else if (key == "--shot") shot = value, i++;
        else if (kSimulator && key == "--snr") open.sim.snr_db = std::atof(value), i++;
        else if (kSimulator && key == "--offset") open.sim.offset_hz = std::atof(value) * 1e6, i++;
        else if (kSimulator && key == "--pal") open.sim.pal = 1;
        else if (kSimulator && key == "--muted") open.sim.muted = 1;
        else if (key == "--loop") open.loop = 1;
        else if (key == "--rate") open.radio.rate = !std::strcmp(value, "40") ? VRX_RATE_40 : !std::strcmp(value, "20") ? VRX_RATE_20 : VRX_RATE_AUTO, i++;
        else if (key == "--gain") open.radio.manual_gain = 1, open.radio.gain_db = std::atof(value), i++;
        else if (key == "--hop") hop_hz = frequency(core, value), i++;
        else if (key == "--check") check = true;
        else if (key == "--record") record = value, i++;
        else if (key == "--video") video = value, i++;
        else if (key == "--png") png = value, i++;
        else if (key == "--h265") recording.codec = VRX_CODEC_H265;
        else if (key == "--mbps") recording.kbps = static_cast<uint32_t>(std::atof(value) * 1000), i++;
        else if (key == "--before") recording.before_s = static_cast<uint32_t>(std::atoi(value)), i++;
        else if (key == "--wide") picture.picture.wide = 1;
        else if (key == "--spectrum") spectrum = value, i++;
        else if (key == "--go") go = true;
        else if (key == "--log") i++;
        else if (key == "--every") every = static_cast<uint32_t>(std::max(1, std::atoi(value))), i++;
        else if (key == "--antenna")
            picture.picture.antenna = !std::strcmp(value, "ab") ? VRX_ANTENNA_COMBINED : !std::strcmp(value, "b") ? VRX_ANTENNA_B : VRX_ANTENNA_A, i++;
        else if (key == "--all")
            picture.picture.comb = picture.picture.smooth_lines = picture.picture.hold_torn = picture.picture.auto_levels = picture.picture.noise_filter = picture.picture.weak_signal = picture.picture.sparkles = 1;
        else {
            std::fprintf(stderr, "Unknown option %s\n", key.c_str());
            return 2;
        }
    }

    const bool files = !video.empty() || !png.empty();
    if (files) {
        vrx_command c{};
        recording.video_dir = video.c_str(), recording.shot_dir = png.c_str();
        c.size = sizeof c, c.type = VRX_COMMAND_RECORDING, c.recording = recording;
        if (vrx_send(core, &c) != VRX_OK) {
            std::fprintf(stderr, "Quality from 0.5 to 50 Mb/s, pre-record up to 60 s\n");
            return 2;
        }
        vrx_state s{};
        s.size = sizeof s;
        do std::this_thread::sleep_for(std::chrono::milliseconds(10)), vrx_get_state(core, &s);
        while (!video.empty() && s.encoder == VRX_ENCODER_NONE);
        constexpr const char *kEncoders[] = {"none", "software", "NVENC", "QSV", "AMF", "VAAPI"};
        if (!video.empty()) std::printf("Encoder: %s, free space for %.1f h\n", kEncoders[s.encoder], static_cast<double>(s.disk_left_s) / 3600);
    }
    if (vrx_send(core, &picture) != VRX_OK || vrx_send(core, &open) != VRX_OK) {
        std::fprintf(stderr, "Frequency or gain out of range\n");
        return 2;
    }
    if (scanning) return scan(core, seconds, spectrum, go);
    if (searching) return search(core, seconds, every);
    const bool adapter = open.source == VRX_SOURCE_ADAPTER;
    std::printf("    s  signal fields/s  sync SNR  age, ms (max)   lost: source/demod/decode        CPU, cores%s\n",
                adapter ? "           MS/s  dB over noise        gain      restarts" : "");
    using Clock = std::chrono::steady_clock;
    const auto begin = Clock::now();
    Picture last;
    vrx_state state{};
    state.size = sizeof state;
    double cpu = cpu_seconds(), cpu_at = 0, cpu_first = 0, first_at = 0;
    uint32_t link = VRX_LINK_CLOSED, error = VRX_ERROR_NONE, usb = VRX_USB_UNKNOWN;
    vrx_command radio = open;
    radio.type = VRX_COMMAND_RADIO;
    const double home_hz = open.radio.freq_hz;
    double hop_at = 0, tuned_fields = -1;
    bool hopping = false, hop_ready = false;
    for (int shown = 1; seconds > 0;) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        last.update(core);
        vrx_get_state(core, &state);
        const double passed = std::chrono::duration<double>(Clock::now() - begin).count();
        if (adapter && (state.link != link || state.error != error)) {
            link = state.link, error = state.error;
            std::printf("%5.1f  %s\n", passed, link_text(state));
            std::fflush(stdout);
        }
        if (state.link == VRX_LINK_RUNNING && state.banks > 0) {
            vrx_command c{};
            c.size = sizeof c;
            if (check) c.type = VRX_COMMAND_USB_CHECK, vrx_send(core, &c), check = false;
            if (!record.empty()) c.type = VRX_COMMAND_RECORD_IQ, c.path = record.c_str(), vrx_send(core, &c), record.clear();
        }
        if (!video.empty() && state.signal && passed >= recording.before_s) {
            vrx_command c{};
            c.size = sizeof c, c.type = VRX_COMMAND_RECORD, c.record = 1, vrx_send(core, &c), video.clear();
            std::printf("%5.1f  recording\n", passed);
        }
        print_files(core, passed);
        if (state.usb != usb) {
            usb = state.usb;
            if (usb >= VRX_USB_GOOD)
                std::printf("%5.1f  USB port: %s, lost %.2f %%\n", passed, usb == VRX_USB_GOOD ? "good" : usb == VRX_USB_FAIR ? "small losses" : "does not hold 40 MS/s", static_cast<double>(state.usb_loss) * 100);
        }
        if (hop_hz > 0 && state.link == VRX_LINK_RUNNING) {
            if (hopping && state.centre_hz == radio.radio.freq_hz) {
                if (tuned_fields < 0) tuned_fields = static_cast<double>(state.fields);
                if (state.signal && static_cast<double>(state.fields) >= tuned_fields + 2) {
                    std::printf("%5.1f  %.0f MHz: picture after %.2f s\n", passed, state.centre_hz / 1e6, passed - hop_at);
                    hopping = false;
                }
            }
            if (!hop_ready) hop_ready = true, hop_at = passed;
            if (passed - hop_at >= 3) {
                if (hopping) std::printf("%5.1f  %.0f MHz: no picture\n", passed, radio.radio.freq_hz / 1e6);
                radio.radio.freq_hz = radio.radio.freq_hz == home_hz ? hop_hz : home_hz;
                vrx_send(core, &radio);
                hopping = true, hop_at = passed, tuned_fields = -1;
            }
        }
        const bool over = passed >= seconds || state.link == VRX_LINK_FAILED || state.link == VRX_LINK_ENDED;
        if (passed >= shown || over) {
            const double now = cpu_seconds();
            std::printf("%5.1f  %-6s %8.1f %9.1f  %7.2f (%.1f) %14llu/%llu/%llu %26.2f", passed, name(state.standard), state.field_rate,
                        state.sync_snr, state.age_ms, state.age_max_ms, static_cast<unsigned long long>(state.banks_lost),
                        static_cast<unsigned long long>(state.demod_lost), static_cast<unsigned long long>(state.decode_lost),
                        (now - cpu) / (passed - cpu_at));
            if (adapter) std::printf(" %14.0f %14.1f %11.1f %13u", state.sample_rate / 1e6, static_cast<double>(state.snr_db), static_cast<double>(state.gain_db), state.restarts);
            std::printf("\n");
            std::fflush(stdout);
            if (shown == 1) cpu_first = now, first_at = passed;
            cpu = now, cpu_at = passed, shown++;
        }
        if (over) break;
    }
    if (cpu_at > first_at + 0.5)  // the first second goes to preparing the simulator
        std::printf("Average load: %.2f cores\n", (cpu - cpu_first) / (cpu_at - first_at));
    if (files) {
        if (state.record_lost) std::printf("Frames missing from the recording: %llu\n", static_cast<unsigned long long>(state.record_lost));
        vrx_command c{};
        c.size = sizeof c;
        if (!png.empty()) c.type = VRX_COMMAND_SHOT, vrx_send(core, &c);
        if (state.recording) c.type = VRX_COMMAND_RECORD, vrx_send(core, &c);
        int left = !png.empty() + (state.recording != 0);
        for (int k = 0; k < 500 && left > 0; k++) std::this_thread::sleep_for(std::chrono::milliseconds(10)), left -= print_files(core, seconds);
    }
    const bool failed = state.link == VRX_LINK_FAILED;
    if (failed || state.link == VRX_LINK_WAITING) {
        std::fprintf(stderr, "%s\n", link_text(state));
        return 2;
    }
    if (!shot.empty() && !last.save(shot)) {
        std::fprintf(stderr, "Frame not saved: %s\n", shot.c_str());
        return 2;
    }
    return state.signal ? 0 : 1;
}
