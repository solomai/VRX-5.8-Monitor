// SPDX-License-Identifier: GPL-2.0-only
// Rules of reception from an adapter, on a substitute adapter: it can be pulled out, left on USB 2, taken by another program or broken.
#include <atomic>
#include <mutex>
#include <optional>
#include <random>
#include <thread>

#include "check.h"
#include "pipeline/gain.h"
#include "platform/threads.h"
#include "session/session.h"
#include "session/usb_rules.h"
#include "source/adapter_source.h"
#include "source/sim_signal.h"
#include "test_log.h"

using namespace std::chrono_literals;
using namespace vrx;

namespace {

// State of the "hardware". The test changes it in the middle of work.
struct World {
    std::mutex mutex;
    bool plugged = true, usb3 = true, port_usb3 = true, says_tried = false, silent = false, gone = false;
    bool pair = false;  // a second adapter in the next socket, on USB 3
    std::atomic<int> opening_ms{10};
    vrx_error access = VRX_ERROR_NONE, opening = VRX_ERROR_NONE;
    std::optional<Time> back;  // when it appears again after switching
    bool back_usb3 = false, returns = true;
    vrx_error back_access = VRX_ERROR_NONE;  // Android: after switching this is a new device, and the permission is new too
    int ways = 2, works_from = 0;            // how many ways there are to switch to USB 3 and which one works
    int requests = 0, forced = 0, over = 0, opens = 0;
    uint32_t restarts = 0;
    std::string fault;
    double lose = 0;
    bool late = false;  // banks arrive in batches and are already old: the CPU cannot keep up
    bool real_signal = false;
    std::atomic<double> freq{0};
    std::atomic<float> gain{0};
    std::atomic<bool> fast{true};
    std::atomic<int> steps{0};

    void with(const std::function<void()> &change) {
        std::lock_guard lock(mutex);
        change();
    }
    void settle() {
        if (back && Clock::now() >= *back) plugged = true, usb3 = back_usb3, access = back_access, back.reset();
    }
};

class FakeRadio final : public Radio {
public:
    explicit FakeRadio(std::shared_ptr<World> world) : w_(std::move(world)) {}
    ~FakeRadio() override { close(); }

    std::vector<UsbAdapter> list() override {
        std::lock_guard lock(w_->mutex);
        w_->settle();
        if (!w_->plugged) return {};
        std::vector<UsbAdapter> all{{1, w_->usb3 ? "13" : "1", w_->usb3}};
        if (w_->pair) all.push_back({1, "14", true});
        return all;
    }
    vrx_error check(const UsbAdapter &) override {
        std::lock_guard lock(w_->mutex);
        return w_->access;
    }
    Usb3 to_usb3(const UsbAdapter &, int attempt) override {
        std::lock_guard lock(w_->mutex);
        if (attempt >= w_->ways) return w_->over++, Usb3::Over;
        w_->requests++, w_->forced += attempt > 0;
        if (w_->says_tried && !attempt) return Usb3::Stayed;
        log::detail("adapter: step " + std::to_string(attempt));  // the real one tells more
        w_->plugged = false, w_->back = w_->returns ? std::optional(Clock::now() + 60ms) : std::nullopt, w_->back_usb3 = w_->port_usb3 && attempt >= w_->works_from;
        return Usb3::Left;
    }
    vrx_error open(const UsbAdapter &, const RadioSettings &settings) override {
        std::this_thread::sleep_for(std::chrono::milliseconds(w_->opening_ms));
        std::lock_guard lock(w_->mutex);
        log::details(w_->opening != VRX_ERROR_NONE);
        w_->opens++, restarts_then_ = w_->restarts;
        if (w_->opening == VRX_ERROR_NONE) apply(settings);
        return w_->opening;
    }
    void close() override {
        stop_ = true;
        if (thread_.joinable()) thread_.join();
    }
    void start(BankSink sink) override {
        stop_ = false;
        thread_ = std::thread([this, sink = std::move(sink)] {
            std::optional<SimSignal> signal;
            std::vector<uint64_t> words(kBankSamples);
            std::mt19937 random(3);
            std::uniform_real_distribution<double> chance;
            BankInfo info{.sample_rate = 40e6, .paths = 2, .gain_db = 30};
            info.run = ++runs_;
            for (Time next = Clock::now(); !stop_; next += 205us) {
                std::this_thread::sleep_until(next);
                double lose;
                bool late;
                {
                    std::lock_guard lock(w_->mutex);
                    if (w_->silent || w_->gone || !w_->plugged) continue;
                    lose = w_->lose, late = w_->late;
                    if (w_->real_signal && !signal) signal.emplace(false);
                }
                info.sample_rate = w_->fast ? 40e6 : 20e6, info.centre_hz = w_->freq, info.gain_db = w_->gain, info.captured = Clock::now();
                if (signal) signal->next(words.data(), words.size(), {.snr_db = 30});
                if (chance(random) < lose) {
                    info.lost++;
                    continue;
                }
                if (late) info.captured -= 100ms;
                for (int k = 0; k < (late ? 6 : 1); k++) sink(words.data(), words.size(), info), info.lost = 0;
            }
        });
    }
    void set(const RadioSettings &settings) override { apply(settings); }
    Status status() override {
        std::lock_guard lock(w_->mutex);
        return {.gone = w_->gone || !w_->plugged, .restarts = w_->restarts - restarts_then_, .fault = w_->fault};
    }

private:
    void apply(const RadioSettings &s) { w_->freq = s.freq_hz, w_->gain = s.gain_db, w_->fast = s.fast, w_->steps = static_cast<int>(s.steps.size()); }
    const std::shared_ptr<World> w_;
    std::atomic<bool> stop_{false};
    uint32_t runs_ = 0, restarts_then_ = 0;  // the real one also counts restarts from its opening
    std::thread thread_;
};

constexpr AdapterSource::Times kQuick{.look = 5ms, .poll = 10ms, .back = 200ms, .settle = 80ms, .silent = 60ms, .pause = 600ms};

struct Rig {
    std::shared_ptr<World> world = std::make_shared<World>();
    std::atomic<int> banks{0};
    std::unique_ptr<AdapterSource> source;
    explicit Rig(const std::function<void(World &)> &prepare = {}, const AdapterSource::Times &times = kQuick) {
        if (prepare) prepare(*world);
        source = std::make_unique<AdapterSource>(std::make_unique<FakeRadio>(world), RadioSettings{}, times);
        source->start([this](const uint64_t *, size_t, const BankInfo &) { banks++; }, [] {});
    }
    bool reaches(vrx_link link, vrx_error error = VRX_ERROR_NONE, std::chrono::milliseconds time = 3s) {
        for (const Time end = Clock::now() + time; Clock::now() < end; std::this_thread::sleep_for(1ms))
            if (const SourceStatus s = source->status(); s.link == link && s.error == error) return true;
        const SourceStatus s = source->status();
        std::printf("  state %d, error %d\n", s.link, s.error);
        return false;
    }
    int count(int World::*what) {
        std::lock_guard lock(world->mutex);
        return (*world).*what;
    }
};

}  // namespace

namespace {

// Several adapters, each in its own socket: in USB 2 and USB 3 modes these are different ports. Whose stream runs is visible from the bank frequency.
struct Socket {
    std::string usb2, usb3;
    bool plugged = true, fast = false;
    std::optional<Time> back{};  // switches to USB 3 or gets reset
};
struct Table {
    std::mutex mutex;
    std::vector<Socket> sockets;
    std::string open;
};
class TableRadio final : public Radio {
public:
    explicit TableRadio(std::shared_ptr<Table> table) : t_(std::move(table)) {}
    ~TableRadio() override { close(); }
    std::vector<UsbAdapter> list() override {
        std::lock_guard lock(t_->mutex);
        std::vector<UsbAdapter> all;
        for (Socket &s : t_->sockets) {
            if (s.back && Clock::now() >= *s.back) s.back.reset();
            if (s.plugged && !s.back) all.push_back({1, s.fast ? s.usb3 : s.usb2, s.fast});
        }
        return all;
    }
    vrx_error check(const UsbAdapter &) override { return VRX_ERROR_NONE; }
    Usb3 to_usb3(const UsbAdapter &a, int) override {
        std::lock_guard lock(t_->mutex);
        for (Socket &s : t_->sockets)
            if (!s.fast && s.usb2 == a.port) s.fast = true, s.back = Clock::now() + 40ms;
        return Usb3::Left;
    }
    vrx_error open(const UsbAdapter &a, const RadioSettings &) override {
        std::lock_guard lock(t_->mutex);
        t_->open = a.port;
        return VRX_ERROR_NONE;
    }
    void close() override {
        stop_ = true;
        if (thread_.joinable()) thread_.join();
    }
    void start(BankSink sink) override {
        stop_ = false;
        thread_ = std::thread([this, sink = std::move(sink)] {
            const std::vector<uint64_t> words(64);
            for (; !stop_; std::this_thread::sleep_for(1ms))
                if (!status().gone) sink(words.data(), words.size(), {});
        });
    }
    void set(const RadioSettings &) override {}
    Status status() override {
        std::lock_guard lock(t_->mutex);
        for (const Socket &s : t_->sockets)
            if ((s.fast ? s.usb3 : s.usb2) == t_->open && s.plugged && !s.back) return {};
        return {.gone = true};
    }

private:
    const std::shared_ptr<Table> t_;
    std::atomic<bool> stop_{false};
    std::thread thread_;
};

struct TwoRig {
    std::shared_ptr<Table> table = std::make_shared<Table>();
    std::unique_ptr<AdapterSource> source;
    explicit TwoRig(std::vector<Socket> sockets, const std::string &wanted = "") {
        table->sockets = std::move(sockets);
        auto times = kQuick;
        times.list = 20ms;
        source = std::make_unique<AdapterSource>(std::make_unique<TableRadio>(table), RadioSettings{}, times);
        source->choose(wanted);
        source->start([](const uint64_t *, size_t, const BankInfo &) {}, [] {});
    }
    void change(size_t socket, const std::function<void(Socket &)> &what) {
        std::lock_guard lock(table->mutex);
        what(table->sockets[socket]);
    }
    // Works with exactly this port
    bool on(const std::string &port, std::chrono::milliseconds time = 3s) {
        for (const Time end = Clock::now() + time; Clock::now() < end; std::this_thread::sleep_for(1ms)) {
            if (source->status().link != VRX_LINK_RUNNING) continue;
            std::lock_guard lock(table->mutex);
            if (table->open == port) return true;
        }
        std::printf("  %s works, not %s\n", table->open.c_str(), port.c_str());
        return false;
    }
    std::string wanted() const {
        for (const auto &a : source->adapters())
            if (a.wanted) return a.id;
        return "";
    }
    bool lists(size_t n) const {
        for (const Time end = Clock::now() + 2s; Clock::now() < end; std::this_thread::sleep_for(5ms))
            if (source->adapters().size() == n) return true;
        return false;
    }
};
const Socket kLeft{"1", "11"}, kRight{"2", "12"};

}  // namespace

TEST("A5: the chosen adapter replaces the current one, and its port is remembered in both USB modes") {
    TwoRig r({kLeft, kRight});
    CHECK(r.on("11") && r.source->adapters().size() == 2 && r.wanted().empty());
    r.source->choose("1-2");  // still on USB 2: it will switch to USB 3 first
    CHECK(r.on("12"));
    CHECK(r.wanted() == "1-2 1-12");
    const auto all = r.source->adapters();
    CHECK(all.size() == 2 && all[0].id == "1-1 1-11" && !all[0].used && all[1].used && all[1].usb.usb3);
    CHECK(r.source->status().moves == 1);  // switching to USB 3 does not change the socket

    // A new run: both on USB 2 again, and the choice is the same
    TwoRig next({kLeft, kRight}, "1-2 1-12");
    CHECK(next.on("12") && next.wanted() == "1-2 1-12");
    // Or both already on USB 3
    TwoRig fast({{"1", "11", true, true}, {"2", "12", true, true}}, "1-2 1-12");
    CHECK(fast.on("12"));
}

TEST("A5: the chosen one is absent, then the present one works, and the choice stays") {
    TwoRig r({kLeft, kRight}, "1-2 1-12");
    CHECK(r.on("12"));
    r.change(1, [](Socket &s) { s.plugged = false; });
    CHECK(r.on("11"));
    CHECK(r.lists(1));
    r.change(1, [](Socket &s) { s.plugged = true, s.fast = false; });
    CHECK(r.lists(2));
    r.source->tune({.freq_hz = 5800e6});
    std::this_thread::sleep_for(60ms);
    CHECK(r.on("11"));  // does not jump back by itself, even when the channel changes: there is already a picture
    r.source->choose("1-2 1-12");  // the same choice once more
    CHECK(r.on("12"));
}

TEST("A5: while the chosen one moves to USB 3 or resets, another one is not taken") {
    TwoRig r({{"1", "11", true, true}, kRight}, "1-2");
    CHECK(r.on("12"));
    CHECK(r.wanted() == "1-2 1-12");
    r.change(1, [](Socket &s) { s.back = Clock::now() + 50ms; });
    std::this_thread::sleep_for(20ms);
    CHECK(r.on("12"));
    bool jumped = false;
    for (int k = 0; k < 100; k++, std::this_thread::sleep_for(1ms)) {
        std::lock_guard lock(r.table->mutex);
        jumped |= r.table->open == "11";
    }
    CHECK(!jumped);
}

TEST("no adapter, then it was connected") {
    Rig r([](World &w) { w.plugged = false; });
    CHECK(r.reaches(VRX_LINK_WAITING, VRX_ERROR_NO_ADAPTER));
    r.world->with([&] { r.world->plugged = true; });
    CHECK(r.reaches(VRX_LINK_RUNNING));
    CHECK(r.banks > 0 && r.count(&World::requests) == 0);
}

TEST("USB 2: moves to USB 3 by itself with one request") {
    Rig r([](World &w) { w.usb3 = false; });
    CHECK(r.reaches(VRX_LINK_RUNNING));
    CHECK(r.count(&World::requests) == 1 && r.count(&World::forced) == 0);
    CHECK(r.source->status().restarts == 0);
}

TEST("after the move to USB 3 permission is needed again: says so at once, not when the time to come back runs out") {
    auto times = kQuick;
    times.back = 60s;
    Rig r([](World &w) { w.usb3 = false, w.back_access = VRX_ERROR_NO_ACCESS; }, times);
    CHECK(r.reaches(VRX_LINK_WAITING, VRX_ERROR_NO_ACCESS));
    CHECK(r.count(&World::opens) == 0);
    r.world->with([&] { r.world->access = VRX_ERROR_NONE; });
    CHECK(r.reaches(VRX_LINK_RUNNING));
    CHECK(r.count(&World::requests) == 1);
}

TEST("after power-on the chip says it already tried: the second request is forced") {
    Rig r([](World &w) { w.usb3 = false, w.says_tried = true; });
    CHECK(r.reaches(VRX_LINK_RUNNING));
    CHECK(r.count(&World::requests) == 2 && r.count(&World::forced) == 1);
}

TEST("USB 3 does not come up the first time: keeps trying while there are ways") {
    Rig r([](World &w) { w.usb3 = false, w.ways = 4, w.works_from = 2; });
    CHECK(r.reaches(VRX_LINK_RUNNING));
    CHECK(r.count(&World::requests) == 3 && r.count(&World::over) == 0);
}

TEST("a port without USB 3: two attempts, then an explanation, and after reconnecting everything from the start") {
    Rig r([](World &w) { w.usb3 = false, w.port_usb3 = false; });
    CHECK(r.reaches(VRX_LINK_WAITING, VRX_ERROR_USB2));
    std::this_thread::sleep_for(150ms);
    CHECK(r.count(&World::requests) == 2 && r.count(&World::over) == 1);  // does not switch endlessly and does not repeat the same thing in the log
    r.world->with([&] { r.world->plugged = false; });
    CHECK(r.reaches(VRX_LINK_WAITING, VRX_ERROR_NO_ADAPTER));
    r.world->with([&] { r.world->plugged = r.world->port_usb3 = true; });
    CHECK(r.reaches(VRX_LINK_RUNNING));
}

TEST("a port without USB 3: the explanation comes back after another program held the adapter for a while") {
    Rig r([](World &w) { w.usb3 = false, w.port_usb3 = false; });
    CHECK(r.reaches(VRX_LINK_WAITING, VRX_ERROR_USB2));
    r.world->with([&] { r.world->access = VRX_ERROR_BUSY; });
    CHECK(r.reaches(VRX_LINK_WAITING, VRX_ERROR_BUSY));
    r.world->with([&] { r.world->access = VRX_ERROR_NONE; });
    CHECK(r.reaches(VRX_LINK_WAITING, VRX_ERROR_USB2));
    CHECK(r.count(&World::requests) == 2 && r.count(&World::opens) == 0);  // without new attempts to switch
}

TEST("no driver, no permission or the adapter is busy: the reason is named, then it starts by itself") {
    for (const vrx_error error : {VRX_ERROR_NO_DRIVER, VRX_ERROR_NO_ACCESS, VRX_ERROR_BUSY}) {
        Rig r([&](World &w) { w.access = error; });
        CHECK(r.reaches(VRX_LINK_WAITING, error));
        CHECK(r.count(&World::opens) == 0);
        r.world->with([&] { r.world->access = VRX_ERROR_NONE; });
        CHECK(r.reaches(VRX_LINK_RUNNING));
    }
}

TEST("just connected: while the OS installs the driver, no error is shown") {
    auto times = kQuick;
    times.settle = 60s;
    Rig r([](World &w) { w.access = VRX_ERROR_NO_DRIVER; }, times);
    std::this_thread::sleep_for(20ms);
    CHECK(r.source->status().link == VRX_LINK_OPENING);
    r.world->with([&] { r.world->access = VRX_ERROR_NONE; });
    CHECK(r.reaches(VRX_LINK_RUNNING));
}

TEST("unplugged and plugged back, also on USB 2 after sleep: reception recovers by itself") {
    Rig r;
    for (const bool usb3 : {true, false}) {
        CHECK(r.reaches(VRX_LINK_RUNNING));
        r.world->with([&] { r.world->plugged = false; });
        CHECK(r.reaches(VRX_LINK_RESTARTING));
        r.world->with([&] { r.world->plugged = true, r.world->usb3 = usb3; });
        CHECK(r.reaches(VRX_LINK_RUNNING));
    }
    CHECK(r.source->status().restarts == 2);
    r.world->with([&] { r.world->plugged = false; });
    CHECK(r.reaches(VRX_LINK_WAITING, VRX_ERROR_NO_ADAPTER));
}

TEST("the stream hung: 'restarting' and back, the adapter is not opened again") {
    Rig r;
    CHECK(r.reaches(VRX_LINK_RUNNING));
    r.world->with([&] { r.world->silent = true; });
    CHECK(r.reaches(VRX_LINK_RESTARTING));
    r.world->with([&] { r.world->silent = false, r.world->restarts = 1; });
    CHECK(r.reaches(VRX_LINK_RUNNING));
    std::this_thread::sleep_for(50ms);
    CHECK(r.count(&World::opens) == 1 && r.source->status().restarts == 1);
}

TEST("scanning: a pause between steps is not a restart, a hung stream is") {
    Rig r;
    CHECK(r.reaches(VRX_LINK_RUNNING));
    RadioSettings round;
    round.steps = {{5350e6, 30}, {5370e6, 30}}, round.step_s = 0.014, round.plan = 1;
    r.source->tune(round);
    const auto applied = [&](int steps) {
        for (int ms = 0; ms < 3000 && r.world->steps != steps; ms++) std::this_thread::sleep_for(1ms);
        return r.world->steps == steps;
    };
    CHECK(applied(2));
    const Time began = Clock::now();
    r.world->with([&] { r.world->silent = true; });
    CHECK(r.reaches(VRX_LINK_RESTARTING));
    CHECK(Clock::now() - began > 400ms);  // well over the limit for viewing
    r.world->with([&] { r.world->silent = false; });
    CHECK(r.reaches(VRX_LINK_RUNNING));
    r.source->tune({});  // back to viewing: the short limit again
    CHECK(applied(0));
    const Time viewing = Clock::now();
    r.world->with([&] { r.world->silent = true; });
    CHECK(r.reaches(VRX_LINK_RESTARTING));
    CHECK(Clock::now() - viewing < 550ms);
}

TEST("log: pauses while scanning, in one line with the gains") {
    TestLog log("pauses");
    AdapterSource::Times times = kQuick;  // a busy PC also holds the substitute stream for dozens of ms
    times.silent = 250ms, times.pause = 3s, times.sum = 700ms, times.slow = 600ms;
    Rig r({}, times);
    CHECK(r.reaches(VRX_LINK_RUNNING));
    RadioSettings round;
    round.steps = {{5350e6, 30}, {5370e6, 12}, {5390e6, 12}, {5410e6, 30}}, round.step_s = 0.014, round.plan = 1;
    r.source->tune(round);
    const auto pause = [&](std::chrono::milliseconds time = 400ms) {
        r.world->with([&] { r.world->silent = true; });
        platform::sleep_until(Clock::now() + time);  // an ordinary sleep on macOS is up to 100 ms longer
        r.world->with([&] { r.world->silent = false; });
        std::this_thread::sleep_for(50ms);
    };
    std::this_thread::sleep_for(300ms);
    pause();
    r.source->tune({});
    std::this_thread::sleep_for(50ms);
    CHECK(!log.has("pause"));  // neither a steady scan nor a single short pause has anything to tell
    r.source->tune(round);
    std::this_thread::sleep_for(50ms);
    pause(800ms);
    round.plan = 2;
    r.source->tune(round);
    r.source->tune({});  // the scan is over: the line does not wait for its time
    CHECK(log.gets("scan: 1 pause, the longest 0."));
    CHECK(log.gets(" s, gain 12-30 dB, parts in a round 3, new rounds "));
    round.plan = 3;
    r.source->tune(round);
    std::this_thread::sleep_for(50ms);
    for (int k = 0; k < 2; k++) pause();
    CHECK(log.gets("scan: 2 pauses, the longest 0."));  // still scanning
    CHECK(!log.has("restarting"));
}

TEST("log: the switch to USB 3 is one line, its steps are there only if it fails") {
    TestLog log("usb3");
    {
        Rig r([](World &w) { w.usb3 = false; });
        CHECK(r.reaches(VRX_LINK_RUNNING));
        CHECK(log.gets("  adapter: from 1-1 to 1-13, USB 3\n") && !log.has("not come back") && !log.has("details: "));
    }
    {
        Rig r([](World &w) { w.usb3 = false, w.works_from = 1; });
        CHECK(r.reaches(VRX_LINK_RUNNING));
        CHECK(log.gets("  adapter: from 1-1 to 1-13, USB 3, try 2\n") && !log.has("details: "));
    }
    Rig r([](World &w) { w.usb3 = false, w.returns = false; });
    CHECK(log.gets("  adapter: has not come back after the switch to USB 3\n") && log.gets("  details: the last 1:\n"));
    CHECK(log.count("  adapter: step 0\n") == 1 && r.reaches(VRX_LINK_WAITING, VRX_ERROR_NO_ADAPTER));
    CHECK(log.count("has not come back") == 1);
}

TEST("log: why the stream started again and why it stopped") {
    TestLog log("faults");
    Rig r;
    CHECK(r.reaches(VRX_LINK_RUNNING));
    CHECK(!log.has("fault"));
    // A quick restart: the "restarting" state did not have time to appear, but the reason is there
    r.world->with([&] { r.world->restarts = 1, r.world->fault = "stream fault (restarting): no data for 100 ms"; });
    CHECK(log.gets("  adapter: stream fault (restarting): no data for 100 ms\n"));
    std::this_thread::sleep_for(60ms);
    const std::string once = log.text();
    CHECK(once.find("no data", once.find("no data") + 1) == std::string::npos);  // the state is queried 50 times a second, the line is one
    r.world->with([&] { r.world->restarts = 4, r.world->fault = "stream fault (restarting): CPU stopped"; });
    CHECK(log.gets("CPU stopped, 3 restarts\n"));
    r.world->with([&] { r.world->gone = true, r.world->fault = "re-open after stream faults failed: busy"; });
    CHECK(log.gets("  adapter: re-open after stream faults failed: busy\n"));
    r.world->with([&] { r.world->gone = false; });
}

TEST("log: settings in one line, changes separately, everything written out on close") {
    TestLog log("settings");
    {
        Session session({.radio = [] { return std::make_unique<FakeRadio>(std::make_shared<World>()); },
                         .writer = [](const std::string &, const BankInfo &) -> std::unique_ptr<IqWriter> { throw std::runtime_error("no such folder"); }});
        session.send({.type = VRX_COMMAND_PICTURE, .picture = {.antenna = VRX_ANTENNA_COMBINED, .comb = 1, .saturation = 0.25f}});
        session.send({.type = VRX_COMMAND_INTERVAL, .interval_s = 15});
        session.send({.type = VRX_COMMAND_ADAPTER});
        // There is no source yet, and the line appears by itself
        CHECK(log.gets("  pipeline: receivers both, comb on, noise filter off, sparkles off, "));
        CHECK(log.has("saturation 0.25\n") && log.has("  settings: search every 15 s, adapter any\n"));
        session.send({.type = VRX_COMMAND_OPEN, .source = VRX_SOURCE_ADAPTER, .radio = {.freq_hz = 5880e6, .rate = VRX_RATE_20, .manual_gain = 1, .gain_db = 12}});
        CHECK(log.gets("  pipeline: rate 20 MS/s, gain 12 dB\n"));
        session.send({.type = VRX_COMMAND_RECORD_IQ, .path = "x"});
        CHECK(log.gets("  IQ record: no such folder\n"));
        for (int k = 0; k < 200 && session.state().link != VRX_LINK_RUNNING; k++) std::this_thread::sleep_for(5ms);
        CHECK(log.gets("  mode: closed -> viewing R7, channel chosen\n"));
        // After the source is closed nothing else happens, yet the line still appears
        session.send({.type = VRX_COMMAND_CLOSE});
        CHECK(log.gets("  mode: viewing R7 -> closed, source closed\n", 1s));
        session.send({.type = VRX_COMMAND_INTERVAL, .interval_s = 60});
        CHECK(log.gets("  settings: search every 15 s -> 60 s\n", 500ms));  // at once
        session.send({.type = VRX_COMMAND_PICTURE, .picture = {.antenna = VRX_ANTENNA_COMBINED, .comb = 1, .saturation = 0.5f}});
        std::this_thread::sleep_for(50ms);  // the command was accepted, but the second of silence has not passed yet
        CHECK(!log.has("0.50"));
    }
    const std::string text = log.text();
    CHECK(text.find("  pipeline: saturation 0.25 -> 0.50\n") < text.find("  core: stopped\n"));
    CHECK(text.ends_with("  core: stopped\n"));
}

TEST("log: the settings that came right before the source are in the log before it opens") {
    TestLog log("order");
    {
        Session session({.radio = [] { return std::make_unique<FakeRadio>(std::make_shared<World>()); }});
        session.send({.type = VRX_COMMAND_PICTURE, .picture = {.antenna = VRX_ANTENNA_B, .weak_signal = 1}});
        session.send({.type = VRX_COMMAND_RECORDING, .recording = {.kbps = 8000, .before_s = 2}});
        session.send({.type = VRX_COMMAND_OPEN, .source = VRX_SOURCE_ADAPTER, .radio = {.freq_hz = 5900e6}});
        CHECK(log.gets("  adapter: running, after 0."));
        session.send({.type = VRX_COMMAND_CHANNEL, .channel = 7});
        CHECK(log.gets("  mode: viewing 5900 MHz -> viewing R8, channel chosen\n"));
    }
    const std::string text = log.text();
    const size_t mode = text.find("  mode: closed -> viewing 5900 MHz, "), pipeline = text.find("  pipeline: receivers B, "), settings = text.find("  settings: quality 8000 kb/s, pre-record 2 s\n");
    CHECK(mode < pipeline && pipeline < settings && settings < text.find("  adapter: opening\n") && text.find("weak signal on") < settings);
    CHECK(log.count("  mode: ") == 3 && text.find("  mode: viewing R8 -> closed, source closed\n") != std::string::npos);
}

TEST("log: a scan of auto search is there only if it changes something") {
    TestLog log("routine");
    {
        Session session;  // the synthetic air: R8 and, 5 dB weaker, R4
        const auto wait = [&](const std::function<bool(const vrx_state &)> &done) {
            for (const Time end = Clock::now() + 10s; Clock::now() < end; platform::sleep_until(Clock::now() + 5ms))
                if (done(session.state())) return true;
            return false;
        };
        const auto scanning = [](const vrx_state &s) { return s.scanning == VRX_SCAN_SEARCH; };
        const auto on = [&](int channel) { return wait([=](const vrx_state &s) { return !s.scanning && s.signal && s.channel == channel; }); };
        vrx_sim air{.pal = 0, .muted = 0, .snr_db = 30, .offset_hz = 0};
        session.send({.type = VRX_COMMAND_OPEN, .source = VRX_SOURCE_AIR, .sim = air, .channel = 7});
        CHECK(on(7));
        session.send({.type = VRX_COMMAND_INTERVAL, .interval_s = 2});
        session.send({.type = VRX_COMMAND_SEARCH, .search = true});
        CHECK(wait(scanning) && on(7));
        std::this_thread::sleep_for(400ms);  // changes are written 5 times a second
        // The user has turned it on, so the first scan is there. Of the others only those that have ended on another channel. Their
        // number depends on the computer: a simulator that lacks the processor loses data, and a scan does not hear what is there
        const auto ends = [&] { return log.count(", scan finished\n") + log.count(", stronger signal\n") + log.count(", transmitter found\n"); };
        const auto told = [&] { return log.count(", transmitters ") == ends() && log.count(" s after the scan\n") == ends(); };
        CHECK(ends() >= 1 && log.count("  mode: ") == 2 + ends() && told());
        for (int k = 0; k < 2; k++) CHECK(wait(scanning) && on(7));
        std::this_thread::sleep_for(400ms);
        CHECK(log.count(", scan finished\n") <= 1 && log.count("  mode: ") == 2 + ends() && told() && !log.has("  signal: lost"));
        // The transmitter goes off right after the scan has heard it
        CHECK(wait([](const vrx_state &s) { return s.scanning && s.scan_mhz > 5925; }));
        air.muted = 1, session.send({.type = VRX_COMMAND_SIM, .sim = air});
        CHECK(wait([](const vrx_state &s) { return s.scanning && !s.search_alive; }));
        CHECK(log.gets("  signal: lost, not back after the scan\n") && log.gets("  mode: viewing R8 (auto search) -> searching (auto search), no signal for 2 s\n"));
        CHECK(on(3) && !log.has(", time to scan\n"));
        // It is back and stronger: a single change, from channel to channel
        air.muted = 0, air.snr_db = 36, session.send({.type = VRX_COMMAND_SIM, .sim = air});
        CHECK(on(7) && log.gets("  mode: viewing R4 (auto search) -> viewing R8 (auto search), stronger signal\n"));
        std::this_thread::sleep_for(400ms);
        CHECK(ends() >= 3 && told());
    }
    CHECK(log.has("; scans without changes ") && !log.has("Wi-Fi 5"));
}

TEST("the adapter does not start: says so and does not give up") {
    Rig r([](World &w) { w.opening = VRX_ERROR_ADAPTER; });
    CHECK(r.reaches(VRX_LINK_WAITING, VRX_ERROR_ADAPTER));
    CHECK(r.count(&World::opens) >= 3);
    r.world->with([&] { r.world->opening = VRX_ERROR_NONE; });
    CHECK(r.reaches(VRX_LINK_RUNNING));
}

TEST("a new channel reaches the adapter, also while it is opening") {
    Rig r;
    r.source->tune({.freq_hz = 5917e6, .fast = false, .gain_db = 10});
    CHECK(r.reaches(VRX_LINK_RUNNING));
    std::this_thread::sleep_for(50ms);
    CHECK(r.world->freq == 5917e6 && !r.world->fast && r.world->gain == 10);
    r.source->tune({.freq_hz = 5658e6});
    std::this_thread::sleep_for(50ms);
    CHECK(r.world->freq == 5658e6 && r.world->fast);
}

TEST("scan: always 40 MS/s, after it the receiver returns to the channel") {
    auto world = std::make_shared<World>();
    Session session({.radio = [&] { return std::make_unique<FakeRadio>(world); }});
    const auto wait = [&](const std::function<bool()> &done) {
        for (int k = 0; k < 600 && !done(); k++) std::this_thread::sleep_for(5ms);
        return done();
    };
    const vrx_radio radio{.freq_hz = 5880e6, .rate = VRX_RATE_20, .manual_gain = 1, .gain_db = 12};
    session.send({.type = VRX_COMMAND_OPEN, .source = VRX_SOURCE_ADAPTER, .radio = radio});
    CHECK(wait([&] { return session.state().link == VRX_LINK_RUNNING; }));
    CHECK(wait([&] { return world->steps == 0 && !world->fast && world->gain == 12; }));
    session.send({.type = VRX_COMMAND_MAP, .map = true});
    CHECK(wait([&] { return world->steps == static_cast<int>(scan::kSteps) && world->fast && world->gain == scan::Gains::kMost; }));
    CHECK(session.state().scanning);
    session.send({.type = VRX_COMMAND_USB_CHECK});  // the port is checked only while viewing
    std::this_thread::sleep_for(50ms);
    CHECK(session.state().usb == VRX_USB_UNKNOWN);
    session.send({.type = VRX_COMMAND_MAP, .map = false});
    CHECK(wait([&] { return world->steps == 0 && !world->fast && world->gain == 12 && world->freq == 5880e6; }));
    CHECK(!session.state().scanning);
}

TEST("stopping does not wait for the adapter to appear") {
    Rig r([](World &w) { w.plugged = false; });
    CHECK(r.reaches(VRX_LINK_WAITING, VRX_ERROR_NO_ADAPTER));
    const Time t = Clock::now();
    r.source->stop();
    CHECK(Clock::now() - t < 100ms);
}

TEST("gain: converges from any start, rises to the limit on noise, does not swing on Wi-Fi bursts") {
    // input: the input level relative to full scale at 0 dB gain. The chip applies a change after 6 banks.
    const auto run = [](GainControl &control, float &gain, const std::function<float(int)> &input, int banks) {
        static Time now = Clock::now();
        float next = gain;
        int left = 0, changes = 0;
        for (int k = 0; k < banks; k++, now += 205us) {
            if (left > 0 && --left == 0) gain = next;
            const float level = std::min(input(k) + gain, 3.f);
            if (const auto better = control.update(now, level, gain)) next = *better, left = 6, changes++;
        }
        return changes;
    };
    for (const float start : {0.f, 30.f, 49.f})
        for (const float input : {-52.f, -40.f, -20.f}) {
            GainControl control;
            float gain = start;
            run(control, gain, [&](int) { return input; }, 5000);  // 1 s
            const float level = input + gain;
            CHECK(level > -18.5f && level < -5.5f);
            CHECK(run(control, gain, [&](int) { return input; }, 5000) == 0);  // then it stands still
        }
    GainControl control;
    float gain = 30;
    run(control, gain, [](int) { return -76.f; }, 5000);
    CHECK(gain > GainControl::kMax - 1.5f);
    // A transmitter was turned on nearby: the ADC comes out of overload within 20 ms
    run(control, gain, [](int) { return -20.f; }, 100);
    CHECK(gain - 20 < -5);
    // A 0.6 ms burst every 20 ms
    CHECK(run(control, gain, [](int k) { return k % 100 < 3 ? -10.f : -30.f; }, 10000) <= 2);
}

TEST("the bank level is counted by the stronger receiver") {
    std::vector<uint64_t> words(kBankSamples, pack_word(100, 0, 0, 1024));
    CHECK(std::abs(GainControl::level(words.data(), words.size(), 2) + 6.02f) < 0.1f);
    CHECK(std::abs(GainControl::level(words.data(), words.size(), 1) + 26.2f) < 0.1f);
}

TEST("40 → 20 MS/s: constant losses or frequent restarts, not single ones") {
    const auto seconds = [](RateRule &rule, UsbCount &count, Time &now, std::initializer_list<double> losses, uint32_t restarts = 0) {
        for (const double loss : losses) {
            count.banks += static_cast<uint64_t>(4883 * (1 - loss)), count.lost += static_cast<uint64_t>(4883 * loss), count.restarts += restarts;
            rule.update(now += 1s, true, count);
        }
    };
    Time now = Clock::now();
    UsbCount count;
    RateRule rule;
    rule.update(now, true, count);
    seconds(rule, count, now, {0, 0.5, 0, 0, 0, 0.3, 0, 0, 0.1, 0, 0.001, 0.001, 0.001, 0.01, 0.01});
    CHECK(rule.fast());
    seconds(rule, count, now, {0.05, 0.05, 0.05});
    CHECK(!rule.fast() && rule.why() == std::string("USB losses"));
    rule.slow();
    CHECK(rule.why() == std::string("USB losses"));  // the first reason is the real one
    seconds(rule, count, now, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0});
    CHECK(!rule.fast());  // back only on the user's request or a new open
    rule.reset();
    CHECK(rule.fast());
    seconds(rule, count, now, {0, 0, 0}, 1);
    CHECK(rule.fast());
    seconds(rule, count, now, {0, 0}, 1);
    CHECK(!rule.fast() && rule.why() == std::string("stream restarts"));
    rule.reset();
    rule.slow();  // the CPU cannot keep up, although the port has no remarks
    seconds(rule, count, now, {0, 0, 0});
    CHECK(!rule.fast() && rule.why() == std::string("the processor falls behind"));
}

TEST("port check: good, small losses, unusable, no stream") {
    const auto verdict = [](double loss, uint32_t restarts, bool stream) {
        UsbCheck check;
        Time now = Clock::now();
        UsbCount count{1000, 77, 5};
        check.start(now);
        for (int k = 0; k < 25 * 4 && check.running(); k++) {
            check.update(now += 250ms, stream && k > 3, count);
            count.banks += static_cast<uint64_t>(122000 * (1 - loss)), count.lost += static_cast<uint64_t>(122000 * loss);
            if (k == 20) count.restarts += restarts;
        }
        CHECK(!check.running());
        CHECK(!stream || std::abs(check.loss() - loss) < 0.001);
        return check.result();
    };
    CHECK(verdict(0, 0, true) == VRX_USB_GOOD);
    CHECK(verdict(0.005, 0, true) == VRX_USB_FAIR);
    CHECK(verdict(0, 1, true) == VRX_USB_FAIR);
    CHECK(verdict(0.05, 0, true) == VRX_USB_POOR);
    CHECK(verdict(0, 3, true) == VRX_USB_POOR);
    CHECK(verdict(0, 0, false) == VRX_USB_POOR);
}

namespace {
struct Air {  // a session with a substitute adapter and the real decoder
    std::shared_ptr<World> world = std::make_shared<World>();
    std::unique_ptr<Session> session;
    Air() {
        world->real_signal = true;
        session = std::make_unique<Session>(Hardware{.radio = [w = world] { return std::make_unique<FakeRadio>(w); }, .writer = {}});
    }
    void open(vrx_rate rate) {
        Command c;
        c.type = VRX_COMMAND_OPEN, c.source = VRX_SOURCE_ADAPTER, c.radio = {.freq_hz = 5917e6, .rate = static_cast<uint32_t>(rate)};
        session->send(c);
    }
    bool reaches(const std::function<bool(const vrx_state &)> &done, std::chrono::milliseconds time) {
        for (const Time end = Clock::now() + time; Clock::now() < end; std::this_thread::sleep_for(5ms))
            if (done(session->state())) return true;
        return false;
    }
};
}  // namespace

TEST("session: a picture from the adapter, losses move it to 20 MS/s, the port check runs at 40") {
    TestLog log("air");
    Air air;
    air.open(VRX_RATE_AUTO);
    CHECK(air.reaches([](const vrx_state &s) { return s.signal && s.link == VRX_LINK_RUNNING && s.standard == VRX_STANDARD_NTSC; }, 3s));
    CHECK(air.session->state().gain_db == 30);
    air.world->with([&] { air.world->lose = 0.1; });
    CHECK(air.reaches([&](const vrx_state &) { return !air.world->fast; }, 7s));
    CHECK(log.gets("  pipeline: rate 40 -> 20 MS/s, "));  // USB losses, but a busy computer may have been the first
    Command check;
    check.type = VRX_COMMAND_USB_CHECK;
    air.session->send(check);
    CHECK(air.reaches([&](const vrx_state &s) { return s.usb == VRX_USB_CHECKING && air.world->fast; }, 1s));
    CHECK(log.gets("  usb check: started\n"));
    Command close;
    air.session->send(close);
    CHECK(air.reaches([](const vrx_state &s) { return s.link == VRX_LINK_CLOSED && s.usb == VRX_USB_UNKNOWN; }, 1s));
    CHECK(log.gets("  usb check: cancelled\n"));
    CHECK(log.has("  problem: usb losses ") && !log.has("losses 0.0"));
    CHECK(log.count("  signal: NTSC, ") >= 1 && log.count(" s after the source opened\n") == 1);
}

TEST("N3: another port and a good port check bring 40 MS/s back for good") {
    TestLog log("port");  // of both sessions
    Air checked, moved;
    for (Air *const air : {&checked, &moved}) {
        air->world->real_signal = false, air->world->lose = 0.1;
        air->open(VRX_RATE_AUTO);
    }
    for (Air *const air : {&checked, &moved}) {
        CHECK(air->reaches([&](const vrx_state &) { return !air->world->fast; }, 9s));
        air->world->with([&] { air->world->lose = 0; });
    }
    Command check;
    check.type = VRX_COMMAND_USB_CHECK;
    checked.session->send(check);
    moved.world->with([&] { moved.world->plugged = false; });
    CHECK(moved.reaches([](const vrx_state &s) { return s.link == VRX_LINK_WAITING && s.error == VRX_ERROR_NO_ADAPTER; }, 6s));
    CHECK(!moved.world->fast);
    moved.world->with([&] { moved.world->plugged = true; });
    CHECK(moved.reaches([&](const vrx_state &s) { return s.link == VRX_LINK_RUNNING && moved.world->fast; }, 6s));
    // Under a sanitizer or next to someone else's build the CPU may really fall behind, then 20 MS/s is right
    float busy = 0;
    const auto watch = [&] { busy = std::max({busy, checked.session->state().cpu_losing, moved.session->state().cpu_losing}); };
    CHECK(checked.reaches([&](const vrx_state &s) { return watch(), s.usb == VRX_USB_GOOD; }, 25s));
    checked.reaches([&](const vrx_state &) { return watch(), false; }, 300ms);
    if (busy > 0) std::printf("      the CPU could not keep up (%.1f %%): whether 40 MS/s holds was not checked\n", 100 * busy);
    CHECK(busy > 0 || (checked.world->fast && moved.world->fast));
    CHECK(log.has("  pipeline: rate 20 -> 40 MS/s, another port\n") && log.has("  pipeline: rate 20 -> 40 MS/s, the port passed the check\n"));
    CHECK(checked.session->state().usb == VRX_USB_GOOD);
    checked.world->with([&] { checked.world->plugged = false; });  // the conclusion belonged to that port
    CHECK(checked.reaches([](const vrx_state &s) { return s.usb == VRX_USB_UNKNOWN; }, 6s));
}

TEST("A5, N3: the previous adapter had a restart, but the chosen one runs at 40 MS/s") {
    Air air;
    air.world->real_signal = false, air.world->pair = true;
    air.world->opening_ms = 200;  // the real one takes seconds: the session sees that the port is new before the stream starts
    air.open(VRX_RATE_AUTO);
    CHECK(air.reaches([](const vrx_state &s) { return s.link == VRX_LINK_RUNNING; }, 3s));
    air.world->with([&] { air.world->restarts = 1; });
    CHECK(air.reaches([](const vrx_state &s) { return s.restarts == 1; }, 1s));
    Command other;
    other.type = VRX_COMMAND_ADAPTER, other.adapter = "1-14";
    air.session->send(other);
    const auto opens = [&] {
        std::lock_guard lock(air.world->mutex);
        return air.world->opens;
    };
    CHECK(air.reaches([&](const vrx_state &s) { return s.link == VRX_LINK_RUNNING && opens() == 2; }, 3s));
    std::this_thread::sleep_for(300ms);
    CHECK(air.world->fast);
    CHECK(air.session->state().restarts == 1);  // since the source was opened, not since the last adapter
}

TEST("N3: the CPU could not keep up, but after reconnecting the adapter it is 40 MS/s again") {
    TestLog log("late");
    Air air;
    air.world->late = true;
    air.session->send({.type = VRX_COMMAND_PICTURE, .picture = {.weak_signal = 1}});
    air.open(VRX_RATE_AUTO);
    CHECK(air.reaches([&](const vrx_state &s) { return !air.world->fast && s.cpu_losing > 0; }, 9s));
    CHECK(log.gets("  pipeline: weak signal paused, the processor falls behind\n") && log.gets("  pipeline: rate 40 -> 20 MS/s, the processor falls behind\n"));
    CHECK(air.session->facts().find(", weak signal paused") != std::string::npos);
    air.world->with([&] { air.world->plugged = false, air.world->late = false; });
    CHECK(air.reaches([](const vrx_state &s) { return s.link == VRX_LINK_WAITING && s.error == VRX_ERROR_NO_ADAPTER; }, 6s));
    air.world->with([&] { air.world->plugged = true; });
    CHECK(air.reaches([&](const vrx_state &s) { return s.link == VRX_LINK_RUNNING && air.world->fast && s.cpu_losing == 0; }, 6s));
    std::this_thread::sleep_for(300ms);
    CHECK(air.world->fast);
}

TEST("session: USB work does not start: the state reports the failure, the app lives on") {
    bool broken = true;
    Session session({.radio = [&]() -> std::unique_ptr<Radio> {
        if (broken) throw std::runtime_error("libusb_init");
        return std::make_unique<FakeRadio>(std::make_shared<World>());
    }});
    const auto becomes = [&](vrx_link link, vrx_error error) {
        for (const Time end = Clock::now() + 3s; Clock::now() < end; std::this_thread::sleep_for(5ms))
            if (const vrx_state s = session.state(); s.link == link && s.error == error) return true;
        return false;
    };
    session.send({.type = VRX_COMMAND_OPEN, .source = VRX_SOURCE_ADAPTER});
    CHECK(becomes(VRX_LINK_FAILED, VRX_ERROR_INTERNAL));
    session.send({.type = VRX_COMMAND_MAP, .map = true});
    session.send({.type = VRX_COMMAND_USB_CHECK});
    session.send({.type = VRX_COMMAND_CLOSE});
    CHECK(becomes(VRX_LINK_CLOSED, VRX_ERROR_NONE));
    broken = false;
    session.send({.type = VRX_COMMAND_OPEN, .source = VRX_SOURCE_ADAPTER});
    CHECK(becomes(VRX_LINK_RUNNING, VRX_ERROR_NONE));
}

TEST("session: manual channel, rate and gain") {
    Air air;
    air.open(VRX_RATE_20);
    CHECK(air.reaches([&](const vrx_state &s) { return s.link == VRX_LINK_RUNNING && !air.world->fast && air.world->freq == 5917e6; }, 2s));
    Command radio;
    radio.type = VRX_COMMAND_RADIO, radio.radio = {.freq_hz = 5658e6, .rate = VRX_RATE_40, .manual_gain = 1, .gain_db = 12};
    air.session->send(radio);
    CHECK(air.reaches([&](const vrx_state &) { return air.world->fast && air.world->freq == 5658e6 && air.world->gain == 12; }, 1s));
}

TEST("user: another adapter or one that was pulled out is not a stutter, a bad contact is") {
    TestLog log("moves");
    Air air;
    air.world->pair = true, air.world->opening_ms = 700;
    air.open(VRX_RATE_AUTO);
    const auto picture = [](const vrx_state &s) { return s.signal != 0; };
    CHECK(air.reaches(picture, 4s));
    std::atomic<bool> stop{false};
    std::thread screen([&] {
        uint64_t seen = 0;
        vrx_rows rows{.size = sizeof rows};
        std::vector<uint8_t> pixels;
        for (; !stop; platform::sleep_until(Clock::now() + 16ms)) {
            const vrx_rows_result result = air.session->read_rows(seen, pixels.data(), rows.width * 4, rows);
            if (result == VRX_ROWS_RESIZED) pixels.resize(size_t{rows.width} * rows.height * 4);
            if (result == VRX_ROWS_NEW) air.session->rows_shown();
        }
    });
    // The stops we make are longer than half a second. A busy computer adds its own, but short ones
    const auto stops = [&] {
        const std::string text = log.text(), what = "  problem: stood ";
        int n = 0;
        for (size_t at = 0; (at = text.find(what, at)) != std::string::npos; at += what.size()) n += std::atof(&text[at + what.size()]) > 500;
        return n;
    };
    const auto again = [&] {  // the picture was gone and is back
        CHECK(air.reaches([&](const vrx_state &s) { return !picture(s); }, 2s) && air.reaches(picture, 6s));
        std::this_thread::sleep_for(500ms);
    };
    std::this_thread::sleep_for(500ms);
    air.world->with([&] { air.world->plugged = false; });  // and back in the same port at once: nobody pulls it out like that
    std::this_thread::sleep_for(100ms);
    air.world->with([&] { air.world->plugged = true; });
    again();
    CHECK(stops() == 1 && log.has(": usb late by "));
    air.session->send({.type = VRX_COMMAND_ADAPTER, .adapter = "1-14"});
    again();
    CHECK(log.has("  adapter: at 1-14, ") && stops() == 1);
    air.world->with([&] { air.world->plugged = false; });
    CHECK(air.reaches([](const vrx_state &s) { return s.link == VRX_LINK_WAITING; }, 4s));
    air.world->with([&] { air.world->plugged = true; });
    CHECK(air.reaches(picture, 6s));
    std::this_thread::sleep_for(500ms);
    CHECK(log.has("  adapter: waiting: no adapter\n") && stops() == 1);
    CHECK(log.count("  signal: NTSC, after ") == 3);  // since the signal was lost, and not since the adapter was missed
    stop = true, screen.join();
}
