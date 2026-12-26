// SPDX-License-Identifier: GPL-2.0-only
// What is heard in one step: video and Wi-Fi bursts.
#pragma once
#include <array>
#include <vector>

#include "scan/spectrum.h"
#include "vrx/core.h"

namespace vrx::scan {

struct Signal {
    vrx_channel_state kind = VRX_CHANNEL_QUIET;  // VIDEO, DIGITAL or WIFI
    double mhz = 0;       // middle
    float half_mhz = 0;   // half of the width over which the signal is heard
    float level_db = 0;   // SNR in the 18 MHz channel band, both receivers together. Normalized to 30 dB gain, so steps are comparable
};

// What was recorded at one step
struct StepBanks {
    double mhz = 0;            // middle
    bool wifi = false;         // a Wi-Fi pass: no video search
    uint32_t plan = 0, pass = 0;
    size_t step = 0;           // within the round
    int part = 0;              // which part of a long step
    int paths = 2;
    float gain_db = -1;        // < 0: unknown
    std::vector<uint64_t> words;  // banks in a row
    std::vector<uint32_t> lost;   // how many were lost before each one
};

// How much worse the receiver hears than at 30 dB. Noise measured on a T3U Plus.
float lost_sensitivity_db(float gain_db);

// Wi-Fi channels of 20 MHz: 100–144 and 149–177. Boundary k lies before channel k, the last one after the last channel.
struct WifiGrid {
    int first_edge, channels;
    int edge_mhz(int k) const { return first_edge + 20 * k; }
};
inline constexpr std::array<WifiGrid, 2> kWifi{{{5490, 12}, {5735, 8}}};
inline constexpr int kWifiMost = 12;

struct StepResult {
    double mhz = 0;     // middle
    bool wifi = false;  // only Wi-Fi was measured
    Cells steady{}, low{};  // noise: 1
    std::vector<Signal> videos;
    // Bursts: within each Wi-Fi channel and at its edges. Power relative to noise, 0: not heard.
    // A wide interference takes everything, while a network has an edge: a burst on one side, none on the other.
    struct Burst {
        int grid, channel;
        float power;
        float lean_db = 0;  // upper quarter of the channel versus the lower one: a network is flat, while the trace of a very strong neighbor falls off away from it
    };
    struct Edge {
        int grid, edge;
        bool up;  // the burst is above the boundary in frequency, not below
        float power;
    };
    // A separate 20 MHz frame, including an access point beacon. Visible whole in one step, so edges from different steps are not needed
    struct Frame {
        int grid, channel;
        float power;
        float lean_db = 0;
    };
    std::vector<Burst> bursts;
    std::vector<Edge> edges;
    std::vector<Frame> frames;
    Cells burst{};            // level during bursts
    float loudest_db = -200;  // relative to the ADC full scale
};

class Finder {
public:
    StepResult analyse(const StepBanks &banks);

private:
    void find_video(const StepBanks &banks, StepResult &out) const;
    void find_wifi(StepResult &out) const;
    Spectrogram gram_;
    std::array<float, 2> floor_{};  // receiver noise in the previous step
    float gain_db_ = -1;            // at this gain
};

}  // namespace vrx::scan
