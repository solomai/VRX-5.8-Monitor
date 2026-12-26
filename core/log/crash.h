// SPDX-License-Identifier: GPL-2.0-only
#pragma once

namespace vrx::log {

// The reason for a crash gets into the log: the text of an exception nobody caught, and on Windows also a fault in any
// library of the process. The termination itself stays as the system does it. Can be called more than once
void watch_crashes();

}  // namespace vrx::log
