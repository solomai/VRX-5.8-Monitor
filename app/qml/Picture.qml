// SPDX-License-Identifier: GPL-2.0-only
import QtQuick

// A black field, video fitted into it with the aspect ratio kept, and the indicators beside the video
Rectangle {
    id: pic
    color: "#000"
    clip: true
    readonly property real ratio: Store.wide ? 16 / 9 : 4 / 3
    // A column on the left or a line above, whichever leaves the video larger. So the indicators take the black bars first,
    // and where the bars are too small, the video gives up only what is missing
    readonly property real lineHeight: info.lineHeight(width)
    readonly property real withColumn: Math.min(height, (width - info.columnWidth) / ratio)
    readonly property real withLine: Math.min(height - lineHeight, width / ratio)
    readonly property bool column: withColumn >= withLine
    readonly property real videoHeight: Math.round(Math.max(withColumn, withLine))
    readonly property real videoWidth: Math.round(videoHeight * ratio)
    readonly property real videoX: Math.max((width - videoWidth) / 2, column ? info.columnWidth : 0)
    readonly property real videoY: Math.max((height - videoHeight) / 2, column ? 0 : lineHeight)
    readonly property real freeRight: width - videoX - videoWidth       // what is left of the bars
    readonly property real freeBottom: height - videoY - videoHeight

    VideoItem {
        x: pic.videoX; y: pic.videoY; width: pic.videoWidth; height: pic.videoHeight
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
    Indicators {
        id: info
        column: pic.column
        x: pic.column ? 20 : pic.videoX + 12
        y: pic.column ? 20 : pic.videoY - pic.lineHeight + 6
        room: pic.width
    }
}
