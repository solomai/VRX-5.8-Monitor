// SPDX-License-Identifier: GPL-2.0-only
// Numbers of the PAL B/G (ITU-R BT.470) and NTSC M (SMPTE 170M) standards. Line grid: 13.5 MHz per ITU-R BT.601.
#pragma once

namespace vrx::analog {

struct Standard {
    bool pal;
    double line_us;
    int field_halves;       // half-lines per field
    int broad;              // broad pulses in vertical sync, one per half-line
    int first_row;          // half-lines from the first broad pulse to the top line of the frame
    int height;             // lines per frame
    int samples;            // grid samples per line
    int active;             // sample where the visible part begins
    double subcarrier_mhz;
    double burst_us;        // start of the burst from the leading edge of the sync pulse
    float sync_ire, burst_ire;  // sync pulse depth, burst amplitude
    float setup_ire;        // black level above the blanking level
};

constexpr double kGridMhz = 13.5;
constexpr int kWidth = 720;
constexpr double kSyncUs = 4.7;

inline constexpr Standard kNtsc{false, 1001.0 * 2 / 31.5, 525, 6, 36, 484, 858, 122, 315.0 / 88, 5.3, 40, 20, 7.5};
inline constexpr Standard kPal{true, 64, 625, 5, 44, 576, 864, 132, 4.43361875, 5.6, 300.0 / 7, 150.0 / 7, 0};

}  // namespace vrx::analog
