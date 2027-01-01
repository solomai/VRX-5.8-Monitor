// SPDX-License-Identifier: GPL-2.0-only
// Small things every OS does its own way and Qt Quick lacks. Call from the GUI thread.
#pragma once
#include <QObject>
#include <QString>
#include <functional>

namespace vrx::app {

// Do not turn off the screen or put the PC to sleep while on
void keep_awake(bool on);

// What makes the device slower on purpose: "power saving", "on battery". Empty: nothing, or the system does not tell
QString power();

// A short beep. Does not wait until it sounds
bool can_beep();
void beep();

// Open a folder in the file manager and select a file in it; on Android open the file itself. Does not wait
void show_file(const QString &path);

// Android: a finished video or screenshot appears in the gallery. Other systems need nothing
void add_to_gallery(const QString &path);

// Android: hand a file from the app's own folder to another program the user picks
void share_file(const QString &path);

// Run a program with administrator rights: the system asks for consent itself. Does not wait; done gets the exit code in the GUI thread
constexpr int kRefused = -1, kNotStarted = -2;  // the user declined; the system did not start it
void run_as_admin(const QString &program, const QString &argument, QObject *context, std::function<void(int)> done);

}  // namespace vrx::app
