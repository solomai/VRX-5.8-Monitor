// SPDX-License-Identifier: GPL-2.0-only
// Android: USB devices for the core. The system gives them through org.vrx.app.Usb
#pragma once
#include "vrx/core.h"

namespace vrx::app {

const vrx_usb_host *usb_host();

// A system request for an adapter the core could not open. Does not wait. false: there is no such device anymore
bool ask_usb();

}  // namespace vrx::app
