// SPDX-License-Identifier: GPL-2.0-only
// Runs the core: in the control thread it executes commands and rules, holds the source and the pipeline, collects the state.
#pragma once
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>

#include "pipeline/delay_meter.h"
#include "pipeline/pipeline.h"
#include "record/recorder.h"
#include "scan/scanner.h"
#include "session/notes.h"
#include "session/reception.h"
#include "session/rules.h"
#include "session/usb_rules.h"
#include "source/adapter_source.h"
#include "source/bank_source.h"
#include "source/radio.h"

namespace vrx {

class SimSource;

struct Command {
    vrx_command_type type = VRX_COMMAND_CLOSE;
    vrx_source source = VRX_SOURCE_NONE;
    bool loop = false;
    std::string path;  // UTF-8
    vrx_sim sim{};
    vrx_picture picture{};
    vrx_radio radio{};
    bool map = false;
    int channel = -1;
    bool search = false;
    uint32_t interval_s = 0;
    RecordSettings recording{};
    bool record = false;
    std::string adapter;
};

class Session {
public:
    explicit Session(Hardware hardware = {});
    ~Session();
    Session(const Session &) = delete;
    Session &operator=(const Session &) = delete;

    void send(Command command);
    vrx_state state() const;
    std::optional<vrx_event> next_event();
    void on_change(vrx_notify notify, void *user);
    // Both are called by the thread that draws
    vrx_rows_result read_rows(uint64_t &seen, uint8_t *dst, uint32_t stride, vrx_rows &rows);
    void rows_shown() { delay_.shown(Clock::now()); }
    const scan::Scanner &scanner() const { return scanner_; }
    std::vector<AdapterSource::Listed> adapters() const;
    std::string facts() const;  // metrics for the log

private:
    void control();
    void execute(const Command &command);
    void open(std::unique_ptr<BankSource> source, vrx_source kind);
    void close();
    void changed() const;
    void watch();         // once per kTick: source and signal state for the rules
    template <class Event>
    void rule(Event &&event);  // an event for the rules and carrying out their answer
    void add(vrx_event event);  // under mutex_
    std::string label() const;  // the channel for the file name
    void go(double freq_hz);   // an exact frequency: a table channel or outside it
    void tune();          // the channel, rate, gain and scan that should be in effect now
    RadioSettings wanted() const;
    void record_iq(const std::string &prefix);  // empty: stop
    void begin_iq();                            // as soon as it is known what exactly we write
    void note();                                // what changed since last time: to the log
    void note_picture(const vrx_picture &picture);
    void note_radio();
    void note_air();                            // which signals appeared and disappeared

    static constexpr std::chrono::milliseconds kTick{50};
    static constexpr size_t kEvents = 32;  // unread ones: older ones are no longer needed by anyone

    const Hardware hardware_;

    std::atomic<vrx_notify> notify_{nullptr};
    std::atomic<void *> user_{nullptr};
    mutable std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<Command> commands_;
    std::optional<float> gain_asked_;  // from the demod thread
    bool scanned_ = false;             // from the scanner: a step was analyzed
    bool stop_ = false;
    std::shared_ptr<BankSource> source_;  // changed only by control, under mutex_
    UsbCheck check_;                      // likewise
    Rules rules_;                         // likewise
    WeakWatch weak_;                      // likewise
    LossWatch usb_loss_, cpu_loss_;       // likewise
    std::deque<vrx_event> events_;
    AdapterSource *adapter_ = nullptr;    // source_ if it is an adapter. Changed only by control, under mutex_

    // Each next one hands data to the previous one, so they stop in reverse order
    VideoFeed feed_;
    DelayMeter delay_;
    Recorder recorder_;
    Pipeline pipeline_;
    scan::Scanner scanner_;

    // control only
    SimSource *sim_ = nullptr;
    std::string wanted_adapter_;
    vrx_state noted_{};  // the last state the log knows about
    Time looked_{};
    bool overlooked_ = false;  // something has already changed, but it is too early for note(): it looks no more often than once every 200 ms
    FactsClock facts_;
    SettingsNote settings_;
    bool radio_on_ = false;  // the source has channels: an adapter or the synthetic air
    double elsewhere_hz_ = 5658e6;  // when there is no channel: a frequency outside the table or the first search
    uint32_t passes_ = 0;  // how many passes of the current scan the rules have already seen
    std::set<std::string> on_air_;  // signals the log knows about
    vrx_radio radio_{};
    RateRule rate_;
    uint32_t moves_ = 0;  // SourceStatus::moves for which rate_ and check_ apply
    float gain_ = 30;  // automatic: the last one demod asked for

    std::mutex writer_mutex_;  // the source thread holds it too, only while copying a bank
    std::unique_ptr<IqWriter> writer_;
    std::optional<BankInfo> last_info_;
    std::string writer_prefix_;  // control only
    std::atomic<bool> writing_iq_{false};

    vrx_source kind_ = VRX_SOURCE_NONE;
    uint32_t opened_ = 0;

    std::thread thread_;
};

}  // namespace vrx
