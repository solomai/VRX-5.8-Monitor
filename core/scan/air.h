// SPDX-License-Identifier: GPL-2.0-only
// Picture of the air by passes: signals, the state of 48 channels and the graph come from one list, so they never disagree.
#pragma once
#include <array>
#include <cstdint>
#include <optional>
#include <vector>

#include "clock.h"
#include "scan/finder.h"

namespace vrx::scan {

struct ChannelView {
    vrx_channel_state state = VRX_CHANNEL_UNCHECKED;
    float level_db = 0;
    bool idle = false;  // Wi-Fi not heard here for kWifiActive
};
struct SignalView : Signal {
    int channel = -1;   // number in channels(); Wi-Fi has none
    uint32_t idle = 0;  // Wi-Fi: bit k: the k-th 20 MHz from the bottom have not been heard for kWifiActive
};

class Air {
public:
    static constexpr float kStronger = 6;                       // dB: we switch to another transmitter only from this much
    static constexpr int kMissed = 2;                           // this many empty passes, and the signal is gone
    static constexpr std::chrono::seconds kWifiMark{10};        // how long we wait for the second edge of a network
    static constexpr std::chrono::seconds kWifiActive{45};      // three Wi-Fi passes: what was not heard in them is shown dimmed
    static constexpr std::chrono::seconds kWifiHold{180};       // and after this long it is gone

    // Start over. Wi-Fi networks stay: they answer rarely and change even more rarely.
    // favourite: the channel the receiver is on. If a transmitter is equally close to two channels, this is its channel. -1: none
    void clear(int favourite = -1);
    void add(const StepResult &step, Time now);  // the steps of a pass go from the lowest frequency
    void end_pass(Time now);  // all steps of the pass have been added

    uint32_t passes() const { return passes_; }
    uint32_t steps() const { return steps_; }
    int checked() const;  // channels already measured
    std::array<ChannelView, kChannels> channels() const;
    const std::vector<SignalView> &signals() const { return signals_; }
    // dB above noise, NaN: not measured yet
    std::array<float, kPoints> spectrum() const;

    int videos() const;  // analog video transmitters
    int networks() const { return static_cast<int>(networks_.size()); }
    // Where auto search should go if the current one is current (-1: none). Empty: stay.
    std::optional<int> strongest(int current) const;

private:
    struct Heard {  // video or digital
        Signal signal;
        int channel = -1;
        uint32_t pass = 0;       // when it was heard last
        double off_centre = 0;   // how far from the middle of the step: closer means measured more precisely
        int missed = 0;          // passes in a row in which it is already gone
    };
    struct Seen {
        Time until{};
        float power = 0, lean_db = 0;
    };
    struct WifiMarks {
        std::array<Seen, kWifiMost> burst;
        std::array<Seen, kWifiMost + 1> up, down;
    };
    // 20, 40, 80 or 160 MHz wide and at a multiple of its width, as in the standard. Two such bands are either separate or one
    // is inside the other, so neighboring networks do not grow into one
    struct Network {
        size_t grid = 0;
        int from = 0, end = 0;  // bounds in its own grid
    };
    // 20 MHz of a network. They age separately: without load only the beacon in one of them is heard
    struct Part {
        Time heard = Time::min(), until{};
        float power = 0;    // the loudest
        float lean_db = 0;  // the smallest slope it was heard with; a trace is never wider than a channel
    };
    void hear(const Signal &signal, double off_centre);
    void hear_wifi(const StepResult &step, Time now);
    void add_network(const Network &fresh);
    float loudest(const Network &network, Time after = Time::min()) const;  // of the parts heard after this
    const Part *part_at(double mhz) const;  // nullptr: no network there
    void settle(double to_mhz);  // below this frequency the pass has measured everything: what was not heard there is not there
    void find_digital(double from_mhz, double to_mhz);
    int channel_for(double mhz, int previous) const;
    void refresh(Time now);

    int favourite_ = -1;
    uint32_t passes_ = 0, steps_ = 0;
    double settled_ = 0;
    std::array<uint32_t, kSteps> done_{};      // the pass in which it was measured last, counting from 1. 0: not yet
    std::array<float, kPoints> steady_{}, low_{}, burst_{};
    std::array<float, kPoints> rise_{};  // how many times louder it is higher in frequency than lower: both sides from the same step
    std::vector<Heard> heard_;
    std::array<WifiMarks, kWifi.size()> wifi_{};
    std::vector<Network> networks_;
    std::array<std::array<Part, kWifiMost>, kWifi.size()> parts_{};
    std::vector<SignalView> signals_;
};

}  // namespace vrx::scan
