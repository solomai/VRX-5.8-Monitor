// SPDX-License-Identifier: GPL-2.0-only
#include "pipeline/delay_meter.h"
#include "pipeline/frame_keeper.h"
#include "pipeline/video_feed.h"

#include <cmath>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <new>
#include <thread>
#include <vector>

#include "check.h"

using namespace vrx;

namespace {
struct Reader {
    uint64_t seen = 0;
    std::vector<uint8_t> pixels;
    vrx_rows rows{.size = sizeof(vrx_rows)};
    vrx_rows_result read(const VideoFeed &f) {
        auto r = f.read(seen, pixels.data(), rows.width * 4, rows);
        if (r == VRX_ROWS_RESIZED) {
            pixels.assign(size_t{rows.width} * rows.height * 4, 0);
            r = f.read(seen, pixels.data(), rows.width * 4, rows);
        }
        return r;
    }
    uint32_t pixel(uint32_t x, uint32_t y) const {
        uint32_t v;
        std::memcpy(&v, &pixels[(size_t{y} * rows.width + x) * 4], 4);
        return v;
    }
};
std::vector<uint32_t> fill(uint32_t width, uint32_t lines, uint32_t value) {
    return std::vector<uint32_t>(size_t{width} * lines, value);
}
void write(VideoFeed &f, uint32_t w, uint32_t h, uint32_t y0, uint32_t y1, uint32_t value) {
    f.write(reinterpret_cast<const uint8_t *>(fill(w, y1 - y0, value).data()), w, h, y0, y1, Clock::now());
}
// Runs something in the middle of a call that allocates: at its countdown-th allocation from now
struct {
    int countdown = 0;
    std::function<void()> run;
} in_the_middle;
}  // namespace

void *operator new(size_t size) {
    if (in_the_middle.countdown > 0 && --in_the_middle.countdown == 0) in_the_middle.run();
    if (void *p = std::malloc(size ? size : 1)) return p;
    throw std::bad_alloc();
}
void operator delete(void *p) noexcept { std::free(p); }
void operator delete(void *p, size_t) noexcept { std::free(p); }

TEST("the reader gets only new lines") {
    VideoFeed f;
    Reader r;
    CHECK(r.read(f) == VRX_ROWS_NONE);
    write(f, 720, 576, 0, 32, 1);
    CHECK(r.read(f) == VRX_ROWS_NEW);
    CHECK(r.rows.width == 720 && r.rows.height == 576);
    CHECK(r.rows.y0 == 0 && r.rows.y1 == 576);  // after a resize, the whole frame
    CHECK(r.pixel(719, 31) == 1 && r.pixel(0, 32) == 0);
    CHECK(r.read(f) == VRX_ROWS_NONE);
    write(f, 720, 576, 32, 64, 2);
    write(f, 720, 576, 64, 96, 3);
    CHECK(r.read(f) == VRX_ROWS_NEW);
    CHECK(r.rows.y0 == 32 && r.rows.y1 == 96);
    CHECK(r.pixel(5, 32) == 2 && r.pixel(5, 95) == 3 && r.pixel(5, 31) == 1);
}

TEST("the end of one field and the start of the next: the lines between them are not new") {
    VideoFeed f;
    Reader r;
    write(f, 720, 576, 0, 576, 1);
    r.read(f);
    CHECK(r.rows.old0 == r.rows.old1);
    write(f, 720, 576, 540, 576, 2);
    write(f, 720, 576, 0, 20, 3);
    CHECK(r.read(f) == VRX_ROWS_NEW);
    CHECK(r.rows.y0 == 0 && r.rows.y1 == 576 && r.rows.old0 == 20 && r.rows.old1 == 540);
    CHECK(r.pixel(5, 19) == 3 && r.pixel(5, 20) == 1 && r.pixel(5, 539) == 1 && r.pixel(5, 540) == 2);
    write(f, 720, 576, 20, 60, 4);
    CHECK(r.read(f) == VRX_ROWS_NEW && r.rows.y0 == 20 && r.rows.y1 == 60 && r.rows.old0 == r.rows.old1);
}

TEST("a change from PAL to NTSC clears the frame and reports the new size") {
    VideoFeed f;
    Reader r;
    write(f, 720, 576, 0, 576, 7);
    r.read(f);
    write(f, 720, 484, 0, 10, 8);
    CHECK(f.read(r.seen, r.pixels.data(), r.rows.width * 4, r.rows) == VRX_ROWS_RESIZED);
    CHECK(r.rows.height == 484);
    CHECK(r.read(f) == VRX_ROWS_NEW);
    CHECK(r.pixel(0, 9) == 8 && r.pixel(0, 10) == 0);
}

TEST("every line remembers when it was captured") {
    VideoFeed f;
    Reader r;
    const Time early = Clock::now() - std::chrono::milliseconds(30), late = early + std::chrono::milliseconds(20);
    f.write(reinterpret_cast<const uint8_t *>(fill(720, 10, 1).data()), 720, 484, 0, 10, early);
    f.write(reinterpret_cast<const uint8_t *>(fill(720, 4, 2).data()), 720, 484, 10, 14, late);
    r.read(f);  // the size and the whole frame
    r.seen = 0;
    std::vector<Time> captured;
    const double before = milliseconds(Clock::now() - late);
    CHECK(f.read(r.seen, r.pixels.data(), 720 * 4, r.rows, &captured) == VRX_ROWS_NEW);
    const double after = milliseconds(Clock::now() - late);
    CHECK(captured.size() == 14);  // the empty lines below them have no time
    CHECK(captured.front() == early && captured.back() == late);
    CHECK(r.rows.age_ms >= before && r.rows.age_ms <= after);  // the age of the newest line, however slow the computer is
}

TEST("a frame for recording: lines missing in a field stay from the previous one, a frame given away does not change") {
    FrameKeeper keeper;
    const auto rows = [&](uint32_t height, uint32_t y0, uint32_t y1, uint32_t value) {
        keeper.rows(reinterpret_cast<const uint8_t *>(fill(720, y1 - y0, value).data()), 720, height, y0, y1);
    };
    const auto at = [](const FramePtr &f, uint32_t y) {
        uint32_t v;
        std::memcpy(&v, &f->pixels[(size_t{y} * f->width + 719) * 4], 4);
        return v;
    };
    const auto field = [&] { return keeper.field(true, 5.8e9, Clock::now()); };
    CHECK(!field());
    rows(576, 0, 300, 1);
    const FramePtr first = field();
    CHECK(first && first->height == 576 && at(first, 299) == 1 && at(first, 300) == 0);
    CHECK(!field());
    std::vector<FramePtr> taken;  // the encoder is opening and gives nothing back
    for (uint32_t value = 2;; value++) {
        rows(576, 100, 200, value);
        const FramePtr next = field();
        if (!next) break;
        CHECK(at(next, 99) == 1 && at(next, 100) == value && at(next, 199) == value && at(next, 200) == 1 && at(next, 300) == 0);
        taken.push_back(next);
    }
    CHECK(taken.size() >= 40 && taken.size() < 100 && at(taken.front(), 150) == 2 && at(first, 150) == 1);
    taken.erase(taken.begin(), taken.begin() + 5);
    rows(576, 0, 10, 1000);
    const FramePtr later = field();
    CHECK(later && at(later, 5) == 1000 && at(later, 10) == 1 && at(later, 150) == at(taken.back(), 150) + 1);  // the lines of the field that had no buffer too
    rows(484, 0, 10, 7);
    const FramePtr ntsc = field();
    CHECK(ntsc && ntsc->height == 484 && ntsc->pixels.size() == size_t{720} * 484 * 4 && at(ntsc, 9) == 7 && at(ntsc, 10) == 0);
}

TEST("latency: median and 99 % of lines, only the last 5 seconds") {
    DelayMeter meter;
    const Time start = std::chrono::floor<std::chrono::seconds>(Clock::now());
    CHECK(meter.result(start).median_ms == 0);
    const auto draw = [&](Time shown, int rows, int delay_ms) {
        meter.taken(std::vector<Time>(static_cast<size_t>(rows), shown - std::chrono::milliseconds(delay_ms)));
        meter.shown(shown);
    };
    for (int k = 0; k < 97; k++) draw(start + std::chrono::milliseconds(k * 10), 10, 3);
    for (int k = 97; k < 100; k++) draw(start + std::chrono::milliseconds(k * 10), 10, 20);
    const auto at = [&](double s) { return meter.result(start + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(s))); };
    CHECK(std::fabs(at(1.5).median_ms - 3) < 0.2f && std::fabs(at(1.5).p99_ms - 20) < 0.2f);
    CHECK(at(1.5).draws == 100);
    CHECK(at(7).median_ms == 0);
    meter.shown(start + std::chrono::seconds(8));  // a frame without new lines
    CHECK(at(8.5).median_ms == 0);
}

TEST("latency: the picture that stood, and the numbers since the last time they were asked for") {
    DelayMeter meter;
    const Time start = Clock::now();
    const auto draw = [&](int ms, int ready = 0) {
        const Time now = start + std::chrono::milliseconds(ms);
        meter.taken({now - std::chrono::milliseconds(5)}, ready ? start + std::chrono::milliseconds(ready) : Time{}), meter.shown(now);
    };
    draw(0), draw(20), draw(40), draw(85), draw(131, 90), draw(150);
    meter.shown(start + std::chrono::milliseconds(300));  // nothing new on it
    const auto stops = meter.stops();
    CHECK(stops.size() == 1 && meter.stops().empty());  // 45 ms is still not a stop
    CHECK(stops[0].from == start + std::chrono::milliseconds(85) && stops[0].to == start + std::chrono::milliseconds(131) && stops[0].ready == start + std::chrono::milliseconds(90));
    CHECK(meter.whole().draws == 6 && std::fabs(meter.whole().median_ms - 5) < 0.2f);
    meter.start_over();
    CHECK(meter.whole().draws == 0 && meter.result(start + std::chrono::milliseconds(300)).median_ms > 4);
}

TEST("whole fields: the reader never gets a part of one") {
    VideoFeed f;
    const std::vector<Time> all(484, Clock::now());
    std::vector<Time> ends(484);
    std::fill_n(ends.begin(), 4, all[0]), std::fill_n(ends.end() - 4, 4, all[0]);
    const auto field = [&](uint32_t n, const std::vector<Time> &lines) { f.write_field(reinterpret_cast<const uint8_t *>(fill(720, 484, n).data()), 720, 484, lines); };
    Reader r;
    uint32_t n = 1;
    field(n, all);
    CHECK(r.read(f) == VRX_ROWS_NEW);
    // The list of capture times grows 1, 2, 4 ... 512 while the lines are copied: ten moments when the next field may come
    for (int moment = 1; moment <= 10; moment++) {
        field(++n, all);
        const uint64_t before = r.seen;
        std::vector<Time> captured;
        const uint32_t old = n;
        in_the_middle.run = [&] { field(++n, ends); };
        in_the_middle.countdown = moment;
        const auto result = f.read(r.seen, r.pixels.data(), 720 * 4, r.rows, &captured);
        in_the_middle.countdown = 0;
        CHECK(n == old + 1 && r.pixel(0, 0) == old);  // it came after the first line was copied
        CHECK(result == VRX_ROWS_NONE && r.seen == before);
        CHECK(r.read(f) == VRX_ROWS_NEW && r.pixel(5, 0) == n && r.pixel(5, 200) == old && r.pixel(5, 483) == n);
    }

    std::vector<Time> some(484);  // lines that have not come stay as they were
    std::fill(some.begin() + 100, some.begin() + 200, Clock::now());
    f.write_field(reinterpret_cast<const uint8_t *>(fill(720, 484, 7).data()), 720, 484, some);
    CHECK(r.read(f) == VRX_ROWS_NEW && r.rows.y0 == 100 && r.rows.y1 == 200);
    CHECK(r.pixel(5, 99) == n - 1 && r.pixel(5, 100) == 7 && r.pixel(5, 199) == 7 && r.pixel(5, 200) == n - 1);
    f.write_field(reinterpret_cast<const uint8_t *>(fill(720, 576, 9).data()), 720, 576, std::vector<Time>(576, Clock::now()));
    CHECK(r.read(f) == VRX_ROWS_NEW && r.rows.height == 576 && r.pixel(5, 575) == 9);
}

TEST("a too large or empty frame is not accepted") {
    VideoFeed f;
    Reader r;
    write(f, VideoFeed::kMaxWidth + 2, 10, 0, 10, 1);
    write(f, 720, 576, 5, 5, 1);
    CHECK(r.read(f) == VRX_ROWS_NONE);
}

TEST("lines stay whole while decode and render work at the same time") {
    VideoFeed f;
    std::atomic<bool> done{false};
    std::thread writer([&] {
        for (uint32_t n = 1; n <= 400; n++)
            for (uint32_t y = 0; y < 484; y += 44) write(f, 720, 484, y, y + 44, n);
        done = true;
    });
    Reader r;
    int torn = 0, back = 0;
    uint32_t reads = 0;
    std::vector<uint32_t> last(484);
    while (!done || r.read(f) == VRX_ROWS_NEW) {
        if (r.read(f) != VRX_ROWS_NEW) continue;
        reads++;
        for (uint32_t y = r.rows.y0; y < r.rows.y1; y++) {
            back += r.pixel(0, y) < last[y];
            last[y] = r.pixel(0, y);
            for (uint32_t x = 1; x < 720; x += 97) torn += r.pixel(x, y) != last[y];
        }
    }
    writer.join();
    CHECK(reads > 10);
    CHECK(back == 0);
    CHECK(torn == 0);
    r.read(f);
    CHECK(r.pixel(0, 0) == 400 && r.pixel(719, 483) == 400);
}
