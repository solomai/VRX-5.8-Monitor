// SPDX-License-Identifier: GPL-2.0-only
// Reception from an adapter: find it, switch it to USB 3, open it, keep the stream and restore it without the user.
// Everything that takes seconds is done by its own thread.
#pragma once
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "source/bank_source.h"
#include "source/radio.h"

namespace vrx {

class AdapterSource final : public BankSource {
public:
    struct Times {
        std::chrono::milliseconds look{100};     // waiting for an adapter that should come back
        std::chrono::milliseconds poll{500};     // there is no adapter, or it cannot be used
        std::chrono::milliseconds back{14000};   // how long it takes to come back after USB 2 → 3: usually 1–2 s, over 4 on some phones
        std::chrono::milliseconds settle{2000};  // just connected: the OS is still installing the driver
        std::chrono::milliseconds silent{150};   // no banks: the stream is restarted
        std::chrono::milliseconds pause{3000};   // the same while scanning: every retune stops the stream, pauses up to 2 s were seen
        std::chrono::milliseconds list{2000};    // how often to refresh the adapter list during reception
        std::chrono::milliseconds sum{10000};    // pauses while scanning get one log line per this time
        std::chrono::milliseconds slow{1000};    // ... a single one only if it is this long
    };
    AdapterSource(std::unique_ptr<Radio> radio, const RadioSettings &settings, Times times);
    AdapterSource(std::unique_ptr<Radio> radio, const RadioSettings &settings) : AdapterSource(std::move(radio), settings, Times{}) {}
    ~AdapterSource() override { stop(); }

    void start(BankSink sink, std::function<void()> changed) override;
    void stop() override;  // if the adapter is opening right now, waits until it finishes
    SourceStatus status() const override;
    void tune(const RadioSettings &settings) override;

    // Several adapters. The ID says where it is plugged in: "1-4" or, when both ports are known, "1-4 2-4". In a USB 3
    // socket the USB 2 port has a different number, and after power-up the adapter always starts with it.
    struct Listed {
        std::string id;
        UsbAdapter usb;
        bool used = false;    // we are working with it now
        bool wanted = false;  // the user selected it
    };
    std::vector<Listed> adapters() const;     // during reception the list is refreshed only while someone asks for it
    uint32_t connected() const;               // only the count, does not refresh the list
    void choose(const std::string &id);       // empty: any. If the selected one is missing, any as well

private:
    static constexpr int kFailures = 3;  // this many failed starts in a row before telling the user

    void run();
    bool prepare(UsbAdapter &adapter);  // true: the adapter is on USB 3 and can be opened
    std::vector<UsbAdapter> look();     // the list of connected ones, the same that adapters() sees
    const UsbAdapter *pick(const std::vector<UsbAdapter> &found, bool wait) const;  // nullptr: ours is about to come back
    std::string id_of(const UsbAdapter &adapter) const;  // under mutex_
    void met(const UsbAdapter &before, const UsbAdapter &after);  // the same adapter on USB 2 and on USB 3
    void receive();                     // while the thread is alive
    void from_scratch();                // a different adapter, or it was reconnected: earlier failures do not count
    void say(vrx_link link, vrx_error error = VRX_ERROR_NONE);
    bool wait(Clock::duration time);  // false: stop
    RadioSettings settings() const;

    const std::unique_ptr<Radio> radio_;
    const Times times_;
    BankSink sink_;
    std::function<void()> changed_;

    mutable std::mutex mutex_;  // status_, settings_, changes_, stop_
    std::condition_variable wake_;
    SourceStatus status_;
    RadioSettings settings_;
    uint32_t changes_ = 0;
    bool stop_ = false;
    std::vector<UsbAdapter> found_;
    std::vector<std::pair<std::string, std::string>> twins_;  // places of the same socket: USB 2, USB 3
    std::string wanted_, used_;                               // ID of the selected one, place of the one we work with
    mutable bool asked_ = false;                              // someone needs the list
    bool chosen_ = false;                                     // just selected: switch if we work with another one

    // run() thread only
    int usb3_tries_ = 0, failures_ = 0;
    bool only_usb2_ = false;  // all ways to switch to USB 3 are exhausted
    bool seen_ = false, received_ = false;
    Time grace_{};  // until this time troubles count as temporary
    Time start_{};  // since when the stream has been starting, {}: it runs, or there is nothing to start
    uint32_t restarts_before_ = 0;

    std::optional<UsbAdapter> switching_;  // just asked to switch to USB 3
    std::vector<std::string> before_;      // which places were taken before that

    std::atomic<Clock::rep> last_bank_{0};
    std::thread thread_;
};

}  // namespace vrx
