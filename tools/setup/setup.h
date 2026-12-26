// SPDX-License-Identifier: GPL-2.0-only
// vrx-setup: the only program that changes access to the adapter. The app and the installer only launch it.
//
//   vrx-setup check     whether access is ready. Needs no administrator rights and changes nothing
//   vrx-setup install   Windows: the WinUSB driver. Ubuntu: do not let Wi-Fi modules take RTL8812BU adapters
//   vrx-setup remove    give the adapter back its normal work as Wi-Fi
//   vrx-setup release   Ubuntu, called by the udev rule: a module needed by another adapter has just taken ours, take it back
#pragma once
#include <cstdint>
#include <vector>

#include "codes.h"

namespace vrx::setup {

struct UsbId {
    uint16_t vid, pid;
};
extern const std::vector<UsbId> kAdapters;  // from core/source/adapters.txt

Result check();
Result install();
Result remove();
#ifndef _WIN32
Result release();
#endif

void say(const char *format, ...);  // a line in English to stdout: goes to the app log

}  // namespace vrx::setup
