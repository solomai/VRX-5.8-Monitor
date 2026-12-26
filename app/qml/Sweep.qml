// SPDX-License-Identifier: GPL-2.0-only
import QtQuick

// Pass progress: a short segment runs from left to right, then the next pass begins
Rectangle {
    id: s
    readonly property real done: Core.scanDone
    property real shownDone: 0
    property real head: shownDone * (width + run.width)   // the right edge: enters from behind the left edge and disappears behind the right one
    height: 3; radius: 1.5
    color: Theme.raised; clip: true
    // Forward smoothly, back to the start at once
    onDoneChanged: { glide.stop(); if (done > shownDone) glide.start(); else shownDone = done }
    NumberAnimation { id: glide; target: s; property: "shownDone"; to: s.done; duration: 60 }
    Rectangle {
        id: run
        x: s.head - width; width: 72; height: parent.height; radius: s.radius
        gradient: Gradient {
            orientation: Gradient.Horizontal
            GradientStop { position: 0; color: Qt.alpha(Theme.sweep, 0) }
            GradientStop { position: 0.6; color: Theme.sweep }
        }
    }
}
