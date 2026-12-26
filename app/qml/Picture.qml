// SPDX-License-Identifier: GPL-2.0-only
import QtQuick

// A black field and video fitted into it with the aspect ratio kept
Rectangle {
    id: pic
    color: "#000"
    clip: true
    readonly property real ratio: Store.wide ? 16 / 9 : 4 / 3
    readonly property bool byHeight: height * ratio <= width
    readonly property real videoWidth: byHeight ? Math.round(height * ratio) : width
    readonly property real videoHeight: byHeight ? height : Math.round(width / ratio)
    readonly property real side: (width - videoWidth) / 2

    VideoItem {
        anchors.centerIn: parent
        width: pic.videoWidth; height: pic.videoHeight
        core: Core
        // a texture the size of the signal, the GPU scales it up to the window size
        fixedColorBufferWidth: Core.frameWidth
        fixedColorBufferHeight: Core.frameHeight
        light: Store.live ? 1 : 0.4
        brightness: Store.brightness
        contrast: Store.contrast
        saturation: Store.saturation
        TapHandler { acceptedButtons: Qt.LeftButton; onDoubleTapped: Store.fullscreen = !Store.fullscreen }
        Rectangle { anchors.fill: parent; color: "transparent"; border.color: Theme.warn; border.width: 4; visible: Store.weakShown }   // weak reception
    }
}
