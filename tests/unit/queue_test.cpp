// SPDX-License-Identifier: GPL-2.0-only
#include "pipeline/aged_queue.h"

#include <thread>

#include "check.h"
#include "pipeline/signal_watch.h"
#include "platform/threads.h"
#include "source/threaded_source.h"

using namespace std::chrono_literals;
using namespace vrx;

namespace {
struct Block {
    int id = 0, lost = 0;
    Time captured{};
    void follow(const Block &gone) { lost += gone.lost + 1; }
};
const std::atomic<bool> kGo{false};
}  // namespace

TEST("stale blocks are dropped, and the next one knows how many") {
    AgedQueue<Block> q(20ms, 4ms);
    const Time now = Clock::now();
    q.push({1, 0, now - 90ms});
    q.push({2, 2, now - 60ms});
    q.push({3, 0, now - 5ms});
    Block b;
    CHECK(q.pop(b, 0ms, false, kGo));
    CHECK(b.id == 3 && b.lost == 4);
    CHECK(q.lost() == 2);
}

TEST("the newest block stays, even if it is old") {
    AgedQueue<Block> q(20ms, 4ms);
    q.push({1, 0, Clock::now() - 500ms});
    Block b;
    CHECK(q.pop(b, 0ms, false, kGo) && b.id == 1);
    CHECK(!q.pop(b, 1ms, false, kGo));
}

TEST("the order is kept, fresh data is not dropped") {
    AgedQueue<Block> q(20ms, 4ms);
    for (int i = 0; i < 50; i++) q.push({i, 0, Clock::now()});
    Block b;
    bool in_order = true;
    for (int i = 0; i < 50; i++) in_order &= q.pop(b, 0ms, false, kGo) && b.id == i && b.lost == 0;
    CHECK(in_order);
}

TEST("the lossless mode waits for the reader") {
    AgedQueue<Block> q(20ms, 4ms);
    std::thread writer([&] {
        for (int i = 0; i < 200; i++) q.push_waiting({i, 0, Clock::now() - 1s}, 4, kGo);
    });
    Block b;
    bool in_order = true;
    for (int i = 0; i < 200; i++) in_order &= q.pop(b, 1s, true, kGo) && b.id == i;
    writer.join();
    CHECK(in_order && q.lost() == 0);
}

TEST("age limit: a short pause does not change it, a constant CPU shortage lowers it") {
    AgeLimit limit(20ms, 4ms);
    Time t = Clock::now();
    const auto run = [&](std::chrono::milliseconds time, Clock::duration age) {
        for (const Time end = t + time; t < end; t += 1ms) limit.now(t, age);
    };
    run(1s, 500us);
    CHECK(limit.limit() == 20ms);
    run(300ms, 15ms);  // host pause
    CHECK(limit.limit() == 20ms);
    run(100ms, 500us);
    run(2s, 19ms);  // the reader cannot keep up
    CHECK(limit.limit() == 4ms);
    run(300ms, 500us);
    CHECK(limit.standing());
    run(700ms, 500us);  // keeps up again
    CHECK(limit.limit() == 20ms);
}

TEST("age limit: after a scan the first block is already old, but that is not lagging") {
    AgeLimit limit(20ms, 4ms);
    Time t = Clock::now();
    const auto run = [&](std::chrono::milliseconds time) {
        bool stood = false;
        for (const Time end = t + time; t < end; t += 1ms) limit.now(t, 500us), stood |= limit.standing();
        return stood;
    };
    CHECK(!run(1s));
    limit.now(t += 2500ms, 15ms);
    CHECK(limit.limit() == 20ms && !run(2s));
}

TEST("the reader cannot keep up: the queue says so, expensive processing turns off for a minute") {
    AgedQueue<Block> q(20ms, 4ms);
    SpareCpu spare;
    CHECK(spare.enough(Clock::now(), q.behind()));
    Block b;
    Time next = Clock::now();  // a block every millisecond by the clock: sleep_for on Windows may take longer than 15 ms
    for (const Time end = next + 25s; Clock::now() < end && !q.behind();) {  // takes 1.1 s, the rest is for the pauses of a cloud Mac
        for (; next <= Clock::now(); next += 1ms) q.push({1, 0, next});
        q.pop(b, 0ms, false, kGo);
        platform::sleep_until(Clock::now() + 12ms);
    }
    CHECK(q.behind());
    const Time t = Clock::now();
    CHECK(!spare.enough(t, true));
    CHECK(!spare.enough(t + 59s, false));
    CHECK(spare.enough(t + 60s, false));
}

TEST("a slow source skips banks instead of handing out stale ones") {
    Pacer pacer(0.001, true);
    double oldest = 0;
    uint32_t lost = 0;
    for (const Time end = Clock::now() + 600ms; Clock::now() < end;) {
        uint32_t skipped = 0;
        const Time captured = pacer.next(skipped);
        oldest = std::max(oldest, milliseconds(Clock::now() - captured));
        lost += skipped;
        std::this_thread::sleep_for(3ms);  // work longer than the bank itself
    }
    CHECK(lost > 100);
    CHECK(oldest < 50);  // with a margin for a busy CPU
}

TEST("the signal is there at once, disappears after 250 ms without sync") {
    SignalWatch w;
    Time t = Clock::now();
    CHECK(!w.update(t, 0, false));
    CHECK(!w.update(t, 0.4f, true));  // the decoder's "snow"
    CHECK(w.update(t += 1ms, 40, true));
    CHECK(w.update(t += 200ms, 0.4f, true));
    CHECK(!w.update(t += 60ms, 0.4f, true));
    CHECK(!w.update(t += 1ms, 1.9f, true));
    CHECK(w.update(t += 1ms, 5, true));
}

TEST("the signal disappears after 250 ms without frames") {
    SignalWatch w;
    Time t = Clock::now();
    CHECK(w.update(t, 40, true));
    CHECK(w.update(t += 240ms, 40, false));
    CHECK(!w.update(t += 20ms, 40, false));
}
