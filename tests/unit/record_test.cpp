// SPDX-License-Identifier: GPL-2.0-only
// Recording: colors and proportions in the files, pre-record, pauses, splitting, a slow disk, a crash. The encoder and the
// file are substitutes here, and real in the last cases: the MP4 contents are read by our own parser, without FFmpeg.
#include <zlib.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <utility>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <sys/stat.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

#include "check.h"
#include "platform/files.h"
#include "record/recorder.h"
#include "test_log.h"

using namespace std::chrono_literals;
using namespace vrx;
namespace fs = std::filesystem;

namespace {

std::string folder(const char *name) {
    const fs::path path = fs::temp_directory_path() / "vrx-record-test" / std::u8string(reinterpret_cast<const char8_t *>(name));
    fs::remove_all(path);
    const std::u8string text = path.generic_u8string();
    return {text.begin(), text.end()};
}
fs::path file(const std::string &path) { return std::u8string(path.begin(), path.end()); }

std::shared_ptr<Frame> picture(bool pal, Time captured, int shade = 0) {
    auto f = std::make_shared<Frame>();
    f->width = 720, f->height = pal ? 576 : 484, f->pal = pal, f->freq_hz = 5917e6, f->captured = captured;
    f->pixels.resize(size_t{f->width} * f->height * 4);
    for (uint32_t y = 0; y < f->height; y++)
        for (uint32_t x = 0; x < f->width; x++) {
            uint8_t *const p = &f->pixels[(size_t{y} * f->width + x) * 4];
            p[0] = static_cast<uint8_t>(x + static_cast<uint32_t>(shade)), p[1] = static_cast<uint8_t>(y), p[2] = static_cast<uint8_t>((x ^ y) + static_cast<uint32_t>(shade) * 3), p[3] = 255;
        }
    return f;
}

template <class Done>
bool until(Done done, Clock::duration most = 10s) {
    const Time from = Clock::now();
    while (Clock::now() < from + most) {
        if (done()) return true;
        // On Windows the shortest sleep takes ~15 ms, while a frame is encoded in microseconds
        if (Clock::now() < from + 5ms) std::this_thread::yield();
        else std::this_thread::sleep_for(1ms);
    }
    return done();
}

// What the substitute encoder and file saw
struct Bench {
    struct Part {
        std::string path;
        std::vector<int64_t> times;
        std::vector<uint32_t> shown;  // frame numbers
        uint32_t height = 0;
        bool wide = false, closed = false;
    };
    std::mutex mutex;
    std::vector<Part> parts;
    std::atomic<int> coded{0}, opened{0};
    std::atomic<bool> disk_stuck{false}, disk_waits{false}, disk_fails{false}, coder_stuck{false}, coder_shut{false}, coder_waits{false};
    std::atomic<int> coder_dies_at{-1}, coder_may{std::numeric_limits<int>::max()};
    std::atomic<bool> only_nvenc{false};  // like a phone: there is no fallback encoder
    std::atomic<uint64_t> free{uint64_t{500} << 30};
    std::map<vrx_encoder, bool> works{{VRX_ENCODER_NVENC, true}, {VRX_ENCODER_SOFTWARE, true}};
    size_t packet_bytes = 100;
    std::vector<Recorder::Told> told;

    struct Coder : Encoder {
        Coder(Bench &b, const Job &j, vrx_encoder k) : bench(b), kind(k), stream(std::make_shared<Stream>(Stream{j.width, j.height, j.pal, {static_cast<uint8_t>(k)}})) {}
        bool push(const Frame &frame, const ColourMatrix &, int64_t time, bool key, std::vector<Packet> &out) override {
            const bool trial = frame.freq_hz == 0;
            while (bench.coder_stuck || (!trial && bench.coded >= bench.coder_may)) std::this_thread::sleep_for(1ms);
            if (!trial && kind == VRX_ENCODER_NVENC && bench.coder_dies_at >= 0 && bench.coded >= bench.coder_dies_at) return false;
            Packet p{stream, std::vector<uint8_t>(bench.packet_bytes), time, key || count % 50 == 0};
            if (key) count = 0;
            count++;
            const uint32_t number = frame.pixels.size() >= 4 ? frame.pixels[0] | frame.pixels[1] << 8 | frame.pixels[2] << 16 : 0;
            std::memcpy(p.data.data(), &number, 4);
            out.push_back(std::move(p));
            given = !trial;
            return true;
        }
        void drain(std::vector<Packet> &) override {}
        // The recorder asks this when the packet is already with it. Counting in push is too early: the test would press "stop" before the last frame
        bool holds() const override {
            if (std::exchange(given, false)) bench.coded++;
            return false;
        }
        Bench &bench;
        mutable bool given = false;
        vrx_encoder kind;
        std::shared_ptr<const Stream> stream;
        int count = 0;
    };
    struct Tape : Movie {
        Tape(Bench &b, size_t i) : bench(b), index(i) {}
        bool write(const Packet &p, int64_t time) override {
            while (bench.disk_stuck) bench.disk_waits = true, std::this_thread::sleep_for(1ms);
            if (bench.disk_fails) return false;
            std::lock_guard lock(bench.mutex);
            uint32_t number = 0;
            std::memcpy(&number, p.data.data(), 4);
            bench.parts[index].times.push_back(time), bench.parts[index].shown.push_back(number);
            size += static_cast<int64_t>(p.data.size());
            return true;
        }
        bool close() override {
            while (bench.disk_stuck) std::this_thread::sleep_for(1ms);
            std::lock_guard lock(bench.mutex);
            return bench.parts[index].closed = true;
        }
        int64_t bytes() const override { return size; }
        Bench &bench;
        size_t index;
        int64_t size = 0;
    };

    RecordParts make(int64_t most = 4'000'000'000) {
        return {.encoders = [this] { return only_nvenc ? std::vector{VRX_ENCODER_NVENC} : std::vector{VRX_ENCODER_NVENC, VRX_ENCODER_SOFTWARE}; },
                .encoder = [this](vrx_encoder kind, const Encoder::Job &job) -> std::unique_ptr<Encoder> {
                    opened++;
                    while (coder_shut) coder_waits = true, std::this_thread::sleep_for(1ms);
                    return works[kind] ? std::make_unique<Coder>(*this, job, kind) : nullptr;
                },
                .movie = [this](const std::string &path, const Stream &stream, bool wide) {
                    std::lock_guard lock(mutex);
                    parts.push_back({.path = path, .height = stream.height, .wide = wide});
                    std::ofstream(file(path)) << "x";  // so that the next name is different
                    return std::make_unique<Tape>(*this, parts.size() - 1);
                },
                .free_bytes = [this](const std::string &) { return std::optional<uint64_t>(free.load()); },
                .most_bytes = most};
    }
};

// A recorder and frames with an even step: their time is their own, so hours pass in seconds
struct Desk {
    Bench bench;
    std::string at;
    std::unique_ptr<Recorder> recorder;
    Time now = Clock::now() - 1h;
    uint32_t number = 0;
    int sent = 0;
    bool pal = true;
    double freq_hz = 5917e6;

    explicit Desk(const char *name, int before_s = 0, int64_t most = 4'000'000'000) : at(folder(name)) {
        recorder = std::make_unique<Recorder>([this](Recorder::Told t) {
            std::lock_guard lock(bench.mutex);
            bench.told.push_back(std::move(t));
        }, bench.make(most));
        set(before_s);
    }
    void set(int before_s) {
        recorder->set(RecordSettings{8000, before_s, at + "/video", at + "/photo"});
        until([&] { return recorder->status().encoder != VRX_ENCODER_NONE; });
    }
    void frame(bool counted = true) {
        auto f = std::make_shared<Frame>();
        f->width = 720, f->height = pal ? 576 : 484, f->pal = pal, f->freq_hz = freq_hz, f->captured = now;
        number++;
        f->pixels = {static_cast<uint8_t>(number), static_cast<uint8_t>(number >> 8), static_cast<uint8_t>(number >> 16), 0};
        const int coded = bench.coded;
        recorder->frame(std::move(f));
        if (counted) until([&] { return bench.coded > coded; }, 2s);
        now += 20ms;
    }
    void frames(int n) {
        while (n-- > 0) frame();
    }
    void skip(int n) {  // frames nobody needs: the encoder is off
        while (n-- > 0) frame(false);
    }
    // A command comes in real time, while frames have their own: shift them so that the last one was just now
    void live() { now = Clock::now(); }
    Recorder::Told stop(vrx_stop reason = VRX_STOP_USER) {
        recorder->stop(reason);
        return wait_told(1);
    }
    Recorder::Told wait_told(size_t n) {
        until([&] {
            std::lock_guard lock(bench.mutex);
            return bench.told.size() >= n;
        });
        std::lock_guard lock(bench.mutex);
        CHECK(bench.told.size() == n);
        return bench.told.empty() ? Recorder::Told{} : bench.told.back();
    }
    const Bench::Part &part(size_t k = 0) {
        static const Bench::Part none;
        CHECK(k < bench.parts.size());
        return k < bench.parts.size() ? bench.parts[k] : none;
    }
};

double seconds(int64_t t) { return static_cast<double>(t) / kTicks; }
bool near(double a, double b, double most) { return std::fabs(a - b) <= most; }

// ---- MP4 parsing

struct Mp4File {
    struct Box {
        std::string type;
        size_t from, to;
    };
    std::vector<uint8_t> d;
    explicit Mp4File(const std::string &path) {
        std::ifstream in(file(path), std::ios::binary);
        d.assign(std::istreambuf_iterator<char>(in), {});
    }
    uint64_t number(size_t at, int bytes) const {
        uint64_t v = 0;
        for (int k = 0; k < bytes; k++) v = v << 8 | (at + static_cast<size_t>(k) < d.size() ? d[at + static_cast<size_t>(k)] : 0);
        return v;
    }
    uint32_t u32(size_t at) const { return static_cast<uint32_t>(number(at, 4)); }
    std::vector<Box> boxes(size_t from, size_t to) const {
        std::vector<Box> all;
        while (from + 8 <= to) {
            uint64_t size = u32(from);
            size_t head = 8;
            if (size == 1) size = number(from + 8, 8), head = 16;
            if (size == 0) size = to - from;
            if (size < head) break;
            all.push_back({std::string(d.begin() + static_cast<ptrdiff_t>(from) + 4, d.begin() + static_cast<ptrdiff_t>(from) + 8), from + head, static_cast<size_t>(std::min<uint64_t>(to, from + size))});
            if (from + size > to) all.back().type += " truncated";
            from += size;
        }
        return all;
    }
    std::vector<Box> top() const { return boxes(0, d.size()); }
    size_t count(const char *type) const {
        const auto all = top();
        return static_cast<size_t>(std::count_if(all.begin(), all.end(), [&](const Box &b) { return b.type == type; }));
    }
    // "moov/trak/mdia": the first such one
    Box find(const std::string &path) const {
        Box at{"", 0, d.size()};
        for (size_t from = 0; from <= path.size();) {
            const size_t end = std::min(path.find('/', from), path.size());
            const auto inside = boxes(at.from, at.to);
            const auto it = std::find_if(inside.begin(), inside.end(), [&](const Box &b) { return b.type == path.substr(from, end - from); });
            if (it == inside.end()) return {};
            at = *it, from = end + 1;
        }
        return at;
    }
    Box table(const char *name) const { return find(std::string("moov/trak/mdia/minf/stbl/") + name); }
    // Creation date, seconds since 1970. 0: there is none
    int64_t made() const {
        const Box b = find("moov/mvhd");
        const uint64_t since_1904 = !b.to ? 0 : number(b.from, 1) == 0 ? number(b.from + 4, 4) : number(b.from + 4, 8);
        return since_1904 ? static_cast<int64_t>(since_1904) - 2082844800 : 0;
    }
    std::string codec() const {
        const Box b = table("stsd");
        return b.to ? std::string(d.begin() + static_cast<ptrdiff_t>(b.from) + 12, d.begin() + static_cast<ptrdiff_t>(b.from) + 16) : "";
    }
    Ratio shape() const {
        const Box b = table("stsd");
        for (const Box &inside : boxes(b.from + 8 + 8 + 78, b.to))
            if (inside.type == "pasp") return {static_cast<int>(u32(inside.from)), static_cast<int>(u32(inside.from + 4))};
        return {0, 0};
    }
    std::vector<uint32_t> durations() const {
        const Box b = table("stts");
        std::vector<uint32_t> all;
        for (uint32_t k = 0; b.to && k < u32(b.from + 4); k++) all.insert(all.end(), u32(b.from + 8 + k * 8), u32(b.from + 12 + k * 8));
        return all;
    }
    std::vector<uint32_t> keys() const {
        const Box b = table("stss");
        std::vector<uint32_t> all;
        for (uint32_t k = 0; b.to && k < u32(b.from + 4); k++) all.push_back(u32(b.from + 8 + k * 4));
        return all;
    }
    uint32_t samples() const { return table("stsz").to ? u32(table("stsz").from + 8) : 0; }
    // Frames in whole fragments: this is what a player shows after a crash
    uint32_t fragment_samples() const {
        uint32_t all = 0;
        const auto boxes_ = top();
        for (size_t k = 0; k + 1 < boxes_.size(); k++) {
            if (boxes_[k].type != "moof" || boxes_[k + 1].type != "mdat") continue;
            for (const Box &traf : boxes(boxes_[k].from, boxes_[k].to))
                if (traf.type == "traf")
                    for (const Box &trun : boxes(traf.from, traf.to))
                        if (trun.type == "trun") all += u32(trun.from + 4);
        }
        return all;
    }
};

struct Pixels {
    uint32_t width = 0, height = 0;
    std::vector<uint8_t> rgb;
};
Pixels read_png(const std::string &path) {
    const Mp4File f(path);  // also large numbers one after another
    Pixels out;
    std::vector<uint8_t> packed;
    if (f.d.size() < 8 || std::memcmp(f.d.data(), "\x89PNG\r\n\x1a\n", 8) != 0) return out;
    for (size_t at = 8; at + 12 <= f.d.size();) {
        const uint32_t size = f.u32(at);
        const std::string type(f.d.begin() + static_cast<ptrdiff_t>(at) + 4, f.d.begin() + static_cast<ptrdiff_t>(at) + 8);
        CHECK(crc32(0, &f.d[at + 4], size + 4) == f.u32(at + 8 + size));
        if (type == "IHDR") out.width = f.u32(at + 8), out.height = f.u32(at + 12);
        if (type == "IDAT") packed.insert(packed.end(), f.d.begin() + static_cast<ptrdiff_t>(at) + 8, f.d.begin() + static_cast<ptrdiff_t>(at + 8 + size));
        at += 12 + size;
    }
    const size_t line = size_t{out.width} * 3;
    std::vector<uint8_t> raw((line + 1) * out.height);
    uLongf size = static_cast<uLongf>(raw.size());
    if (uncompress(raw.data(), &size, packed.data(), static_cast<uLong>(packed.size())) != Z_OK || size != raw.size()) return {};
    out.rgb.resize(line * out.height);
    for (uint32_t y = 0; y < out.height; y++) {
        const uint8_t *const in = &raw[(line + 1) * y];
        for (size_t x = 0; x < line; x++) {
            const int a = x >= 3 ? out.rgb[line * y + x - 3] : 0, b = y ? out.rgb[line * (y - 1) + x] : 0, c = x >= 3 && y ? out.rgb[line * (y - 1) + x - 3] : 0;
            const int p = a + b - c, pa = std::abs(p - a), pb = std::abs(p - b), pc = std::abs(p - c);
            const int guess = in[0] == 0 ? 0 : in[0] == 1 ? a : in[0] == 2 ? b : in[0] == 3 ? (a + b) / 2 : pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
            out.rgb[line * y + x] = static_cast<uint8_t>(in[1 + x] + guess);
        }
    }
    return out;
}

Frame flat(uint8_t r, uint8_t g, uint8_t b, uint32_t height = 576) {
    Frame f;
    f.width = 720, f.height = height, f.pal = height == 576;
    f.pixels.resize(size_t{720} * height * 4);
    for (size_t k = 0; k < f.pixels.size(); k += 4) f.pixels[k] = r, f.pixels[k + 1] = g, f.pixels[k + 2] = b, f.pixels[k + 3] = 255;
    return f;
}
struct Yuv {
    int y, u, v;
};
Yuv yuv(const Frame &f, const ColourMatrix &m, bool interleaved = true) {
    const size_t area = size_t{f.width} * f.height;
    std::vector<uint8_t> y(area), u(area / 2), v(area / 4);
    to_yuv(f, m, {y.data(), u.data(), interleaved ? nullptr : v.data(), 720, interleaved ? 720 : 360, interleaved});
    const size_t at = area / 2 + 360, chroma = (size_t{f.height} / 4) * (interleaved ? 720 : 360) + (interleaved ? 360 : 180);
    return {y[at], u[chroma], interleaved ? u[chroma + 1] : v[chroma]};
}
bool same(Yuv a, Yuv b) { return std::abs(a.y - b.y) <= 1 && std::abs(a.u - b.u) <= 1 && std::abs(a.v - b.v) <= 1; }

}  // namespace

TEST("colors in the file: BT.601, limited range, V8 correction") {
    const ColourMatrix plain = colour_matrix(0, 0, 0);
    for (const bool interleaved : {true, false}) {
        CHECK(same(yuv(flat(0, 0, 0), plain, interleaved), {16, 128, 128}));
        CHECK(same(yuv(flat(255, 255, 255), plain, interleaved), {235, 128, 128}));
        CHECK(same(yuv(flat(255, 0, 0), plain, interleaved), {81, 90, 240}));
        CHECK(same(yuv(flat(0, 255, 0), plain, interleaved), {145, 54, 34}));
        CHECK(same(yuv(flat(0, 0, 255), plain, interleaved), {41, 240, 110}));
    }
    CHECK(same(yuv(flat(200, 40, 90), colour_matrix(0, 0, -1)), {yuv(flat(200, 40, 90), plain).y, 128, 128}));
    CHECK(yuv(flat(128, 128, 128), colour_matrix(0.5f, 0, 0)).y > yuv(flat(128, 128, 128), plain).y + 20);
    CHECK(yuv(flat(255, 255, 255), colour_matrix(1, 1, 0)).y == 235);  // does not wrap around the edge
}

TEST("height a multiple of 16: the outer NTSC lines do not get into the video, the rest stays in place") {
    Frame f = flat(255, 0, 0, 484);
    const size_t line = size_t{720} * 4;
    std::fill_n(f.pixels.begin(), 2 * line, uint8_t{255});
    std::fill_n(f.pixels.end() - static_cast<ptrdiff_t>(2 * line), 2 * line, uint8_t{255});
    std::vector<uint8_t> y(size_t{720} * 484, 7), uv(size_t{720} * 242, 7);
    to_yuv(f, colour_matrix(0, 0, 0), {y.data(), uv.data(), nullptr, 720, 720, true, 2});
    const auto all = [](const std::vector<uint8_t> &from, size_t first, size_t end, size_t step, int value) {
        for (size_t k = first; k < end; k += step)
            if (std::abs(from[k] - value) > 1) return false;
        return true;
    };
    CHECK(all(y, 0, size_t{720} * 480, 1, 81) && all(uv, 0, size_t{720} * 240, 2, 90) && all(uv, 1, size_t{720} * 240, 2, 240));
    CHECK(all(y, size_t{720} * 480, y.size(), 1, 7) && all(uv, size_t{720} * 240, uv.size(), 1, 7));
}

TEST("lines longer than the picture: a frame fits a buffer that ends at its last pixel, as on Pixel") {
    constexpr size_t kLine = 768, kRows = 576;
    CHECK(yuv_bytes(720, 576, kLine, kRows, true) == 663504);  // 48 less than whole lines take
    CHECK(yuv_bytes(720, 576, 720, 576, true) == size_t{720} * 576 * 3 / 2 && yuv_bytes(720, 576, 720, 576, false) == size_t{720} * 576 * 3 / 2);
    for (const bool interleaved : {true, false}) {
        const size_t size = yuv_bytes(720, 576, kLine, kRows, interleaved), luma = kLine * kRows;
        std::vector<uint8_t> all(size + 64, 7);
        const int uv_line = interleaved ? kLine : kLine / 2;
        to_yuv(flat(255, 0, 0), colour_matrix(0, 0, 0), {all.data(), &all[luma], interleaved ? nullptr : &all[luma + luma / 4], kLine, uv_line, interleaved});
        CHECK(std::abs(all[size - 1] - 240) <= 1);  // the last pixel is red, and nothing is written after it
        CHECK(std::all_of(all.begin() + static_cast<ptrdiff_t>(size), all.end(), [](uint8_t x) { return x == 7; }));
    }
}

TEST("D5: the PNG has square pixels and the same colors as on screen") {
    struct Size {
        uint32_t height;
        bool wide;
        uint32_t width;
    };
    for (const Size s : {Size{576, false, 768}, Size{576, true, 1024}, Size{484, false, 646}, Size{484, true, 860}}) {
        const Still still = to_still(flat(200, 40, 90, s.height), {.wide = s.wide});
        CHECK(still.width == s.width && still.height == s.height);
        CHECK(still.rgb.size() == size_t{s.width} * s.height * 3 && still.rgb[0] == 200 && still.rgb[1] == 40 && still.rgb[2] == 90);
        const uint8_t *const last = &still.rgb[still.rgb.size() - 3];
        CHECK(last[0] == 200 && last[1] == 40 && last[2] == 90);
    }
    const std::string at = folder("png");
    fs::create_directories(file(at));
    const Still still = to_still(*picture(true, {}), {});
    const std::vector<uint8_t> png = to_png(still);
    std::ofstream(file(at + "/a.png"), std::ios::binary).write(reinterpret_cast<const char *>(png.data()), static_cast<std::streamsize>(png.size()));
    const Pixels back = read_png(at + "/a.png");
    CHECK(back.width == 768 && back.height == 576 && back.rgb == still.rgb);
}

namespace {

// Waves of a different size for every color: a truth between the pixels too
double wave(int channel, double x, double y) {
    return 127 + 90 * std::sin(x * (0.11 + 0.03 * channel) + channel) * std::cos(y * (0.07 + 0.02 * channel));
}
Frame waves(uint32_t height) {
    Frame f = flat(0, 0, 0, height);
    for (uint32_t y = 0; y < height; y++)
        for (uint32_t x = 0; x < 720; x++)
            for (int c = 0; c < 3; c++) f.pixels[(size_t{y} * 720 + x) * 4 + size_t(c)] = static_cast<uint8_t>(std::lround(wave(c, x, y)));
    return f;
}

}  // namespace

TEST("colors in the file: every pixel of a picture is in its place") {
    const Frame f = waves(576);
    std::vector<uint8_t> y(size_t{720} * 576), uv(size_t{720} * 288);
    to_yuv(f, colour_matrix(0, 0, 0), {y.data(), uv.data(), nullptr, 720, 720, true});
    double luma = 0, bias = 0, colour = 0;
    for (int row = 0; row < 576; row++)
        for (int x = 0; x < 720; x++) {
            const uint8_t *const p = &f.pixels[size_t(row * 720 + x) * 4];
            const double off = y[size_t(row * 720 + x)] - (16 + 219. / 255 * (0.299 * p[0] + 0.587 * p[1] + 0.114 * p[2]));
            luma = std::max(luma, std::fabs(off)), bias += off / (576 * 720);
        }
    // Color has half the lines and columns, its points are in the middle of four pixels. Half a pixel to the left is also a
    // standard, a whole one is a mistake: the limit is between them
    for (int row = 4; row < 284; row++)
        for (int x = 4; x < 356; x++) {
            const double at_x = 2 * x + 0.5, at_y = 2 * row + 0.5, r = wave(0, at_x, at_y), b = wave(2, at_x, at_y), g = wave(1, at_x, at_y);
            const double light = 0.299 * r + 0.587 * g + 0.114 * b;
            const uint8_t *const p = &uv[size_t(row * 720 + 2 * x)];
            colour = std::max({colour, std::fabs(p[0] - (128 + 224 / (255 * 1.772) * (b - light))), std::fabs(p[1] - (128 + 224 / (255 * 1.402) * (r - light)))});
        }
    within("luma in the file, levels: rounding gives 0.5", luma, 0.6);
    within("luma on average", std::fabs(bias), 0.1);
    within("color in the file, levels", colour, 6);
}

TEST("D5: a screenshot keeps fine detail and every pixel in its place") {
    for (const uint32_t height : {576u, 484u})
        for (const bool wide : {false, true}) {
            const Still still = to_still(waves(height), {.wide = wide});
            double sum = 0, count = 0;
            for (uint32_t y = 0; y < still.height; y++)
                for (uint32_t x = 8; x + 8 < still.width; x++)
                    for (int c = 0; c < 3; c++, count++) {
                        const double off = still.rgb[(size_t{y} * still.width + x) * 3 + size_t(c)] - wave(c, (x + 0.5) * 720 / still.width - 0.5, y);
                        sum += off * off;
                    }
            const std::string name = "screenshot " + std::to_string(still.width) + " x " + std::to_string(still.height) + ", levels: rounding gives 0.4";
            within(name.c_str(), std::sqrt(sum / count), 0.8);
        }
}

TEST("pixel aspect: 4:3 and 16:9 for PAL and NTSC") {
    for (const uint32_t height : {576u, 484u})
        for (const bool wide : {false, true}) {
            const Ratio r = pixel_shape(720, height, wide);
            const double shape = 720.0 * r.num / r.den / height;
            // NTSC has 484 lines, not 480, so the whole frame is a bit narrower
            CHECK(near(shape, (wide ? 16.0 / 9 : 4.0 / 3), 0.012));
        }
}

TEST("D1: all frames from the press to the stop, the file is closed") {
    Desk d("plain");
    d.skip(10);
    CHECK(d.bench.coded == 0);  // without recording and pre-record the encoder is off
    d.recorder->start("R8");
    CHECK(d.recorder->status().recording);
    d.frames(120);
    const auto told = d.stop();
    CHECK(told.type == VRX_EVENT_VIDEO_SAVED && told.reason == VRX_STOP_USER && told.path == d.part().path);
    CHECK(told.path.starts_with(d.at + "/video/VRX_") && told.path.ends_with("_R8.mp4"));
    // The summary for the log
    const auto frames = static_cast<double>(d.part().shown.size());
    CHECK(told.files == 1 && told.lost == 0 && told.width == 720 && told.height == 576);
    CHECK(near(told.seconds, frames / 50, 0.001) && told.bytes == static_cast<int64_t>(d.bench.packet_bytes) * static_cast<int64_t>(frames));
    CHECK(d.part().closed && d.part().times.size() == 120 && d.part().shown.front() == 11);
    CHECK(d.part().times.front() == 0 && near(seconds(d.part().times.back()), 119 * 0.02, 1e-3));
    CHECK(!d.recorder->status().recording && d.recorder->status().lost == 0);
}

TEST("D1: the encoder opens slowly: the first frames wait for it and are not lost") {
    Desk d("slow open");
    d.bench.coder_shut = true, d.bench.coder_may = 0;
    d.live();
    d.recorder->start("R8");
    d.frame(false);
    until([&] { return d.bench.coder_waits.load(); });
    while (d.number < 20) d.frame(false);
    d.bench.coder_shut = false;
    const auto done = [&] { return d.bench.coded + static_cast<int>(d.recorder->status().lost); };
    for (int may = 4; d.number < 40; may += 4, d.frame(false)) {  // while a frame comes, it encodes four
        d.bench.coder_may = may;
        until([&] { return done() >= std::min(may, static_cast<int>(d.number)); });
    }
    d.bench.coder_may = 40;
    until([&] { return done() >= 40; });
    CHECK(d.recorder->status().lost == 0);
    d.stop();
    CHECK(d.part().shown.size() == 40 && d.part().shown.front() == 1);
}

TEST("D9: the file starts the chosen time before the press") {
    for (const int before : {2, 5, 10, 15}) {
        Desk d("pre-record", before);
        d.now = Clock::now() - 20s;
        d.frames(1000);
        CHECK(d.recorder->status().ready);
        d.recorder->start("R8");
        const float lead = d.recorder->status().seconds;
        CHECK(lead >= static_cast<float>(before) && lead < static_cast<float>(before) + 1.2f);  // from the nearest key frame
        d.frames(100);
        d.stop();
        const auto &p = d.part();
        CHECK(near(seconds(p.times.back()), static_cast<double>(lead) + 2, 0.1));
        CHECK(p.shown.back() == 1100 && p.shown.size() == p.shown.back() - p.shown.front() + 1);
    }
}

TEST("D9: a just enabled pre-record gives what there is") {
    Desk d("shorter", 15);
    d.now = Clock::now() - 3s;
    d.frames(150);
    d.recorder->start("R8");
    CHECK(near(static_cast<double>(d.recorder->status().seconds), 3, 0.15));
    d.stop();
    CHECK(d.part().shown.size() == 150);
}

TEST("D9: after the signal is lost the buffer is kept, a crash can be recorded later") {
    Desk d("crash", 10);
    d.now = Clock::now() - 80s;
    d.frames(1000);  // the picture disappeared a minute ago
    CHECK(d.recorder->status().ready);
    d.recorder->start("R8");
    CHECK(d.recorder->status().seconds >= 10);
    d.now = Clock::now() + 4s;  // after 4 s the picture came back
    d.frames(50);
    d.stop();
    const auto &p = d.part();
    // The minute before the press is not in the file, and the 4 s after it remained a pause
    size_t pause = 1;
    while (pause < p.times.size() && p.times[pause] - p.times[pause - 1] < kTicks / 10) pause++;
    CHECK(pause < p.times.size() && near(seconds(p.times[std::min(pause, p.times.size() - 1)] - p.times[pause - 1]), 4, 0.1));
    CHECK(near(seconds(p.times.back()), 10.5 + 4 + 1, 1));
}

TEST("D9: another channel clears the buffer, old frames do not get into the new video") {
    Desk d("channel", 10);
    d.recorder->place(5917e6);
    d.now = Clock::now() - 5s;
    d.frames(250);
    CHECK(d.recorder->status().ready);
    d.recorder->place(5658e6);
    CHECK(!d.recorder->status().ready);
    d.skip(5);  // still from the old frequency
    CHECK(d.bench.coded == 250);
    d.freq_hz = 5658e6;
    d.frames(60);
    d.recorder->start("R1");
    d.frames(10);
    d.stop();
    CHECK(d.part().shown.front() == 256 && d.part().shown.size() == 70);
}

TEST("C9, D9: a scan pause without recording does not get into the pre-record") {
    Desk d("scan", 10);
    d.now = Clock::now() - 14s;
    for (int k = 0; k < 5; k++) d.frames(75), d.now += 1100ms;
    d.recorder->start("R8");
    d.frames(5);
    d.stop();
    const auto &t = d.part().times;
    for (size_t k = 1; k < t.size(); k++) CHECK(t[k] - t[k - 1] < kTicks / 10);
}

TEST("D10: signal loss stays in the file as a pause, lost frames do not speed up the video") {
    Desk d("pauses");
    d.live();
    d.recorder->start("R8");
    d.frames(50);
    d.now += 7s;
    d.frames(50);
    d.now += 60ms;  // three frames did not arrive
    d.frames(50);
    d.stop();
    const auto &t = d.part().times;
    CHECK(t.size() == 150 && d.bench.parts.size() == 1);
    CHECK(near(seconds(t[50] - t[49]), 7.02, 1e-3) && near(seconds(t[100] - t[99]), 0.08, 1e-3));
    CHECK(near(seconds(t.back()), 149 * 0.02 + 7.06, 0.01));
}

TEST("D10: a PAL / NTSC change stops recording") {
    Desk d("standard", 5);
    d.now = Clock::now() - 2s;
    d.frames(100);
    d.recorder->start("R8");
    d.frames(20);
    d.pal = false;
    d.frames(20);
    const auto told = d.wait_told(1);
    CHECK(told.type == VRX_EVENT_VIDEO_SAVED && told.reason == VRX_STOP_STANDARD);
    CHECK(!d.recorder->status().recording && d.part().height == 576 && d.part().shown.size() == 120);
    d.recorder->start("R8");  // from here on the pre-record is already of the new standard
    d.frames(5);
    d.recorder->stop(VRX_STOP_USER);
    d.wait_told(2);
    CHECK(d.part(1).height == 484 && d.part(1).shown.front() == 121);
}

TEST("after a recording in one standard the next one goes in the other") {
    Desk d("other standard");
    d.recorder->start("R8");
    d.frames(10);
    d.stop();
    d.pal = false;
    d.recorder->start("R1");
    d.frames(10);
    d.recorder->stop(VRX_STOP_USER);
    CHECK(d.wait_told(2).reason == VRX_STOP_USER);
    CHECK(d.part(1).height == 484 && d.part(1).shown.size() == 10);
}

TEST("D8: files below the limit, each from a key frame, no losses at the joint") {
    Desk d("split", 0, 40'000'000);
    d.bench.packet_bytes = 50'000;
    d.recorder->start("R8");
    // 20 s of video pass in a fraction of a second. Without waiting, a short disk delay here would be longer than the 5 s buffer
    for (size_t k = 50; k <= 1000; k += 50) {
        d.frames(50);
        CHECK(until([&] {
            std::lock_guard lock(d.bench.mutex);
            size_t written = 0;
            for (const auto &part : d.bench.parts) written += part.shown.size();
            return written == k;
        }));
    }
    const auto told = d.stop();
    CHECK(told.lost == 0);
    CHECK(d.bench.parts.size() >= 3 && told.path == d.bench.parts.back().path);
    size_t frames = 0;
    for (const auto &part : d.bench.parts) frames += part.shown.size();
    CHECK(told.files == static_cast<int>(d.bench.parts.size()) && near(told.seconds, static_cast<double>(frames) / 50, 0.05));
    CHECK(told.bytes == static_cast<int64_t>(d.bench.packet_bytes * frames));
    uint32_t next = 1;
    for (const auto &p : d.bench.parts) {
        CHECK(p.closed && p.times.front() == 0 && p.shown.front() == next && (p.shown.front() - 1) % 50 == 0);
        CHECK(p.shown.size() * d.bench.packet_bytes < 40'000'000);
        next = p.shown.back() + 1;
    }
    CHECK(next == 1001);
    CHECK(d.bench.parts[1].path.ends_with("_R8_2.mp4"));
}

TEST("D3: the encoder cannot keep up: the decode thread does not wait, recording loses frames") {
    Desk d("slow encoder");
    d.live();
    d.recorder->start("R8");
    d.frames(50);
    d.bench.coder_stuck = true;
    const Time from = Clock::now();
    d.skip(50);
    CHECK(Clock::now() - from < 100ms);
    d.bench.coder_stuck = false;
    // Until all 100 frames are accounted for: with one still in the encoder, frames() runs one behind and "stop" cuts off the last frame
    CHECK(until([&] { return static_cast<uint64_t>(d.bench.coded) + d.recorder->status().lost >= 100; }));
    CHECK(d.recorder->status().lost >= 44 && d.recorder->status().lost <= 46);
    d.frames(10);
    d.stop();
    const auto &t = d.part().times;
    CHECK(near(seconds(t.back()), 109 * 0.02, 1e-3));  // the time is real, although there are fewer frames
}

TEST("the disk hung: up to 5 s nothing is lost, then whole seconds disappear") {
    Desk d("slow disk");
    d.recorder->start("R8");
    d.frames(50);
    until([&] { std::lock_guard lock(d.bench.mutex); return !d.bench.parts.empty() && d.bench.parts[0].shown.size() == 50; });
    d.bench.disk_stuck = true;
    d.frame();
    // Packets the disk thread managed to take are not lost. On a busy PC it would take a hundred of them at once
    CHECK(until([&] { return d.bench.disk_waits.load(); }));
    d.frames(199);
    CHECK(d.recorder->status().lost == 0);
    d.frames(400);
    CHECK(until([&] { return d.recorder->status().lost >= 250; }));
    d.bench.disk_stuck = false;
    d.frames(5);
    d.stop();
    const uint64_t lost = d.recorder->status().lost;
    CHECK(lost <= 350 && d.part().shown.size() == 655 - lost && d.part().shown.back() == 655);
}

TEST("a new recording starts while the disk finishes writing the previous one") {
    Desk d("two recordings");
    d.recorder->start("R8");
    d.frames(50);
    d.bench.disk_stuck = true;
    d.recorder->stop(VRX_STOP_USER);
    d.recorder->start("R8");
    d.frames(150);
    d.recorder->stop(VRX_STOP_USER);
    d.bench.disk_stuck = false;
    d.wait_told(2);
    CHECK(d.bench.parts.size() == 2 && d.part(0).shown.size() == 50 && d.part(1).shown.size() == 150 && d.part(1).shown.front() == 51);
    CHECK(d.recorder->status().lost == 0);
}

TEST("U8: no space or the file is not written: recording stops, there is an event about it") {
    Desk d("disk");
    d.recorder->start("R8");
    d.frames(50);
    CHECK(until([&] { return d.recorder->status().disk_left_s > 1e5f; }));
    d.bench.free = 10'000'000;
    auto told = d.wait_told(1);  // checked every second
    CHECK(told.type == VRX_EVENT_VIDEO_SAVED && told.reason == VRX_STOP_DISK_FULL && d.part().closed);
    d.recorder->start("R8");
    told = d.wait_told(2);
    CHECK(told.type == VRX_EVENT_VIDEO_FAILED && told.reason == VRX_STOP_DISK_FULL);
    d.bench.free = uint64_t{1} << 40;
    d.bench.disk_fails = true;
    d.recorder->start("R8");
    d.frames(3);
    told = d.wait_told(3);
    CHECK(told.reason == VRX_STOP_FAILED && !d.recorder->status().recording);
}

TEST("D2: the hardware encoder does not work or dies mid-recording: then software") {
    TestLog log("coders");
    Desk d("fallback");
    CHECK(d.recorder->status().encoder == VRX_ENCODER_NVENC);
    d.bench.coder_dies_at = 60;
    d.recorder->start("R8");
    d.skip(1);
    for (int k = 0; k < 120; k++) d.frame(false), std::this_thread::sleep_for(2ms);
    d.stop();
    CHECK(d.recorder->status().encoder == VRX_ENCODER_SOFTWARE);
    CHECK(d.bench.parts.size() == 2);  // another encoder: other headers, hence a new file
    CHECK(d.part(0).shown.size() == 60 && d.part(1).shown.size() >= 55);

    Desk none("none");
    none.bench.works = {};
    for (const size_t k : {1, 2}) {  // every new recording tries again
        none.recorder->start("R8");
        none.frame(false);
        const auto told = none.wait_told(k);
        CHECK(told.type == VRX_EVENT_VIDEO_FAILED && told.reason == VRX_STOP_FAILED);
    }
    CHECK(log.has("  record: started, 8000 kb/s, NVENC, 0.0 s pre-recorded\n"));
    CHECK(log.has("  encoder: NVENC has stopped working, going on in software\n"));
    CHECK(log.has("  encoder: NVENC does not open\n") && log.has("  encoder: software does not open\n"));
}

TEST("D2: no spare encoder, as on a phone: the same one starts again, and if it cannot, recording stops") {
    TestLog log("only");
    Desk d("one encoder");
    d.bench.only_nvenc = true;
    d.recorder->start("R8");
    d.frames(10);
    d.bench.coder_dies_at = 10;
    d.frame(false);
    until([&] { return d.bench.opened >= 4; }, 1s);
    d.bench.coder_dies_at = -1;
    d.frames(20);
    CHECK(d.recorder->status().recording && d.recorder->status().encoder == VRX_ENCODER_NVENC);
    d.bench.coder_dies_at = 0;
    for (int k = 0; k < 200 && d.recorder->status().recording; k++) d.frame(false), std::this_thread::sleep_for(2ms);
    CHECK(!d.recorder->status().recording);
    const auto told = d.wait_told(1);
    CHECK(told.reason == VRX_STOP_FAILED);
    CHECK(d.bench.parts.size() == 1 && d.part().shown.size() >= 30);  // the same file, only the frame the encoder failed on is missing
    CHECK(log.has("  encoder: NVENC has stopped working, starting it again\n") && !log.has("in software"));
    vrx::log::line("end");  // the log holds back identical lines in a row
    CHECK(log.count("has stopped working") == 2);  // once per failure, not for every frame
}

TEST("D7: quality applies from the next recording") {
    Desk d("settings");
    d.recorder->start("R8");
    d.frames(20);
    const int opened = d.bench.opened;
    d.recorder->set(RecordSettings{2000, 0, d.at + "/other", d.at + "/photo"});
    d.frames(20);
    CHECK(d.bench.opened == opened && d.recorder->status().recording);
    d.stop();
    CHECK(d.part().shown.size() == 40 && d.part().path.find("/other/") == std::string::npos);
    d.recorder->start("R8");
    d.frames(5);
    d.recorder->stop(VRX_STOP_USER);
    d.wait_told(2);
    CHECK(d.part(1).path.find("/other/") != std::string::npos);
}

TEST("D5: a screenshot during recording and without it, the last frame, names do not clash") {
    Desk d("screenshot");
    d.recorder->shot("R8");  // there is no frame yet
    std::this_thread::sleep_for(20ms);
    CHECK(d.bench.told.empty());
    d.recorder->frame(picture(true, d.now, 1));
    d.recorder->frame(picture(true, d.now, 7));
    d.recorder->shot("R8");
    auto told = d.wait_told(1);
    CHECK(told.type == VRX_EVENT_SHOT_SAVED && told.path.ends_with("_R8.png"));
    CHECK(told.width == 768 && told.height == 576 && told.bytes == static_cast<int64_t>(fs::file_size(file(told.path))));
    CHECK(read_png(told.path).rgb == to_still(*picture(true, {}, 7), {}).rgb);
    d.recorder->set(Look{.wide = true, .colour = colour_matrix(0, 0, -1)});
    d.recorder->shot("R8");
    const std::string first = told.path;
    told = d.wait_told(2);
    CHECK(told.path != first && read_png(told.path).width == 1024);
    d.recorder->clear();
    d.recorder->shot("R8");
    std::this_thread::sleep_for(20ms);
    CHECK(d.bench.told.size() == 2);
    // A file instead of a folder
    d.recorder->set(RecordSettings{8000, 0, first, first});
    d.recorder->frame(picture(true, d.now));
    d.recorder->shot("R8");
    CHECK(d.wait_told(3).type == VRX_EVENT_SHOT_FAILED);
}

TEST("closing the program finishes the file") {
    Desk d("close");
    d.recorder->start("R8");
    d.frames(75);
    d.recorder.reset();
    CHECK(d.bench.told.size() == 1 && d.part().closed && d.part().shown.size() == 75);
}

// ---- real encoders

const char *name_of(vrx_encoder kind) {
    constexpr const char *kNames[] = {"–", "software", "NVENC", "QSV", "AMF", "VAAPI", "MediaCodec", "VideoToolbox"};
    return kNames[kind];
}

TEST("D1, D2, D4: real encoders: the MP4 is whole, frame for frame, a crash takes no more than 2 s") {
    const std::string at = folder("real");
    fs::create_directories(file(at));
    for (const bool pal : {true, false})
        for (const vrx_encoder kind : encoders()) {
            const Encoder::Job job{4000, 720, pal ? 576u : 484u, pal};
            auto encoder = open_encoder(kind, job);
            const char *const title = pal ? "PAL" : "NTSC";
            if (!encoder) {
                std::printf("      %s %s: not on this PC\n", title, name_of(kind));
                CHECK(kind != VRX_ENCODER_SOFTWARE);
                continue;
            }
            const int step = pal ? 1800 : 1502, count = 230;
            std::vector<Packet> packets;
            // VideoToolbox works in the background and in a rush always has a few frames at work. So its first second goes at
            // the pace of the signal, and the usual number counts, not the largest: a cloud Mac may stop for dozens of ms
            const int calm = kind == VRX_ENCODER_VIDEOTOOLBOX ? 50 : 0;
            Clock::duration busy{};
            std::vector<size_t> held;
            for (int k = 0; k < count; k++) {
                if (k < calm) std::this_thread::sleep_for(20ms);
                const Time from = Clock::now();
                CHECK(encoder->push(*picture(pal, {}, k), colour_matrix(0, 0, 0), int64_t{k} * step + (k >= 100 ? kTicks * 3 : 0), k == 170, packets));
                busy += Clock::now() - from;
                if (!calm || k < calm) held.push_back(static_cast<size_t>(k + 1) - packets.size());
            }
            std::sort(held.begin(), held.end());
            const size_t late = calm ? held[held.size() / 2] : held.back();
            const double ms = std::chrono::duration<double, std::milli>(busy).count() / count;
            encoder->drain(packets);
            size_t bytes = 0;
            for (const Packet &p : packets) bytes += p.data.size();
            std::printf("      %s %s: %.1f ms per frame, %.1f Mb/s, frames held: %zu\n", title, name_of(kind), ms, static_cast<double>(bytes) * 8 / (count / (pal ? 50.0 : 59.94)) / 1e6, late);
            CHECK(packets.size() == static_cast<size_t>(count) && packets[0].key && packets[170].key && late <= 1);
            const std::string path = at + "/" + (pal ? "pal_" : "ntsc_") + std::to_string(kind);
            for (const bool crash : {false, true}) {
                std::string name = path + (crash ? "_crash.mp4" : ".mp4");
                auto movie = create_movie(name, *packets[0].stream, true);
                CHECK(movie != nullptr);
                if (!movie) continue;
                for (const Packet &p : packets) CHECK(movie->write(p, p.time));
                if (!crash) CHECK(movie->close());
                movie.reset();
                const Mp4File f(name);
                const Ratio shape = f.shape(), right = pixel_shape(720, job.height, true);
                CHECK(int64_t{shape.num} * right.den == int64_t{shape.den} * right.num && shape.num > 0);
                CHECK(f.codec() == "avc1");
                CHECK(std::llabs(f.made() - std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count()) < 60);
                if (crash) {
                    // The last key frame 170 has just closed the previous second
                    const uint32_t kept = f.fragment_samples();
                    CHECK(kept >= 170 && f.count("moof") >= (pal ? 4u : 3u) && count - kept <= (pal ? 100u : 120u));
                    continue;
                }
                CHECK(f.count("moov") == 1 && f.count("moof") == 0 && f.count("ftyp") == 1);
                CHECK(f.samples() == static_cast<uint32_t>(count));
                const auto lengths = f.durations();
                CHECK(lengths.size() == static_cast<size_t>(count) && lengths[0] == static_cast<uint32_t>(step) && lengths[99] == static_cast<uint32_t>(step + kTicks * 3));
                const auto keys = f.keys();
                CHECK(keys.size() >= 4 && keys[0] == 1 && std::find(keys.begin(), keys.end(), 171u) != keys.end());
            }
        }
}

std::unique_ptr<Movie> movie_at(std::string path, const Stream &stream) { return create_movie(path, stream, false); }

TEST("D4: a file is only created new, nothing is written to an inaccessible folder") {
    const std::string at = folder("rights");
    fs::create_directories(file(at));
    std::ofstream(file(at + "/taken.mp4")) << "occupied";
    const Stream stream{720, 576, true, {0, 0, 0, 1, 0x67, 1, 2, 3, 0, 0, 0, 1, 0x68, 1, 2}};
    CHECK(movie_at(at + "/taken.mp4", stream) == nullptr && fs::file_size(file(at + "/taken.mp4")) == 8);
    CHECK(movie_at(at + "/missing/a.mp4", stream) == nullptr);
}

TEST("D6: any folder: not yet created, with spaces and Cyrillic, a drive root with a slash") {
    for (const char *const name : {"/нова/ще одна/Відео з дрона", "/plain/", "/a.b/c'd & e%20f/"}) {
        const std::string at = folder("any") + name;
        Bench bench;
        Recorder recorder([&](Recorder::Told told) { std::lock_guard lock(bench.mutex); bench.told.push_back(std::move(told)); }, bench.make());
        recorder.set(RecordSettings{8000, 0, at, at});
        recorder.frame(picture(true, Clock::now(), 7));
        recorder.shot("R8");
        CHECK(until([&] { std::lock_guard lock(bench.mutex); return bench.told.size() == 1; }));
        const std::string path = bench.told[0].path;
        CHECK(bench.told[0].type == VRX_EVENT_SHOT_SAVED && path.starts_with(at) && path.find("//") == std::string::npos);
        CHECK(fs::is_regular_file(file(path)) && read_png(path).width == 768);
    }
}

// What the system does on Android: the folder has an address instead of a path, and the file address is not made of it and the name
struct Addresses {
    std::string at = folder("address");
    std::vector<std::string> made, removed;
    std::map<int32_t, int> open;  // descriptor: how many times closed
    bool pipe = false, gone = false;

    Addresses() {
        fs::create_directories(file(at));
        vrx::platform::use_folders({this, create, close, remove, free_bytes});
    }
    ~Addresses() { vrx::platform::use_folders({}); }
    static constexpr const char *kFolder = "content://test/tree/1A2B%3ATaras";
    std::string real(size_t n) const { return at + "/" + made[n]; }

    static int32_t create(void *user, const char *folder, const char *name, char *out, uint32_t n) {
        auto &self = *static_cast<Addresses *>(user);
        if (self.gone || std::string(folder) != kFolder) return -EACCES;
        self.made.push_back(name);
        std::snprintf(out, n, "%s/document/1A2B%%3ATaras%%2F%s", folder, name);
        int fd = -1;
        if (self.pipe) {
            int ends[2];
#ifdef _WIN32
            CHECK(_pipe(ends, 4096, _O_BINARY) == 0);
            _close(ends[0]);
#else
            CHECK(::pipe(ends) == 0);
            ::close(ends[0]);
#endif
            fd = ends[1];
        } else {
#ifdef _WIN32
            fd = _wopen(file(self.at + "/" + name).c_str(), _O_RDWR | _O_CREAT | _O_EXCL | _O_BINARY, _S_IREAD | _S_IWRITE);
#else
            fd = ::open((self.at + "/" + name).c_str(), O_RDWR | O_CREAT | O_EXCL, 0600);
#endif
        }
        self.open[fd] = 0;
        return fd;
    }
    static void close(void *user, int32_t fd) {
        static_cast<Addresses *>(user)->open[fd]++;
#ifdef _WIN32
        _close(fd);
#else
        ::close(fd);
#endif
    }
    static void remove(void *user, const char *path) { static_cast<Addresses *>(user)->removed.push_back(path); }
    static int64_t free_bytes(void *user, const char *) { return static_cast<Addresses *>(user)->gone ? -1 : 123456; }
};

TEST("D6: a folder at a content:// address: videos and screenshots are whole, the file address is real, the descriptor is returned") {
    Addresses system;
    const Stream stream{720, 576, true, {0, 0, 0, 1, 0x67, 1, 2, 3, 0, 0, 0, 1, 0x68, 1, 2}};
    std::string path = std::string(Addresses::kFolder) + "/VRX_1_R8.mp4";
    auto movie = create_movie(path, stream, false);
    CHECK(movie != nullptr && path == std::string(Addresses::kFolder) + "/document/1A2B%3ATaras%2FVRX_1_R8.mp4");
    if (!movie) return;
    for (int k = 0; k < 150; k++) CHECK(movie->write({.stream = {}, .data = {0, 0, 0, 1, 0x65, 1, 2, 3}, .time = 0, .key = k % 50 == 0}, int64_t{k} * 1800));
    CHECK(system.open.begin()->second == 0 && movie->close() && system.open.begin()->second == 1);
    movie.reset();
    CHECK(system.open.begin()->second == 1);
    const Mp4File f(system.real(0));
    CHECK(f.samples() == 150 && f.count("moov") == 1 && f.count("moof") == 0);

    // Two screenshots within one second: the system will not say that such a name already exists
    Bench bench;
    Recorder recorder([&](Recorder::Told told) { std::lock_guard lock(bench.mutex); bench.told.push_back(std::move(told)); }, bench.make());
    recorder.set(RecordSettings{8000, 0, Addresses::kFolder, Addresses::kFolder});
    recorder.frame(picture(true, Clock::now(), 7));
    for (int k = 0; k < 4; k++) recorder.shot("R8");
    CHECK(until([&] { std::lock_guard lock(bench.mutex); return bench.told.size() == 4; }));
    CHECK(system.made.size() == 5);
    for (size_t k = 1; k < system.made.size(); k++) {
        CHECK(std::count(system.made.begin(), system.made.end(), system.made[k]) == 1 && read_png(system.real(k)).width == 768);
        CHECK(bench.told[k - 1].path.find("/document/") != std::string::npos);
    }
    CHECK(system.removed.empty());
    for (const auto &[fd, closed] : system.open) CHECK(closed > 0);
    CHECK(vrx::platform::free_bytes(Addresses::kFolder) == 123456u);

    // Access was revoked: an event, not silence
    system.gone = true;
    recorder.shot("R8");
    CHECK(until([&] { std::lock_guard lock(bench.mutex); return bench.told.size() == 5; }) && bench.told[4].type == VRX_EVENT_SHOT_FAILED && bench.told[4].path.empty());
    CHECK(!vrx::platform::free_bytes(Addresses::kFolder));
}

TEST("D6: a content:// folder gives a stream, not a file: an MP4 cannot be finished there, so no empty one is left") {
    TestLog log("address-log");
    Addresses system;
    system.pipe = true;
    const Stream stream{720, 576, true, {0, 0, 0, 1, 0x67, 1, 2, 3, 0, 0, 0, 1, 0x68, 1, 2}};
    CHECK(movie_at(std::string(Addresses::kFolder) + "/VRX_1_R8.mp4", stream) == nullptr);
    CHECK(system.removed.size() == 1 && system.removed[0].ends_with("VRX_1_R8.mp4") && system.open.begin()->second == 1);
    CHECK(log.has("record: cannot create the file: ") && !log.has("Taras"));
    vrx::platform::use_folders({});
    CHECK(movie_at(std::string(Addresses::kFolder) + "/VRX_1_R8.mp4", stream) == nullptr);
}

TEST("log: why a file is not created and what FFmpeg said") {
    TestLog log("ffmpeg");
    const std::string at = folder("log");
    fs::create_directories(file(at));
    const Stream stream{720, 576, true, {0, 0, 0, 1, 0x67, 1, 2, 3, 0, 0, 0, 1, 0x68, 1, 2}};
    CHECK(movie_at(at + "/missing/a.mp4", stream) == nullptr);
    CHECK(log.has("  record: cannot create the file: No such file or directory (2)\n"));
    CHECK(movie_at(at + "/b.mp4", Stream{0, 0, true, stream.header}) == nullptr);
    CHECK(log.has("  ffmpeg: mp4: ") && !fs::exists(file(at + "/b.mp4")));
    if (log.text().find("ffmpeg: mp4: ") == std::string::npos) std::printf("%s", log.text().c_str());
    // Memory addresses FFmpeg adds to the name explain nothing
    CHECK(!log.has(" @ "));
}
