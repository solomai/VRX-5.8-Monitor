// SPDX-License-Identifier: GPL-2.0-only
// Checking the window without a person, the --do parameter: "set:panel=true;wait:500;shot:a.png;measure:panel,5000"
#pragma once
#include <QStringList>

class QQuickWindow;

// Step         What it does
// wait:ms      waits
// key:F        presses a key
// click:x,y    clicks
// wheel:x,y,n  turns the wheel, n clicks, positive is down
// set:a=b      changes a Store property
// call:name    calls a Store function without parameters
// size:w,h     changes the window size
// window:min   minimizes the window, window:normal restores it
// block:ms     occupies the GUI thread
// measure:name,ms  waits and prints the latency and losses
// shot:file    saves a screenshot of the window
// Only in the development build (VRX_DEV):
// sim:a=b      changes the simulator: pal, muted, snr, busy (the CPU cannot keep up)
// state:name   shows the state of an adapter that is not here now: names in CoreBridge::link
// adapters:n   shows n adapters until the next list refresh
// smooth:a=b/c=d  shows such numbers of CoreBridge::smoothness, a list is 3,9,0,2,0
void play(QQuickWindow *window, QStringList steps);
