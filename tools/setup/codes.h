// SPDX-License-Identifier: GPL-2.0-only
#pragma once

namespace vrx::setup {

// The program's exit code. The app and the installer read it (installer/windows/vrx.nsi)
enum Result : int {
    kDone = 0,           // done; check: access is there
    kFailed = 1,
    kUsage = 2,
    kNoRights = 3,       // administrator rights are needed
    kReplug = 4,         // done, but the adapter must be unplugged and plugged in again (Windows: or the PC restarted)
    kNeeded = 10,        // check: install is needed
    kNeededNetwork = 11  // the same, and the PC is connected to the network through this very adapter now
};

}  // namespace vrx::setup
