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
#include "session/journal.h"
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
    void view_changed() { view_changed_ = Clock::now(); }
    vrx_smoothness smoothness() const;
    const scan::Scanner &scanner() const { return scanner_; }
    std::vector<AdapterSource::Listed> adapters() const;
    std::string facts() const;  // for the top of a saved log: the metrics since the last ones in it, and under them everything that is on now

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
    int at(double freq_hz);    // an exact frequency: its table channel, -1: outside the table
    void fast_again(const char *why);  // automatic rate: 40 MS/s from the start
    void tune();          // the channel, rate, gain and scan that should be in effect now
    RadioSettings wanted() const;
    void record_iq(const std::string &prefix);  // empty: stop
    void begin_iq();                            // as soon as it is known what exactly we write
    void note();                                // what changed since last time: to the log
    void note_signal(const vrx_state &s, const vrx_state &was, Time now);
    void keep_journal(const PipelineStats &p, bool running);  // what the processing costs and where it falls behind
    void note_device();                         // what the system gives the program
    void note_mode(const char *why);            // under mutex_. why: what it changed after
    void note_picture(const vrx_picture &picture);
    void note_radio(bool slides);               // slides: a slider moves the gain
    void note_settings(bool at_once);           // those that changed
    std::string summary() const;                // the mode and all settings in one line
    void note_air();                            // which signals appeared and disappeared

    static constexpr std::chrono::milliseconds kTick{50};
    static constexpr std::chrono::minutes kState{30};  // how often the log gets all settings once more
    static constexpr std::chrono::seconds kLongScan{5};  // an ordinary one is over sooner, also the one that had to listen twice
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
    std::string mode_ = "closed", chosen_;  // likewise. The mode the log knows about; all settings, for summary()
    AdapterSource *adapter_ = nullptr;    // source_ if it is an adapter. Changed only by control, under mutex_

    // Each next one hands data to the previous one, so they stop in reverse order
    VideoFeed feed_;
    DelayMeter delay_;
    Recorder recorder_;
    Pipeline pipeline_;
    scan::Scanner scanner_;

    std::atomic<Time> view_changed_{Time{}};
    mutable std::mutex journal_mutex_;  // journal_: control fills it in, anyone may ask
    Journal journal_;

    // control only
    SimSource *sim_ = nullptr;
    std::string wanted_adapter_;
    vrx_state noted_{};  // the last state the log knows about
    bool told_signal_ = false, told_rest_ = false;  // ... and the signal, and the pause of the weak signal mode
    uint32_t told_standard_ = VRX_STANDARD_UNKNOWN;
    Time scan_began_{};
    bool told_scan_ = false;            // the log knows about this scan: a routine one that changes nothing is only counted
    std::optional<Time> returns_from_;  // such a scan is over since then, the picture is not back yet
    Time looked_{};
    bool overlooked_ = false;  // something has already changed, but it is too early for note(): it looks no more often than once every 200 ms
    std::optional<RadioSettings> tuned_;  // what the source was asked for last
    Time told_lost_{};  // when the signal was lost, if the log says so
    Time told_state_ = Clock::now();  // the last `state:` after the metrics. At the start the log gets the settings anyway
    uint32_t told_files_ = 0;
    std::string told_device_;
    Time device_at_{};  // when to look at the device again
    SettingsNote processing_, settings_;  // what the received data goes through, and the rest
    bool weak_chosen_ = false;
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
