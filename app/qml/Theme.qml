// SPDX-License-Identifier: GPL-2.0-only
pragma Singleton
import QtQuick

// Style from specification/ui.md
QtObject {
    readonly property color bg: "#0F1114"
    readonly property color surface: "#181B20"
    readonly property color raised: "#262B33"
    readonly property color hover: "#303742"
    readonly property color line: "#3A424E"
    readonly property color track: "#4A5361"
    readonly property color text: "#F3F5F7"
    readonly property color muted: "#A8B0BC"
    readonly property color off: "#6B7481"
    readonly property color accent: "#5AA9FF"
    readonly property color accentDim: "#1F3A57"
    readonly property color ok: "#3FCF8E"
    readonly property color warn: "#F5B544"
    readonly property color rec: "#FF6B6B"
    readonly property color recDim: "#3A1D20"
    readonly property color digital: "#B9A5FF"
    readonly property color idle: "#A8854A"      // Wi-Fi that has been silent for long
    readonly property color sweep: "#8CC7B0"     // scan progress. Paler than ok, so it does not look like a video signal

    readonly property color cellVideo: "#17503A"
    readonly property color cellNear: "#1E3029"
    readonly property color cellDigital: "#3A3163"
    readonly property color cellDigitalNear: "#2A2640"
    readonly property color cellWifi: "#553C12"
    readonly property color cellIdle: "#372F20"

    readonly property string family: "Inter"
    readonly property int small: 12
    readonly property int body: 14
    readonly property int title: 17
    readonly property int radius: 8
    property int control: 44          // 48 on Android
    readonly property var digits: ({ "tnum": 1 })
}
