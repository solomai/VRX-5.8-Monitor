// SPDX-License-Identifier: GPL-2.0-only
// What PC and version this is: for the log
#pragma once
#include <QString>

namespace about {
QString text();                        // one line per fact, in English
void video(const QString &renderer);   // the graphics card becomes known only with the first frame
}  // namespace about
