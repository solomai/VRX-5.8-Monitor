// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <string>

namespace vrx::platform {

// What the device gives the program right now: "cores 4 x 1.80 + 3 x 2.35 + 1 x 2.85 GHz, held at 1.40 + 2.00 + 2.40 GHz, heat severe".
// What the system does not tell is not there, so the answer may be empty. It takes a few small files and may wait, not for urgent threads
std::string device();

// Of it, the cores. folder: where Linux and Android keep a folder for each
std::string cores(const std::string &folder = "/sys/devices/system/cpu");

}  // namespace vrx::platform
