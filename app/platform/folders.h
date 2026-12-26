// SPDX-License-Identifier: GPL-2.0-only
// Android: folders the user picks in a system window. They have a content:// address instead of a path
#pragma once
#include <QObject>
#include <QString>
#include <functional>

#include "vrx/core.h"

namespace vrx::app {

const vrx_folder_host *folder_host();

bool can_pick_folder();
// A system window opened at now. Does not wait; done gets the address in the GUI thread, and is not called if nothing was picked
void pick_folder(const QString &now, QObject *context, std::function<void(const QString &)> done);
QString folder_name(const QString &folder);  // how to show the address: DCIM/VRX

}  // namespace vrx::app
